extends Control
## Vista de depuración: genera un planeta con la GDExtension y muestra sus
## mapas equirrectangulares (relieve, drenaje y clima).
##
## Teclas: 1 relieve, 2 caudal, 3 cuencas, 4 levantamiento, 5 temperatura,
## 6 precipitación y vientos, 7 biomas, R nueva semilla, S guardar el mapa
## actual en user://, Tab vuelve a la vista 3D. Con el mouse sobre el mapa se
## ve el clima del lugar.

const MAP_NAMES := ["Relieve", "Caudal", "Cuencas", "Levantamiento",
		"Temperatura", "Precipitación y vientos", "Biomas"]
const FILE_NAMES := ["relieve", "caudal", "cuencas", "levantamiento",
		"temperatura", "precipitacion", "biomas"]

@export var seed_value: int = 3
@export var resolution: int = 128
@export var map_width: int = 2048

var _generator := PlanetGenerator.new()
var _mode := 0
var _busy := false
var _summary := ""

@onready var _map: TextureRect = $Map
@onready var _info: Label = $Info
@onready var _probe: Label = $Probe
@onready var _legend: VBoxContainer = $Legend


func _ready() -> void:
	_build_legend()
	_regenerate()


func _regenerate() -> void:
	if _busy:
		return
	_busy = true
	_info.text = "Generando planeta (semilla %d)..." % seed_value
	_generator.seed = seed_value
	_generator.resolution = resolution
	# La simulación corre en otro hilo para no congelar la ventana.
	var task := WorkerThreadPool.add_task(_generator.generate)
	while not WorkerThreadPool.is_task_completed(task):
		await get_tree().process_frame
	WorkerThreadPool.wait_for_task_completion(task)
	_busy = false
	_show_map()


func _show_map() -> void:
	var image := _generator.get_map(map_width, _mode)
	_map.texture = ImageTexture.create_from_image(image)
	_legend.visible = _mode == PlanetGenerator.MAP_BIOMES
	var s: Dictionary = _generator.get_stats()
	_summary = "%s | semilla %d | %d celdas | tierra %.1f%% | altura máx. %d m | tierra: %.1f °C, %d mm/año | %d ms (clima %d ms)" % [
		MAP_NAMES[_mode], seed_value, s.cells, s.land_fraction * 100.0,
		int(s.max_height_m), s.get("land_temperature_c", 0.0),
		int(s.get("land_precipitation_mm", 0.0)), int(s.generation_ms), int(s.get("climate_ms", 0.0))]
	_info.text = _summary + "\n1-7 cambia el mapa, R nueva semilla, S guarda PNG, Tab vista 3D"


func _build_legend() -> void:
	var names: PackedStringArray = _generator.get_biome_names()
	var colors: PackedColorArray = _generator.get_biome_colors()
	for i in names.size():
		var row := HBoxContainer.new()
		var swatch := ColorRect.new()
		swatch.color = colors[i]
		swatch.custom_minimum_size = Vector2(18, 14)
		var label := Label.new()
		label.text = names[i]
		label.add_theme_color_override("font_outline_color", Color.BLACK)
		label.add_theme_constant_override("outline_size", 4)
		row.add_child(swatch)
		row.add_child(label)
		_legend.add_child(row)


# Dirección en la esfera (Y hacia arriba) del punto del mapa bajo el mouse,
# o Vector3.ZERO si el mouse está fuera del mapa dibujado.
func _direction_under_mouse() -> Vector3:
	if _map.texture == null:
		return Vector3.ZERO
	var tex_size := _map.texture.get_size()
	var scale_factor := minf(_map.size.x / tex_size.x, _map.size.y / tex_size.y)
	var drawn := tex_size * scale_factor
	var origin := _map.global_position + (_map.size - drawn) * 0.5
	var uv := (get_global_mouse_position() - origin) / drawn
	if uv.x < 0.0 or uv.x > 1.0 or uv.y < 0.0 or uv.y > 1.0:
		return Vector3.ZERO
	# Misma convención que tp::equirect_direction.
	var lon := uv.x * TAU - PI
	var lat := PI * 0.5 - uv.y * PI
	return Vector3(cos(lat) * cos(lon), sin(lat), cos(lat) * sin(lon))


func _process(_delta: float) -> void:
	if _busy or not _generator.is_generated():
		_probe.text = ""
		return
	var dir := _direction_under_mouse()
	if dir == Vector3.ZERO:
		_probe.text = ""
		return
	var c: Dictionary = _generator.get_climate_at(dir)
	var lat := rad_to_deg(asin(dir.y))
	var lon := rad_to_deg(atan2(dir.z, dir.x))
	_probe.text = "%.1f°%s %.1f°%s | %s | %d m | %.1f °C | %d mm/año | escorrentía %d mm | caudal %d m³/s" % [
		absf(lat), "N" if lat >= 0.0 else "S", absf(lon), "E" if lon >= 0.0 else "O",
		c.biome_name, int(c.height), c.temperature, int(c.precipitation), int(c.runoff),
		int(c.discharge)]


func _unhandled_key_input(event: InputEvent) -> void:
	var key := event as InputEventKey
	if key == null or not key.pressed or key.echo or _busy:
		return
	match key.keycode:
		KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7:
			_mode = key.keycode - KEY_1
			_show_map()
		KEY_TAB:
			get_tree().change_scene_to_file("res://scenes/planet_terrain.tscn")
		KEY_TAB:
			get_tree().change_scene_to_file("res://scenes/planet_terrain.tscn")
		KEY_R:
			seed_value = randi()
			_regenerate()
		KEY_S:
			var path := "user://%s_%d.png" % [FILE_NAMES[_mode], seed_value]
			_generator.get_map(map_width, _mode).save_png(path)
			_info.text = _summary + "\nGuardado en " + ProjectSettings.globalize_path(path)
