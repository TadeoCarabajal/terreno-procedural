extends Node3D
## Escena 3D del planeta: genera el relieve y el clima, arranca el terreno
## con Surface Nets y muestra un HUD con el lugar y el estado del streaming.
##
## Tab abre el mapa 2D, R genera otro planeta, H oculta el HUD.

@export var seed_value: int = 3
@export var resolution: int = 256

var _generator := PlanetGenerator.new()
var _busy := false
var _message := ""
var _message_time := 0.0

@onready var terrain: PlanetTerrain = $Terrain
@onready var player: CharacterBody3D = $Player
@onready var _camera: Camera3D = $Player/Head/Camera3D
@onready var _info: Label = $HUD/Info
@onready var _loading: Label = $HUD/Loading


func _ready() -> void:
	player.edited.connect(_on_edited)
	_generate()


func _generate() -> void:
	if _busy:
		return
	_busy = true
	terrain.stop()
	_loading.visible = true
	_loading.text = "Generando planeta (semilla %d, %d celdas por lado)..." % [seed_value, resolution]
	_generator.seed = seed_value
	_generator.resolution = resolution
	var task := WorkerThreadPool.add_task(_generator.generate)
	while not WorkerThreadPool.is_task_completed(task):
		await get_tree().process_frame
	WorkerThreadPool.wait_for_task_completion(task)
	terrain.generator = _generator
	terrain.start()
	# El origen queda en el suelo del punto de partida, junto a un río.
	player.flying = true
	player.velocity = Vector3.ZERO
	player.global_position = Vector3(0.0, 80.0, 0.0)
	_loading.text = "Cargando terreno..."
	_busy = false


func _on_edited(result: Dictionary, radius: float, add: bool) -> void:
	var verb := "Agregaste" if add else "Excavaste"
	_message = "%s una esfera de %.1f m." % [verb, radius]
	if result.touched_river:
		_message += " Tocaste un río: se recalculó su subcuenca (%d celdas)" % result.basin_cells
		if result.rerouted_cells > 0:
			_message += " y el río cambió de camino en %d celdas." % result.rerouted_cells
		else:
			_message += "; el río sigue por el mismo camino."
	_message_time = 6.0


func _process(delta: float) -> void:
	_message_time = maxf(_message_time - delta, 0.0)
	if not terrain.is_running():
		return
	if _loading.visible and terrain.is_ready_at(player.global_position - Vector3(0, 80, 0)):
		_loading.visible = false
	var loc: Dictionary = terrain.get_location(player.global_position)
	var st: Dictionary = terrain.get_stats()
	var ground := terrain.get_ground_height(player.global_position)
	_update_camera_range(loc.altitude, ground)
	var lines := PackedStringArray()
	lines.append("%.4f°%s %.4f°%s | altura %d m (suelo %d m) | %s | %.1f °C | %d mm/año" % [
		absf(loc.latitude), "N" if loc.latitude >= 0.0 else "S",
		absf(loc.longitude), "E" if loc.longitude >= 0.0 else "O",
		int(loc.altitude), int(ground), loc.get("biome_name", "?"),
		loc.get("temperature", 0.0), int(loc.get("precipitation", 0.0))])
	var mode := "volando a %d m/s (rueda cambia)" % int(player.fly_speed) if player.flying else "caminando"
	if player.waiting_for_ground:
		mode += " (esperando el terreno)"
	lines.append("%s | pincel %.1f m ([ ]) | %d FPS" % [mode, player.brush_radius, Engine.get_frames_per_second()])
	lines.append("chunks %d visibles de %d | %d k triángulos | cola %d (+%d en Godot) | %.1f ms por chunk | vóxel %.2f m | ediciones %d | ríos recalculados %d" % [
		st.visible, st.nodes, int(st.triangles / 1000), st.queued, st.pending_events, st.build_ms,
		st.voxel, st.edits, st.river_recalcs])
	lines.append("WASD mover, E/Q subir/bajar, F volar/caminar, clic izq. excavar, clic der. agregar, Tab mapa, R otro planeta, H ocultar")
	if _message_time > 0.0:
		lines.append(_message)
	_info.text = "\n".join(lines)


# Planos de recorte según la altura: cerca del suelo hace falta un plano
# cercano chico; desde el espacio, ver hasta el otro lado del horizonte. La
# relación lejano/cercano se mantiene acotada para que el búfer de
# profundidad y el recorte de luces de Godot no pierdan precisión.
func _update_camera_range(altitude: float, ground: float) -> void:
	var above := maxf(altitude - ground, 1.0)
	var radius := 6371000.0
	var horizon := sqrt(2.0 * radius * maxf(altitude, 1.0) + altitude * altitude)
	_camera.near = clampf(above * 0.002, 0.1, 200.0)
	_camera.far = clampf(horizon + 300000.0, 300000.0, 30000000.0)
	# Bruma más fina con la altura (escala de la atmósfera ~8 km) y cielo que
	# se oscurece al salir de ella.
	var env: Environment = $WorldEnvironment.environment
	env.fog_density = 0.00003 * exp(-maxf(altitude, 0.0) / 8000.0)
	env.background_energy_multiplier = lerpf(1.0, 0.05, smoothstep(30000.0, 300000.0, altitude))


func _unhandled_key_input(event: InputEvent) -> void:
	var key := event as InputEventKey
	if key == null or not key.pressed or key.echo:
		return
	match key.keycode:
		KEY_TAB:
			get_tree().change_scene_to_file("res://scenes/drainage_preview.tscn")
		KEY_R:
			seed_value = randi()
			_generate()
		KEY_H:
			$HUD.visible = not $HUD.visible
