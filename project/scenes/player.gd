extends CharacterBody3D
## Jugador de prueba para el terreno 3D.
##
## F alterna entre volar (sin colisión) y caminar (con gravedad hacia el
## centro del planeta: el terreno mantiene la vertical del lugar en +Y).
## Clic izquierdo excava, clic derecho agrega tierra, [ y ] cambian el radio
## del pincel, la rueda cambia la velocidad de vuelo, Shift acelera y Esc
## libera el mouse.

signal edited(result: Dictionary, radius: float, add: bool)

@export var terrain_path: NodePath
@export var walk_speed := 5.0
@export var run_speed := 11.0
@export var jump_speed := 5.5
@export var gravity := 9.81
@export var mouse_sensitivity := 0.0025

var flying := true
var fly_speed := 40.0
var brush_radius := 2.0
var waiting_for_ground := false

var _yaw := 0.0
var _pitch := -0.35

@onready var _head: Node3D = $Head
@onready var _camera: Camera3D = $Head/Camera3D
@onready var terrain: PlanetTerrain = get_node(terrain_path)


func _ready() -> void:
	Input.mouse_mode = Input.MOUSE_MODE_CAPTURED


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventMouseMotion and Input.mouse_mode == Input.MOUSE_MODE_CAPTURED:
		_yaw -= event.relative.x * mouse_sensitivity
		_pitch = clampf(_pitch - event.relative.y * mouse_sensitivity, -1.55, 1.55)
	elif event is InputEventMouseButton and event.pressed:
		if Input.mouse_mode != Input.MOUSE_MODE_CAPTURED:
			Input.mouse_mode = Input.MOUSE_MODE_CAPTURED
			return
		match event.button_index:
			MOUSE_BUTTON_LEFT:
				_edit(false)
			MOUSE_BUTTON_RIGHT:
				_edit(true)
			MOUSE_BUTTON_WHEEL_UP:
				fly_speed = minf(fly_speed * 1.25, 200000.0)
			MOUSE_BUTTON_WHEEL_DOWN:
				fly_speed = maxf(fly_speed / 1.25, 2.0)
	elif event is InputEventKey and event.pressed and not event.echo:
		match event.keycode:
			KEY_ESCAPE:
				Input.mouse_mode = Input.MOUSE_MODE_VISIBLE
			KEY_F:
				flying = not flying
				velocity = Vector3.ZERO
			KEY_BRACKETLEFT:
				brush_radius = maxf(brush_radius / 1.5, 0.5)
			KEY_BRACKETRIGHT:
				brush_radius = minf(brush_radius * 1.5, 5000.0)


func _edit(add: bool) -> void:
	var from := _camera.global_position
	var dir := -_camera.global_basis.z
	var hit: Dictionary = terrain.raycast(from, dir, maxf(500.0, brush_radius * 4.0))
	if not hit.hit:
		return
	var result: Dictionary = terrain.edit(hit.position, brush_radius, add)
	edited.emit(result, brush_radius, add)


func _move_input() -> Vector3:
	var v := Vector3.ZERO
	if Input.is_physical_key_pressed(KEY_W): v.z -= 1.0
	if Input.is_physical_key_pressed(KEY_S): v.z += 1.0
	if Input.is_physical_key_pressed(KEY_A): v.x -= 1.0
	if Input.is_physical_key_pressed(KEY_D): v.x += 1.0
	return v


func _physics_process(delta: float) -> void:
	# El cambio de origen puede girar apenas al jugador: la vertical sigue siendo +Y.
	rotation = Vector3(0.0, _yaw, 0.0)
	_head.rotation = Vector3(_pitch, 0.0, 0.0)
	var input := _move_input()
	var fast := Input.is_physical_key_pressed(KEY_SHIFT)

	if flying:
		var dir := _camera.global_basis * input
		if Input.is_physical_key_pressed(KEY_E) or Input.is_physical_key_pressed(KEY_SPACE): dir.y += 1.0
		if Input.is_physical_key_pressed(KEY_Q) or Input.is_physical_key_pressed(KEY_C): dir.y -= 1.0
		velocity = dir.normalized() * fly_speed * (4.0 if fast else 1.0)
		global_position += velocity * delta
		waiting_for_ground = false
		return

	# Caminando: si todavía no hay malla con colisión debajo, se espera en el aire.
	waiting_for_ground = not is_on_floor() and not terrain.is_ready_at(global_position)
	if waiting_for_ground:
		velocity = Vector3.ZERO
		return
	var wish := (global_basis * input).normalized() * (run_speed if fast else walk_speed)
	velocity.x = wish.x
	velocity.z = wish.z
	if is_on_floor():
		if Input.is_physical_key_pressed(KEY_SPACE):
			velocity.y = jump_speed
	else:
		velocity.y -= gravity * delta
	move_and_slide()
