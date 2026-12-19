# Plan del motor

El motor genera un planeta esférico de proporciones realistas. El orden de
los pasos sigue una idea central: **el relieve sale del drenaje**, y todo lo
demás (clima, biomas, vegetación, texturas) se apoya en ese resultado.

## 1. Relieve a partir del drenaje (en curso)

- Grilla macro *cube-sphere* (6 caras de N x N celdas con deformación tangente).
- Continentes por ruido 3D sobre la esfera, con fracción de océano exacta.
- Levantamiento tectónico + erosión fluvial (*stream power*, esquema implícito
  de Braun & Willett 2013).
- Depresiones resueltas con *priority-flood + epsilon* (Barnes 2014): toda
  celda de tierra drena al mar; las depresiones quedan registradas como lagos.
- Salidas: altura, receptor, área de drenaje, caudal, cuencas, lagos.
- Validación: mapas equirrectangulares en Godot y herramienta de consola.

## 2. Clima y biomas

- Temperatura por latitud y altitud, vientos predominantes por bandas.
- Transporte de humedad con lluvia orográfica y sombra de lluvia.
- La precipitación reemplaza la lluvia uniforme y recalcula los caudales
  (`DrainageSimulator::set_precipitation` + `recompute_flow`).
- Biomas tipo Whittaker (temperatura x precipitación).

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
