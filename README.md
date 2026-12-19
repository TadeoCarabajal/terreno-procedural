# Terreno procedural

Motor de mundos procedurales para **Godot 4.7**, con la lógica pesada en
**C++ (GDExtension)**. El planeta es una esfera de proporciones realistas y su
relieve se genera **a partir del sistema de drenaje**: primero los ríos, para
que siempre bajen y desemboquen sin depresiones malformadas.

El plan completo está en [docs/plan.md](docs/plan.md).

## Estructura

| Carpeta | Contenido |
|---|---|
| `core/` | Núcleo en C++17 sin dependencias de Godot: grilla esférica, ruido, drenaje, clima, mapas, terreno 3D (Surface Nets, LOD, hilos). |
| `src/` | GDExtension: clases expuestas a Godot (`PlanetGenerator`, `PlanetTerrain`). |
| `project/` | Proyecto de Godot con la escena de prueba. |
| `tools/` | Herramienta de consola que genera los mapas en PNG. |
| `tests/` | Pruebas del núcleo. |
| `godot-cpp/` | Submódulo con los bindings de C++ (`godot-4.5-stable`, compatible con 4.7). |

## Compilar en Windows

Requisitos: Visual Studio 2022 (carga de trabajo "Desarrollo para escritorio
con C++"), Python 3 y SCons (`pip install scons`).

```powershell
git clone --recursive https://github.com/TadeoCarabajal/terreno-procedural.git
cd terreno-procedural
python -m SCons platform=windows target=template_debug
```

La primera vez tarda varios minutos porque compila `godot-cpp`. La DLL queda
en `project/bin/`. Después abrí `project/project.godot` con Godot 4.7 y
ejecutá la escena principal (`F5`).

### Vista 3D (escena principal)

Genera el planeta (unos segundos) y te deja volando a 80 m sobre un río.

| Tecla | Acción |
|---|---|
| Mouse | mirar (Esc libera el mouse, clic lo vuelve a capturar) |
| W A S D | moverse |
| E / Q (o Espacio / C) | subir / bajar volando |
| Shift | más rápido |
| Rueda | velocidad de vuelo (de 2 m/s a 200 km/s: se puede salir al espacio) |
| F | alternar volar / caminar (caminando, Espacio salta) |
| Clic izquierdo | excavar una esfera donde apunta la mira |
| Clic derecho | agregar tierra |
| `[` y `]` | radio del pincel (0,5 m a 5 km) |
| Tab | mapa 2D (y Tab en el mapa vuelve al 3D) |
| R | otro planeta |
| H | ocultar el texto |

Si excavás o rellenás donde pasa un río, el texto avisa que se recalculó su
subcuenca. Con un pincel grande (por ejemplo 2 km) podés represar un río y
ver si cambia de camino.

### Mapa 2D

Teclas en el mapa: `1` relieve, `2` caudal, `3` cuencas, `4`
levantamiento, `5` temperatura, `6` precipitación y vientos, `7` biomas,
`R` nueva semilla, `S` guarda el mapa en PNG. Con el mouse sobre el mapa se
ve el clima del lugar (bioma, altura, temperatura, lluvia, caudal).

## Terreno 3D desde GDScript

```gdscript
# PlanetTerrain es un Node3D. focus_path apunta al jugador o a la cámara.
$Terrain.generator = gen            # un PlanetGenerator ya generado
$Terrain.start()                    # Vector3(): elige un lugar junto a un río
var hit: Dictionary = $Terrain.raycast(cam.global_position, -cam.global_basis.z, 500.0)
if hit.hit:
    var r: Dictionary = $Terrain.edit(hit.position, 2.0, false)  # excavar 2 m
    print(r.touched_river, " ", r.rerouted_cells)
print($Terrain.get_location(player.global_position))  # lat, lon, altura, bioma...
```

Los nodos que tengan que acompañar al jugador cuando se mueve el origen van
en el grupo `floating_origin` (o escuchan la señal `origin_shifted`).

## Clima desde GDScript

```gdscript
var gen := PlanetGenerator.new()
gen.seed = 3
gen.generate()                      # relieve + clima + caudales
var c := gen.get_climate_at(Vector3(1, 0.3, 0))
print(c.biome_name, " ", c.temperature, " °C ", c.precipitation, " mm")

# Glaciación: recalcula solo el clima y los ríos, sin volver a erosionar.
gen.equator_temperature = 21.0
gen.pole_temperature = -35.0
gen.regenerate_climate()
```

También hay imágenes por píxel: `get_temperature_image` (°C),
`get_precipitation_image` (mm) y `get_biome_image` (índice de bioma, con
`get_biome_names` y `get_biome_colors`).

## Núcleo, pruebas y herramienta de consola (CMake)

```powershell
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release
build/Release/drainage_preview --seed 3 --res 128 --out .
```

## Prueba rápida de la extensión

```powershell
godot --headless --path project -s res://tests/smoke_test.gd
```

Genera un planeta chico, revisa mapas y clima, carga el terreno 3D, tira un
rayo, excava y prueba el origen flotante.
