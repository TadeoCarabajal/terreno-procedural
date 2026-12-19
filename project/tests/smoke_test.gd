extends SceneTree
## Prueba rápida de la GDExtension sin abrir el editor:
##   godot --headless --path project -s res://tests/smoke_test.gd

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
	print("SMOKE TEST ", "OK" if ok else "FALLÓ")
	quit(0 if ok else 1)
