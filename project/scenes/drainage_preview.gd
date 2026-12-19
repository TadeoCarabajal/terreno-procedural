extends Control
## Vista de depuración del paso 1: genera un planeta con la GDExtension y
## muestra sus mapas equirrectangulares.
##
## Teclas: 1 relieve, 2 caudal, 3 cuencas, 4 levantamiento,
## R nueva semilla, S guardar el mapa actual en user://

const MAP_NAMES := ["Relieve", "Caudal", "Cuencas", "Levantamiento"]

@export var seed_value: int = 3
@export var resolution: int = 128
@export var map_width: int = 2048

var _generator := PlanetGenerator.new()
var _mode := 0
var _busy := false

@onready var _map: TextureRect = $Map
@onready var _info: Label = $Info


func _ready() -> void:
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
	var s: Dictionary = _generator.get_stats()
	_info.text = "%s | semilla %d | %d celdas | tierra %.1f%% | altura máx. %d m | %d ms\n1-4 cambia el mapa, R nueva semilla, S guarda PNG" % [
		MAP_NAMES[_mode], seed_value, s.cells, s.land_fraction * 100.0,
		int(s.max_height_m), int(s.generation_ms)]


func _unhandled_key_input(event: InputEvent) -> void:
	var key := event as InputEventKey
	if key == null or not key.pressed or key.echo or _busy:
		return
	match key.keycode:
		KEY_1, KEY_2, KEY_3, KEY_4:
			_mode = key.keycode - KEY_1
			_show_map()
		KEY_R:
			seed_value = randi()
			_regenerate()
		KEY_S:
			var path := "user://%s_%d.png" % [MAP_NAMES[_mode].to_lower(), seed_value]
			_generator.get_map(map_width, _mode).save_png(path)
			_info.text += "\nGuardado en " + ProjectSettings.globalize_path(path)
