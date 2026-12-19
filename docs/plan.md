# Plan del motor

El motor genera un planeta esférico de proporciones realistas. El orden de
los pasos sigue una idea central: **el relieve sale del drenaje**, y todo lo
demás (clima, biomas, vegetación, texturas) se apoya en ese resultado.

## 1. Relieve a partir del drenaje (hecho)

- Grilla macro *cube-sphere* (6 caras de N x N celdas con deformación tangente).
- Continentes por ruido 3D sobre la esfera, con fracción de océano exacta.
- Levantamiento tectónico + erosión fluvial (*stream power*, esquema implícito
  de Braun & Willett 2013).
- Depresiones resueltas con *priority-flood + epsilon* (Barnes 2014): toda
  celda de tierra drena al mar; las depresiones quedan registradas como lagos.
- Salidas: altura, receptor, área de drenaje, caudal, cuencas, lagos.
- Validación: mapas equirrectangulares en Godot y herramienta de consola.

## 2. Clima y biomas (hecho)

Módulo `core/src/climate.cpp` (`ClimateSimulator`), media anual:

- **Temperatura**: latitud (27 °C en el ecuador, -25 °C en los polos, a nivel
  del mar), altitud (-6,5 °C/km) y continentalidad: con la distancia a la
  costa los interiores se calientan en el trópico (+2 °C) y se enfrían en
  latitudes altas (hasta -9 °C).
- **Vientos** por bandas: alisios del este hacia el ecuador (0-30°), oestes
  hacia el polo (30-60°) y polares del este (60-90°), con un desvío de ruido
  de hasta 20° para que las bandas no sean rectas.
- **Humedad**: el mar evapora según su temperatura y el viento transporta el
  vapor (esquema semilagrangiano sobre la cube-sphere). Llueve por ascenso de
  gran escala (fuerte en la ZCIT y el frente polar, débil bajo la subsidencia
  de 30°, que forma los desiertos), por ascenso orográfico al subir una
  ladera y por saturación cuando el aire se enfría con la altura. Del otro
  lado de la montaña el aire baja seco: sombra de lluvia. Una parte de la
  lluvia en tierra vuelve al aire (reciclado), lo que permite que llueva
  tierra adentro. El total se escala para que la media del planeta sea
  1000 mm/año.
- **Ríos**: la escorrentía (precipitación menos evapotranspiración real,
  curva de Budyko/Fu) reemplaza la lluvia uniforme
  (`DrainageSimulator::set_runoff` + `recompute_flow`). Los lagos evaporan
  como agua libre; en zonas áridas pueden perder agua y el caudal nunca baja
  de cero. La erosión del paso 1 sigue usando lluvia uniforme.
- **Biomas** de Whittaker (temperatura x precipitación): hielo, tundra,
  taiga, desierto frío, estepa, matorral, bosque templado, selva templada,
  desierto cálido, sabana, bosque tropical estacional y selva tropical; en el
  agua, océano, banquisa y lago.

Pendiente para más adelante: estaciones (amplitud térmica), corrientes
oceánicas y que la erosión use la lluvia del clima.

## 3. Malla con Surface Nets en tiempo real

- Campo de densidad por chunks a partir del relieve macro + detalle + cauces.
- Surface Nets en C++ con hilos y LOD (quadtree por cara del cubo).
- Al modificar el terreno solo se remallan los chunks afectados.
- Los ríos se recalculan **solo** si la modificación toca un cauce: se
  recalcula el drenaje de la subcuenca afectada, no el planeta entero.
- Precisión: Godot oficial usa `float` de 32 bits; para un planeta del tamaño
  de la Tierra se usará origen flotante (coordenadas locales por chunk). Una
  build de Godot en doble precisión queda como alternativa.

## 4. Vegetación y texturas

- Distribución por bioma, pendiente y humedad (Poisson disk).
- Shader triplanar que mezcla materiales según los mapas de bioma y humedad.
