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
	img.save_png("user://smoke_relief.png")
	print("SMOKE TEST ", "OK" if ok else "FALLÓ")
	quit(0 if ok else 1)
