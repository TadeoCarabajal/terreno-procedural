# Terreno procedural

Motor de mundos procedurales para **Godot 4.7**, con la lógica pesada en
**C++ (GDExtension)**. El planeta es una esfera de proporciones realistas y su
relieve se genera **a partir del sistema de drenaje**: primero los ríos, para
que siempre bajen y desemboquen sin depresiones malformadas.

El plan completo está en [docs/plan.md](docs/plan.md).

## Estructura

| Carpeta | Contenido |
|---|---|
| `core/` | Núcleo en C++17 sin dependencias de Godot: grilla esférica, ruido, drenaje, clima, mapas. |
| `src/` | GDExtension: clases expuestas a Godot (`PlanetGenerator`). |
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
scons platform=windows target=template_debug
```

La primera vez tarda varios minutos porque compila `godot-cpp`. La DLL queda
en `project/bin/`. Después abrí `project/project.godot` con Godot 4.7 y
ejecutá la escena principal.

Teclas en la escena: `1` relieve, `2` caudal, `3` cuencas, `4`
levantamiento, `5` temperatura, `6` precipitación y vientos, `7` biomas,
`R` nueva semilla, `S` guarda el mapa en PNG. Con el mouse sobre el mapa se
ve el clima del lugar (bioma, altura, temperatura, lluvia, caudal).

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
