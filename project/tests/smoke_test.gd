extends SceneTree
## Prueba rápida de la GDExtension sin abrir el editor:
##   godot --headless --path project -s res://tests/smoke_test.gd
## Genera un planeta chico, revisa mapas y clima, y después carga el terreno
## 3D, tira un rayo, excava y prueba el origen flotante.

func _init() -> void:
	var gen := PlanetGenerator.new()
	gen.seed = 3
	gen.resolution = 64
	gen.iterations = 80
	gen.generate()
	var stats: Dictionary = gen.get_stats()
	print("Estadísticas: ", stats)
	var ok := true
	ok = ok and stats.cells == 6 * 64 * 64
	ok = ok and stats.max_height_m > 100.0
	var img: Image = gen.get_map(512, PlanetGenerator.MAP_RELIEF)
	ok = ok and img.get_width() == 512 and img.get_height() == 256
	var heights: Image = gen.get_height_image(256)
	ok = ok and heights.get_format() == Image.FORMAT_RF
	ok = ok and gen.get_river_segments().size() % 2 == 0
	ok = ok and stats.has("land_temperature_c") and stats.has("land_precipitation_mm")
	for mode in [PlanetGenerator.MAP_TEMPERATURE, PlanetGenerator.MAP_PRECIPITATION, PlanetGenerator.MAP_BIOMES]:
		var climate_map: Image = gen.get_map(256, mode)
		ok = ok and climate_map.get_width() == 256
	ok = ok and gen.get_temperature_image(128).get_format() == Image.FORMAT_RF
	ok = ok and gen.get_precipitation_image(128).get_format() == Image.FORMAT_RF
	ok = ok and gen.get_biome_image(128).get_format() == Image.FORMAT_R8
	ok = ok and gen.get_biome_names().size() == gen.get_biome_colors().size()
	var equator: Dictionary = gen.get_climate_at(Vector3(1, 0, 0))
	var pole: Dictionary = gen.get_climate_at(Vector3(0, 1, 0))
	print("Ecuador: ", equator, "\nPolo norte: ", pole)
	ok = ok and equator.temperature > pole.temperature
	# Un planeta más frío (glaciación) recalcula solo el clima.
	gen.equator_temperature = 20.0
	gen.pole_temperature = -35.0
	gen.regenerate_climate()
	ok = ok and gen.get_stats().land_temperature_c < stats.land_temperature_c
	img.save_png("user://smoke_relief.png")
	_ok = ok
	_start_terrain(gen)


# --- Terreno 3D (paso 3): se prueba cuadro a cuadro en _process. ---

var _ok := true
var _terrain: PlanetTerrain
var _focus: Node3D
var _frames := 0
var _phase := 0


func _start_terrain(gen: PlanetGenerator) -> void:
	_focus = Node3D.new()
	_focus.name = "Focus"
	root.add_child(_focus)
	_terrain = PlanetTerrain.new()
	_terrain.max_depth = 15
	root.add_child(_terrain)
	_terrain.focus_path = _terrain.get_path_to(_focus)
	_terrain.generator = gen
	_terrain.start()
	_focus.position = Vector3(0, 30, 0)


func _process(_delta: float) -> bool:
	if _terrain == null:
		return false
	_frames += 1
	if _frames > 3000:
		print("El terreno no terminó de cargar: ", _terrain.get_stats())
		_finish(false)
		return true
	if not _terrain.is_idle():
		return false
	match _phase:
		0:
			var st: Dictionary = _terrain.get_stats()
			print("Terreno cargado en %d cuadros: %s" % [_frames, st])
			_ok = _ok and st.visible > 10 and st.deepest == 15
			_ok = _ok and _terrain.is_ready_at(Vector3(0, 30, 0))
			var hit: Dictionary = _terrain.raycast(Vector3(0, 30, 0), Vector3.DOWN, 500.0)
			print("Rayo hacia abajo: ", hit)
			_ok = _ok and hit.hit and hit.normal.y > 0.3
			var res: Dictionary = _terrain.edit(hit.position, 20.0, false)
			print("Edición: ", res)
			var after: Dictionary = _terrain.raycast(Vector3(0, 30, 0), Vector3.DOWN, 500.0)
			_ok = _ok and after.hit and after.distance > hit.distance + 10.0
			_phase = 1
		1:
			# Origen flotante: al alejarse el foco, el origen se mueve con él.
			_focus.position = Vector3(3000, 30, 0)
			_phase = 2
		2:
			var st2: Dictionary = _terrain.get_stats()
			print("Después de moverse 3 km: ", st2, " foco en ", _focus.position)
			_ok = _ok and st2.rebases >= 1 and _focus.position.length() < 100.0
			_finish(_ok)
	return false


func _finish(ok: bool) -> void:
	_terrain.stop()
	print("SMOKE TEST ", "OK" if ok else "FALLÓ")
	quit(0 if ok else 1)
