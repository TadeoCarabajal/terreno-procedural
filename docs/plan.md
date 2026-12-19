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

## 3. Malla con Surface Nets en tiempo real (hecho)

Módulos `terrain_field`, `chunk_mesher`, `terrain_streamer` y `thread_pool`
en `core/`, y el nodo `PlanetTerrain` en `src/`.

- **Altura de cada columna** (`TerrainSource`): las alturas de la grilla
  macro se interpolan con un núcleo suave de soporte compacto (la celda y sus
  8 vecinas), continuo también entre caras del cubo. Encima va ruido fractal
  de 40 km a ~2 m, con amplitud que crece con la altura y crestas ("ridged")
  en las montañas. Las octavas más chicas que dos vóxeles no se evalúan.
- **Ríos**: cada tramo celda -> receptor con caudal de al menos 10 m³/s es
  una curva Catmull-Rom entre centros de celda, con un desvío amplio y
  meandros irregulares de longitud de onda ~11 veces el ancho. Alrededor se
  aplana una llanura de inundación al nivel de la ribera (laderas de hasta
  ~20°) y se excava un cauce parabólico. Ancho = 4·Q^0,5 m y profundidad =
  0,35·Q^0,4 m (geometría hidráulica). Un cauce solo se dibuja en los niveles
  de detalle donde mide al menos un vóxel: los arroyos finos aparecen cerca
  del jugador y lejos solo quedan los ríos grandes.
- **Chunks**: quadtree por cara del cubo (profundidad 18: vóxel de ~1,2 m).
  Cada chunk tiene 32 x 32 columnas y se apilan capas radiales de 32 vóxeles
  solo donde está la superficie. La grilla es curvilínea (s, t, radio), así
  que la altura se calcula una vez por columna. Surface Nets con una celda
  de relleno por lado: los chunks vecinos del mismo nivel comparten
  exactamente los vértices del borde y las normales no muestran costuras.
  Entre niveles distintos, un faldón de 4 vóxeles tapa las rendijas.
- **Mar**: una grilla a nivel del mar donde el terreno queda por debajo.
- **LOD**: un nodo se divide si la cámara está a menos de 1,5 veces su lado.
  Un nodo dividido sigue visible hasta que sus hijos tienen malla y al unir se
  espera la malla del padre: no hay huecos. Lo que queda detrás del horizonte
  no se muestra.
- **Hilos**: las mallas se arman en un pool de hilos (núcleos - 1), primero
  las más cercanas. Godot sube las mallas nuevas con un presupuesto de 6 ms
  por cuadro y arma la colisión solo en el máximo detalle.
- **Ediciones**: uniones y restas suaves de esferas. Al editar se rearman
  solo los chunks cuya caja toca la esfera y cuyo vóxel es menor que el doble
  del radio (una edición chica no cambia los chunks lejanos). Las alturas de
  las columnas se reutilizan: solo se recalcula la densidad y la malla.
- **Ríos y ediciones**: si la esfera toca un cauce, su volumen se pasa a la
  altura de la celda macro y se recalcula el drenaje **solo de esa subcuenca
  y las vecinas** (`DrainageSimulator::recompute_flow_local`: priority-flood
  restringido + acumulación lineal). Si el río cambia de camino o de caudal se
  arma una red nueva y se remallan los chunks por donde pasaba y pasa.
- **Precisión**: origen flotante con traslación y rotación. El nodo guarda en
  double un punto del planeta y una orientación con la vertical del lugar en
  +Y; al alejarse 512 m el foco se mueve el origen y se corrige la rotación,
  así Godot siempre trabaja cerca de (0, 0, 0) y la gravedad -Y apunta al
  centro del planeta. Los planos de recorte de la cámara se ajustan con la
  altura. No hace falta compilar Godot en doble precisión.

Pendiente para más adelante: superficie del agua en ríos y lagos, cuevas (el
campo ya es 3D, falta un ruido de cuevas), guardar y cargar ediciones, y
erosión fina que use los caudales para el detalle.

## 4. Vegetación y texturas

- Distribución por bioma, pendiente y humedad (Poisson disk).
- Shader triplanar que mezcla materiales según los mapas de bioma y humedad.
