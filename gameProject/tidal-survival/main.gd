extends Node3D

const TidalWorld = preload("res://world.gd")
const Actor = preload("res://actor.gd")
const HUD = preload("res://hud.gd")
const DAY_LENGTH := 64.0
const NIGHT_LENGTH := 30.0
const CAMERA_OFFSET := Vector3(0.0, 50.0, 33.2)
const SWINGS := [
	{"windup": 0.10, "duration": 0.35, "reach": 2.72, "arc": 2.00, "power": 1.00, "step": 0.28},
	{"windup": 0.09, "duration": 0.38, "reach": 2.88, "arc": 2.36, "power": 1.00, "step": 0.34},
	{"windup": 0.15, "duration": 0.54, "reach": 3.20, "arc": 2.88, "power": 1.40, "step": 0.48},
]
const INPUT_BUFFER := 0.16
const WALK_ACCELERATION := 42.0
const WALK_BRAKING := 58.0
const CRAB_CHARGE_RADIUS := 0.75
const CAMP_RANGE := 2.9
const HARVEST_RANGE := 2.15
const ALTAR_RANGE := 3.3
const CRAB := Actor.Kind.CRAB
const WISP := Actor.Kind.WISP
const GUARDIAN := Actor.Kind.GUARDIAN

var world: TidalWorld
var hud: HUD
var camera: Camera3D
var player: Actor
var guardian: Actor
var enemies: Array[Actor] = []
var projectiles: Array[Dictionary] = []
var effects: Array[Dictionary] = []
var camera_center := Vector3.ZERO
var camera_right := Vector2.RIGHT
var camera_up := Vector2.UP
var day := 1
var at_night := false
var left := DAY_LENGTH
var nights_survived := 0
var coins := 0
var materials := 0
var weapon_level := 0
var armor_level := 0
var night_wave := 0
var next_wave := 0.0
var night_light := 0.0
var dash_time := 0.0
var dash_cooldown := 0.0
var dash_direction := Vector2.ZERO
var dash_buffer := 0.0
var attack_buffer := 0.0
var queued_mouse_aim := false
var combo_window := 0.0
var swing_step := -1
var swing_elapsed := 0.0
var swing_active := false
var swing_connected := false
var swing_direction := Vector2.UP
var invulnerable := 0.0
var heal_clock := 0.0
var boss_cast := 0.0
var boss_pattern := 0
var boss_target := Vector2.ZERO
var boss_radius := 0.0
var boss_tell: MeshInstance3D
var game_over := false
var paused := false
var notice_text := ""
var notice_time := 0.0
var map_clock := 0.0


func _ready() -> void:
	world = TidalWorld.new()
	add_child(world)
	player = _make_actor(Actor.Kind.EXPLORER, world.map_point(world.START), 120, 5.8, 22)
	camera = Camera3D.new()
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 31.5
	camera.far = 150.0
	add_child(camera)
	camera.current = true
	_update_camera(0.0)
	var basis := camera.global_transform.basis
	camera_right = Vector2(basis.x.x, basis.x.z).normalized()
	camera_up = -Vector2(basis.z.x, basis.z.z).normalized()
	hud = HUD.new()
	add_child(hud)
	hud.map_view.atlas = world.map_image
	hud.restart_requested.connect(_restart)
	_spawn_day_enemies()
	_show_notice("白天采集晶石、讨伐小怪。入夜前可回营灯整备。", 7.0)
	_update_hud()


func _physics_process(delta: float) -> void:
	if game_over or paused:
		return
	if guardian == null:
		_tick_cycle(delta)
	_tick_player(delta)
	if game_over:
		return
	_update_camera(delta)
	for enemy in enemies:
		_tick_enemy(enemy, delta)
		if game_over:
			break
	if not game_over:
		_tick_projectiles(delta)
	_tick_effects(delta)
	_update_lighting(delta)
	notice_time = maxf(0.0, notice_time - delta)
	map_clock -= delta
	_update_hud()


func _unhandled_key_input(event: InputEvent) -> void:
	if not event is InputEventKey or not event.pressed or event.echo:
		return
	var key: int = event.physical_keycode if event.physical_keycode else event.keycode
	if game_over:
		if key == KEY_ENTER:
			_restart()
		return
	if key == KEY_P or key == KEY_ESCAPE:
		paused = not paused
		hud.pause_label.visible = paused
		return
	if paused:
		return
	match key:
		KEY_SPACE, KEY_SHIFT:
			dash_buffer = INPUT_BUFFER
		KEY_J:
			_queue_attack(false)
		KEY_E:
			_interact()
		KEY_1:
			_upgrade(true)
		KEY_2:
			_upgrade(false)
		KEY_R:
			_challenge()


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventMouseButton and event.button_index == MOUSE_BUTTON_LEFT and event.pressed and not game_over and not paused:
		_queue_attack(true)


func _tick_cycle(delta: float) -> void:
	left -= delta
	if left <= 0.0:
		if at_night:
			_dawn()
		else:
			_nightfall()
	if at_night:
		next_wave -= delta
		if next_wave <= 0.0 and left > 4.0:
			_spawn_night_wave()
			next_wave = 8.8


func _nightfall() -> void:
	at_night = true
	left = NIGHT_LENGTH
	night_wave = 0
	next_wave = 0.25
	for enemy in enemies:
		_strengthen(enemy)
	_show_notice("夜潮来袭 · 小怪强化，撑到天亮", 5.0)


func _dawn() -> void:
	at_night = false
	left = DAY_LENGTH
	day += 1
	nights_survived += 1
	_clear_enemies()
	world.reset_deposits()
	_spawn_day_enemies()
	player.hp = mini(player.max_hp, player.hp + 28)
	_show_notice("天亮了 · 晶石重新生长，已恢复 28 点生命", 5.0)


func _spawn_day_enemies() -> void:
	for i in world.SPAWNS.size():
		var location := world.map_point(world.SPAWNS[i])
		_spawn_small(WISP if i % 3 == 1 else CRAB, location)


func _spawn_small(kind: Actor.Kind, location: Vector2) -> void:
	var strength := mini(day - 1, 7)
	var is_wisp := kind == WISP
	var enemy := _make_actor(kind, location, (31 if is_wisp else 36) + strength * 3, 2.8 if is_wisp else 3.35, (9 if is_wisp else 11) + strength)
	enemy.attack_delay = 0.55
	enemy.path_clock = 0.0
	if at_night:
		_strengthen(enemy)
	enemies.append(enemy)


func _strengthen(enemy: Actor) -> void:
	enemy.nocturnal = true
	enemy.max_hp += 14
	enemy.hp += 14
	enemy.speed += 1.05
	enemy.damage += 4


func _spawn_night_wave() -> void:
	var sites: Array[Vector2] = []
	for point: Vector2 in world.SPAWNS:
		var at := world.map_point(point)
		if at.distance_to(player.location) >= 7.5:
			sites.append(at)
	sites.sort_custom(func(a: Vector2, b: Vector2) -> bool: return a.distance_squared_to(player.location) < b.distance_squared_to(player.location))
	var count := 3 if night_wave >= 2 else 2
	for i in mini(count, sites.size()):
		_spawn_small(WISP if (i + night_wave) % 3 == 2 else CRAB, sites[i])
	night_wave += 1


func _tick_player(delta: float) -> void:
	dash_cooldown = maxf(0.0, dash_cooldown - delta)
	invulnerable = maxf(0.0, invulnerable - delta)
	if not swing_active:
		combo_window = maxf(0.0, combo_window - delta)
	if dash_buffer > 0.0 and dash_cooldown <= 0.0:
		_start_dash()
	dash_buffer = maxf(0.0, dash_buffer - delta)

	var move := _movement()
	var dashing := dash_time > 0.0
	if move != Vector2.ZERO and not dashing and not swing_active:
		player.facing = move
	var mouse_swing := Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT)
	if mouse_swing or Input.is_physical_key_pressed(KEY_J):
		_queue_attack(mouse_swing)
	if attack_buffer > 0.0 and not dashing and not swing_active:
		var aim := _mouse_direction() if queued_mouse_aim else player.facing
		_start_swing(aim if aim != Vector2.ZERO else player.facing)
	attack_buffer = maxf(0.0, attack_buffer - delta)

	var previous := player.location
	if dashing:
		player.location = world.trace_on_land(previous, dash_direction * 14.2 * minf(delta, dash_time), 0.29)
		dash_time = maxf(0.0, dash_time - delta)
	else:
		var speed := player.speed * (0.49 if swing_active and not swing_connected else (0.72 if swing_active else 1.0))
		var acceleration := WALK_BRAKING if move == Vector2.ZERO else WALK_ACCELERATION
		player.velocity = player.velocity.move_toward(move * speed, acceleration * delta)
		player.location = world.slide_on_land(previous, player.velocity * delta, 0.29)
		player.velocity = (player.location - previous) / maxf(delta, 0.001)
	_place_actor(player)
	var gesture := _tick_swing(delta) if swing_active else (0.17 if dashing else 0.0)
	var visual_motion := ((player.location - previous) / maxf(delta * player.speed, 0.001)).limit_length()
	player.animate(delta, visual_motion, camera_right, night_light, gesture)

	if not at_night and guardian == null and _near_camp() and player.hp < player.max_hp:
		heal_clock += delta
		if heal_clock >= 0.35:
			player.hp = mini(player.max_hp, player.hp + 2)
			heal_clock = 0.0
	else:
		heal_clock = 0.0


func _movement() -> Vector2:
	var x := int(Input.is_physical_key_pressed(KEY_D) or Input.is_physical_key_pressed(KEY_RIGHT)) - int(Input.is_physical_key_pressed(KEY_A) or Input.is_physical_key_pressed(KEY_LEFT))
	var y := int(Input.is_physical_key_pressed(KEY_W) or Input.is_physical_key_pressed(KEY_UP)) - int(Input.is_physical_key_pressed(KEY_S) or Input.is_physical_key_pressed(KEY_DOWN))
	return (camera_right * x + camera_up * y).normalized()


func _mouse_direction() -> Vector2:
	var mouse := get_viewport().get_mouse_position()
	var origin := camera.project_ray_origin(mouse)
	var ray := camera.project_ray_normal(mouse)
	var world_target := origin + ray * ((player.position.y - origin.y) / ray.y)
	return player.location.direction_to(Vector2(world_target.x, world_target.z))


func _start_dash() -> void:
	if dash_cooldown > 0.0:
		return
	dash_direction = _movement()
	if dash_direction == Vector2.ZERO:
		dash_direction = player.facing
	player.facing = dash_direction
	player.velocity = dash_direction * player.speed * 0.54
	dash_buffer = 0.0
	attack_buffer = 0.0
	swing_active = false
	combo_window = 0.0
	dash_time = 0.25
	dash_cooldown = 1.0
	invulnerable = maxf(invulnerable, 0.27)
	_effect(player.location, 0.83, Color(0.55, 0.89, 0.76, 0.42), 0.34)


func _queue_attack(mouse_aim: bool) -> void:
	attack_buffer = INPUT_BUFFER
	queued_mouse_aim = mouse_aim


func _start_swing(aim: Vector2) -> void:
	swing_step = (swing_step + 1) % SWINGS.size() if combo_window > 0.0 else 0
	swing_active = true
	swing_connected = false
	swing_elapsed = 0.0
	swing_direction = aim
	player.facing = aim
	attack_buffer = 0.0


func _tick_swing(delta: float) -> float:
	var swing: Dictionary = SWINGS[swing_step]
	swing_elapsed += delta
	if not swing_connected and swing_elapsed >= swing.windup:
		swing_connected = true
		_resolve_swing(swing)
	if swing_elapsed >= swing.duration:
		swing_active = false
		combo_window = 0.43
		return 0.0
	if not swing_connected:
		return -0.17 * (swing_elapsed / float(swing.windup))
	return lerpf(0.29, 0.0, (swing_elapsed - float(swing.windup)) / (float(swing.duration) - float(swing.windup)))


func _resolve_swing(swing: Dictionary) -> void:
	player.location = world.trace_on_land(player.location, swing_direction * float(swing.step), 0.29)
	_place_actor(player)
	var heavy := swing_step == SWINGS.size() - 1
	var arc_color := Color(1.0, 0.75, 0.36, 0.94) if heavy else Color(1.0, 0.88, 0.63, 0.82)
	_effect(player.location, swing.reach, arc_color, 0.27 if heavy else 0.20, swing_direction, swing.arc, 0.57)
	var reach: float = swing.reach
	var threshold := cos(float(swing.arc) * 0.5)
	for enemy in enemies.duplicate():
		var separation: Vector2 = enemy.location - player.location
		var distance := separation.length()
		if distance > reach or (distance > 0.66 and swing_direction.dot(separation.normalized()) < threshold):
			continue
		if world.trace_on_land(player.location, separation, 0.0).distance_to(enemy.location) > 0.30:
			continue
		_hit_enemy(enemy, roundi(player.damage * float(swing.power)), separation.normalized(), heavy)


func _hit_enemy(enemy: Actor, power: int, direction := Vector2.ZERO, heavy := false) -> void:
	enemy.hp = maxi(0, enemy.hp - power)
	enemy.hit_time = 0.12
	if enemy.hp > 0:
		if enemy != guardian and (heavy or enemy.action == Actor.Action.MOVE):
			if heavy:
				_end_enemy_skill(enemy, 0.31)
			enemy.stagger_time = 0.22 if heavy else 0.075
			enemy.velocity = Vector2.ZERO
			enemy.location = world.trace_on_land(enemy.location, direction * (0.71 if heavy else 0.24), 0.27)
			_place_actor(enemy)
		return
	_effect(enemy.location, 0.85, Color(1.0, 0.71, 0.38, 0.54), 0.30)
	_clear_enemy_warning(enemy)
	enemies.erase(enemy)
	enemy.queue_free()
	if enemy == guardian:
		guardian = null
		_clear_tell()
		_finish(true)
		return
	var bounty := 7 if enemy.kind == WISP else 5
	var ore := 2 if enemy.kind == WISP else 1
	if enemy.nocturnal:
		bounty += 2
	coins += bounty
	materials += ore
	_show_notice("金币 +%d　材料 +%d" % [bounty, ore], 1.15)


func _hurt_player(power: int) -> void:
	if invulnerable > 0.0 or game_over:
		return
	var absorbed := maxi(1, power - armor_level * 2)
	player.hp = maxi(0, player.hp - absorbed)
	player.hit_time = 0.22
	invulnerable = 0.45
	_effect(player.location, 0.7, Color(1.0, 0.36, 0.31, 0.52), 0.22)
	if player.hp == 0:
		_finish(false)


func _tick_enemy(enemy: Actor, delta: float) -> void:
	enemy.attack_delay -= delta
	if enemy.kind == GUARDIAN:
		_tick_guardian(enemy, delta)
		return
	var previous := enemy.location
	if enemy.stagger_time > 0.0:
		enemy.stagger_time -= delta
		enemy.animate(delta, Vector2.ZERO, camera_right, night_light, -0.09)
		return
	if enemy.action != Actor.Action.MOVE:
		_tick_enemy_skill(enemy, delta)
	else:
		_enemy_decide(enemy, delta)
	var pace := ((enemy.location - previous) / maxf(0.001, delta * enemy.speed)).limit_length()
	var gesture := 0.0
	if enemy.action == Actor.Action.WINDUP:
		gesture = -0.17
	elif enemy.action == Actor.Action.CHARGE:
		gesture = 0.20
	enemy.animate(delta, pace, camera_right, night_light, gesture)


func _enemy_decide(enemy: Actor, delta: float) -> void:
	var gap := enemy.location.distance_to(player.location)
	if not at_night and gap > 7.1 and enemy.hp == enemy.max_hp:
		if enemy.location.distance_to(enemy.home) > 0.40:
			_pursue(enemy, enemy.home, delta)
		else:
			enemy.velocity = Vector2.ZERO
		return

	enemy.facing = enemy.location.direction_to(player.location)
	if enemy.kind == CRAB:
		if enemy.attack_delay <= 0.0 and gap <= 4.55 and _start_crab_charge(enemy, gap):
			return
		if gap > 0.95:
			_pursue(enemy, player.location, delta)
		else:
			enemy.velocity = Vector2.ZERO
		return

	if enemy.attack_delay <= 0.0 and gap >= 3.1 and gap <= 8.8:
		_start_wisp_cast(enemy)
	elif gap > 7.3:
		_pursue(enemy, player.location, delta)
	else:
		var turn := 1.0 if posmod(roundi(enemy.home.x * 9.0), 2) == 0 else -1.0
		var tangent := enemy.facing.orthogonal() * turn
		var backoff := clampf((5.3 - gap) * 0.62, -0.62, 1.0)
		var direction := (tangent * 0.58 - enemy.facing * backoff).limit_length()
		var traveled := _move_enemy(enemy, direction, delta)
		if traveled.length_squared() < 0.00002 and gap < 3.1 and enemy.attack_delay <= 0.0:
			_start_wisp_cast(enemy)


func _start_crab_charge(enemy: Actor, gap: float) -> bool:
	var facing := enemy.facing if gap > 0.05 else enemy.velocity.normalized()
	if facing == Vector2.ZERO:
		facing = Vector2.RIGHT
	var travel := clampf(gap + 0.85, 1.65, 5.0)
	var end := world.trace_on_land(enemy.location, facing * travel, 0.27)
	if end.distance_to(enemy.location) < 0.75 or end.distance_to(player.location) > travel - gap + 0.23:
		return false
	_begin_enemy_windup(enemy, 0.43 if enemy.nocturnal else 0.54, facing)
	enemy.action_target = end
	enemy.charge_hit = false
	enemy.warning = _lane_shape(enemy.location, end, CRAB_CHARGE_RADIUS, Color(1.0, 0.36, 0.20, 0.50))
	return true


func _start_wisp_cast(enemy: Actor) -> void:
	var predicted: Vector2 = player.location + player.velocity * 0.18
	var facing := enemy.location.direction_to(predicted)
	if facing == Vector2.ZERO:
		facing = enemy.facing if enemy.facing != Vector2.ZERO else Vector2.RIGHT
	_begin_enemy_windup(enemy, 0.46 if enemy.nocturnal else 0.64, facing)
	var arc := 0.72 if enemy.nocturnal else 0.24
	enemy.warning = _ground_shape(enemy.location, 9.6, Color(0.73, 0.55, 1.0, 0.54), facing, arc)


func _begin_enemy_windup(enemy: Actor, duration: float, facing: Vector2) -> void:
	enemy.action = Actor.Action.WINDUP
	enemy.action_time = duration
	enemy.action_length = duration
	enemy.action_direction = facing
	enemy.facing = facing
	enemy.velocity = Vector2.ZERO


func _tick_enemy_skill(enemy: Actor, delta: float) -> void:
	enemy.action_time -= delta
	match enemy.action:
		Actor.Action.WINDUP:
			if enemy.action_time > 0.0:
				var progress := 1.0 - enemy.action_time / enemy.action_length
				_pulse_warning(enemy.warning, progress)
			elif enemy.kind == CRAB:
				_clear_enemy_warning(enemy)
				enemy.action = Actor.Action.CHARGE
			else:
				_release_wisp_cast(enemy)
		Actor.Action.CHARGE:
			var start: Vector2 = enemy.location
			var speed := 12.4 if enemy.nocturnal else 10.8
			enemy.location = start.move_toward(enemy.action_target, speed * delta)
			_place_actor(enemy)
			var contact := _near_segment(player.location, start, enemy.location, CRAB_CHARGE_RADIUS)
			if contact and not enemy.charge_hit and invulnerable <= 0.0:
				enemy.charge_hit = true
				_hurt_player(enemy.damage)
			if enemy.location.is_equal_approx(enemy.action_target):
				_effect(enemy.location, 0.83, Color(1.0, 0.48, 0.28, 0.46), 0.24)
				_end_enemy_skill(enemy, 0.48 if enemy.nocturnal else 0.58)
		Actor.Action.RECOVER:
			if enemy.action_time <= 0.0:
				enemy.action = Actor.Action.MOVE


func _release_wisp_cast(enemy: Actor) -> void:
	var speed := 8.5 if enemy.nocturnal else 7.6
	var angles := [-0.24, 0.0, 0.24] if enemy.nocturnal else [0.0]
	for angle: float in angles:
		_bolt(enemy.location, enemy.action_direction.rotated(angle), enemy.damage, speed, 9.6 / speed, Color("cfbbff"))
	_effect(enemy.location, 0.72, Color(0.74, 0.64, 1.0, 0.57), 0.23)
	_end_enemy_skill(enemy, 0.34)


func _end_enemy_skill(enemy: Actor, recovery: float) -> void:
	_clear_enemy_warning(enemy)
	enemy.action = Actor.Action.RECOVER
	enemy.action_time = recovery
	enemy.attack_delay = maxf(enemy.attack_delay, recovery + (0.73 if enemy.nocturnal else 0.96))
	enemy.path_clock = 0.0


func _clear_enemy_warning(enemy: Actor) -> void:
	if is_instance_valid(enemy.warning):
		enemy.warning.queue_free()
	enemy.warning = null


func _pursue(enemy: Actor, target: Vector2, delta: float) -> Vector2:
	enemy.path_clock -= delta
	if enemy.path_clock <= 0.0 or enemy.path_target.distance_to(target) >= 2.5:
		enemy.path = world.route(enemy.location, target)
		enemy.path_index = 0
		enemy.path_clock = 0.42
		enemy.path_target = target
	while enemy.path_index < enemy.path.size() and enemy.location.distance_to(enemy.path[enemy.path_index]) < 0.30:
		enemy.path_index += 1
	var waypoint := target
	if enemy.path_index < enemy.path.size():
		waypoint = enemy.path[enemy.path_index]
	var desired := (waypoint - enemy.location).limit_length(enemy.speed * delta) / maxf(enemy.speed * delta, 0.001)
	return _move_enemy(enemy, desired, delta)


func _move_enemy(enemy: Actor, desired: Vector2, delta: float) -> Vector2:
	var previous := enemy.location
	var separation := Vector2.ZERO
	for neighbor in enemies:
		if neighbor == enemy:
			continue
		var gap := enemy.location - neighbor.location
		var distance := gap.length()
		if distance <= 0.001:
			var side := 1.0 if enemy.get_instance_id() < neighbor.get_instance_id() else -1.0
			separation += desired.orthogonal().normalized() * side
		elif distance < 1.62:
			separation += gap / distance * (1.0 - distance / 1.62)
	var steer := (desired + separation.limit_length() * 0.44).limit_length()
	enemy.velocity = enemy.velocity.move_toward(steer * enemy.speed, delta * 24.0)
	enemy.location = world.slide_on_land(previous, enemy.velocity * delta, 0.27)
	if enemy.location.distance_squared_to(previous) < 0.00002 and desired.length_squared() > 0.02:
		enemy.location = world.slide_on_land(previous, desired * enemy.speed * delta * 0.75, 0.27)
	enemy.velocity = (enemy.location - previous) / maxf(delta, 0.001)
	_place_actor(enemy)
	return (enemy.velocity / enemy.speed).limit_length()


func _near_segment(point: Vector2, start: Vector2, end: Vector2, radius: float) -> bool:
	return Geometry2D.get_closest_point_to_segment(point, start, end).distance_squared_to(point) <= radius * radius


func _tick_guardian(enemy: Actor, delta: float) -> void:
	var motion := Vector2.ZERO
	var gesture := 0.0
	enemy.facing = enemy.location.direction_to(player.location)
	if boss_cast > 0.0:
		boss_cast -= delta
		if boss_cast <= 0.0:
			_release_boss_attack(enemy)
			gesture = 0.21
		else:
			_pulse_warning(boss_tell, 1.0 - boss_cast / enemy.action_length)
			gesture = -0.14
	elif enemy.action == Actor.Action.RECOVER:
		enemy.action_time -= delta
		if enemy.action_time <= 0.0:
			enemy.action = Actor.Action.MOVE
	elif enemy.attack_delay <= 0.0 and enemy.location.distance_to(player.location) < 8.0:
		_start_boss_attack(enemy)
	elif enemy.location.distance_to(player.location) > 1.65:
		motion = _pursue(enemy, player.location, delta)
	enemy.animate(delta, motion, camera_right, night_light, gesture)


func _start_boss_attack(enemy: Actor) -> void:
	boss_pattern += 1
	boss_cast = 1.08 if enemy.hp * 2 > enemy.max_hp else 0.82
	enemy.action_length = boss_cast
	enemy.action = Actor.Action.WINDUP
	enemy.velocity = Vector2.ZERO
	boss_radius = 2.65 if boss_pattern % 2 else 3.35
	boss_target = player.location if boss_pattern % 2 else enemy.location
	boss_tell = _ground_shape(boss_target, boss_radius, Color(1.0, 0.36, 0.27, 0.45), Vector2.RIGHT, TAU)
	var mark := boss_tell.material_override as StandardMaterial3D
	mark.emission_enabled = true
	mark.emission = Color("632019")
	mark.emission_energy_multiplier = 0.5


func _release_boss_attack(enemy: Actor) -> void:
	_clear_tell()
	_effect(boss_target, boss_radius, Color(1.0, 0.52, 0.23, 0.72), 0.43)
	if player.location.distance_to(boss_target) <= boss_radius:
		_hurt_player(enemy.damage)
	if boss_pattern % 2 == 0 and not game_over:
		for i in 8:
			_bolt(enemy.location, Vector2.RIGHT.rotated(i * TAU / 8.0 + 0.2), 14, 8.2)
	enemy.action = Actor.Action.RECOVER
	enemy.action_time = 0.46
	enemy.attack_delay = 1.12 if enemy.hp * 2 > enemy.max_hp else 0.78


func _clear_tell() -> void:
	if is_instance_valid(boss_tell):
		boss_tell.queue_free()
	boss_tell = null


func _bolt(origin: Vector2, direction: Vector2, damage: int, speed: float, lifetime := 2.75, tint := Color("eda58d")) -> void:
	var orb := MeshInstance3D.new()
	var sphere := SphereMesh.new()
	sphere.radius = 0.21
	sphere.height = 0.42
	sphere.radial_segments = 8
	sphere.rings = 4
	orb.mesh = sphere
	orb.material_override = _flat(tint)
	orb.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	add_child(orb)
	orb.position = world.position_on_land(origin) + Vector3.UP * 0.65
	projectiles.append({"node": orb, "at": origin, "velocity": direction * speed, "damage": damage, "life": lifetime})


func _tick_projectiles(delta: float) -> void:
	for i in range(projectiles.size() - 1, -1, -1):
		var shot := projectiles[i]
		var previous: Vector2 = shot.at
		var at: Vector2 = previous + shot.velocity * minf(delta, shot.life)
		shot.at = at
		shot.life -= delta
		var orb: MeshInstance3D = shot.node
		orb.position = world.position_on_land(at) + Vector3.UP * 0.65
		var hit := invulnerable <= 0.0 and _near_segment(player.location, previous, at, 0.55)
		if hit:
			_hurt_player(shot.damage)
		if hit or shot.life <= 0.0:
			orb.queue_free()
			projectiles.remove_at(i)
		if game_over:
			return


func _find_deposit() -> Node3D:
	var closest: Node3D
	var distance := HARVEST_RANGE
	for deposit in world.deposits:
		if deposit.visible:
			var gap := player.location.distance_to(Vector2(deposit.position.x, deposit.position.z))
			if gap <= distance:
				closest = deposit
				distance = gap
	return closest


func _interact() -> void:
	if guardian != null:
		return
	var deposit := _find_deposit()
	if deposit != null:
		if at_night:
			_show_notice("晶石将在白天重新显现", 1.7)
			return
		deposit.hide()
		materials += 2
		_effect(Vector2(deposit.position.x, deposit.position.z), 0.65, Color(0.49, 1.0, 0.82, 0.61), 0.34)
		_show_notice("采集晶石　材料 +2", 1.5)
	elif _near_camp():
		_show_notice("营灯处　1 强化攻击　2 强化护甲", 2.8)
	elif _near_altar():
		_challenge()


func _near_camp() -> bool:
	return player.location.distance_to(world.map_point(world.CAMP)) <= CAMP_RANGE


func _near_altar() -> bool:
	return player.location.distance_to(world.map_point(world.ALTAR)) <= ALTAR_RANGE


func _upgrade(weapon: bool) -> void:
	if guardian != null or at_night or not _near_camp():
		_show_notice("白天回到营灯旁才能强化", 1.9)
		return
	var level := weapon_level if weapon else armor_level
	var coin_cost := (10 if weapon else 8) + level * 5
	var material_cost := (6 if weapon else 5) + level * 3
	if coins < coin_cost or materials < material_cost:
		_show_notice("强化需要 %d 金币和 %d 材料" % [coin_cost, material_cost], 2.0)
		return
	coins -= coin_cost
	materials -= material_cost
	if weapon:
		weapon_level += 1
		player.damage += 9
		_show_notice("攻击强化完成　伤害 %d" % player.damage, 2.4)
	else:
		armor_level += 1
		player.max_hp += 22
		player.hp = mini(player.hp + 38, player.max_hp)
		_show_notice("护甲强化完成　生命上限 %d" % player.max_hp, 2.4)
	_effect(player.location, 1.45, Color(0.54, 1.0, 0.74, 0.50), 0.55)


func _boss_unlocked() -> bool:
	return nights_survived >= 1 and weapon_level + armor_level >= 2


func _challenge() -> void:
	if guardian != null:
		return
	if not _near_altar():
		_show_notice("前往北面祭坛发起挑战", 1.9)
	elif not _boss_unlocked():
		_show_notice("撑过 1 个夜晚并完成 2 次强化后即可挑战", 2.7)
	elif at_night:
		_show_notice("黎明后祭坛才会响应", 2.0)
	else:
		_clear_enemies()
		guardian = _make_actor(GUARDIAN, world.map_point(world.BOSS), 234, 3.25, 27)
		guardian.attack_delay = 1.7
		enemies.append(guardian)
		_show_notice("潮闸守卫苏醒 · 离开橙色预警圈后反击", 4.5)
		_effect(guardian.location, 2.0, Color(0.70, 0.84, 0.58, 0.50), 0.58)


func _clear_enemies() -> void:
	for enemy in enemies:
		_clear_enemy_warning(enemy)
		enemy.queue_free()
	enemies.clear()
	for shot in projectiles:
		shot.node.queue_free()
	projectiles.clear()


func _make_actor(kind: Actor.Kind, location: Vector2, health: int, speed: float, damage: int) -> Actor:
	var actor := Actor.new()
	actor.configure(kind, location, health, speed, damage)
	add_child(actor)
	_place_actor(actor)
	return actor


func _place_actor(actor: Actor) -> void:
	actor.position = world.position_on_land(actor.location)


func _update_camera(delta: float) -> void:
	var projection := CAMERA_OFFSET.normalized().y
	var viewport_size := get_viewport().get_visible_rect().size
	var view_width := camera.size * viewport_size.x / maxf(1.0, viewport_size.y)
	var limits := Vector2(maxf(0.0, (world.MAP_SIZE.x - view_width) * 0.5), (world.MAP_SIZE.y - camera.size / projection) * 0.5)
	var offset := (player.location - world.map_point(world.START)) * 0.37
	offset = offset.clamp(-limits, limits)
	var target := Vector3(offset.x, 0.0, offset.y)
	camera_center = camera_center.lerp(target, 1.0 - exp(-delta * 6.2)) if delta > 0.0 else target
	camera.position = camera_center + CAMERA_OFFSET
	camera.look_at(camera_center)


func _update_lighting(delta: float) -> void:
	var goal := 1.0 if at_night else 0.0
	if not at_night and guardian == null and left < 8.0:
		goal = (1.0 - left / 8.0) * 0.54
	night_light = move_toward(night_light, goal, delta * 0.31)
	world.set_light(night_light)
	world.set_altar_ready(_boss_unlocked() and not at_night and guardian == null)


func _effect(at: Vector2, radius: float, color: Color, life: float, direction := Vector2.RIGHT, arc := TAU, inner_ratio := 0.0) -> void:
	var shape := _ground_shape(at, radius, color, direction, arc, inner_ratio)
	effects.append({"node": shape, "color": color, "life": life, "max_life": life})


func _ground_shape(at: Vector2, radius: float, color: Color, direction: Vector2, arc: float, inner_ratio := 0.0) -> MeshInstance3D:
	var mesh := ImmediateMesh.new()
	mesh.surface_begin(Mesh.PRIMITIVE_TRIANGLES)
	var segments := 36 if arc > 4.0 else 18
	var heading := direction.angle() - arc * 0.5
	for index in segments:
		var a := heading + arc * index / segments
		var b := heading + arc * (index + 1) / segments
		var first := Vector3(cos(a), 0, sin(a)) * radius
		var second := Vector3(cos(b), 0, sin(b)) * radius
		mesh.surface_set_color(Color(1.0, 1.0, 1.0, 0.36))
		mesh.surface_add_vertex(first * inner_ratio)
		mesh.surface_set_color(Color.WHITE)
		mesh.surface_add_vertex(first)
		mesh.surface_add_vertex(second)
		if inner_ratio > 0.0:
			mesh.surface_add_vertex(second)
			mesh.surface_set_color(Color(1.0, 1.0, 1.0, 0.36))
			mesh.surface_add_vertex(second * inner_ratio)
			mesh.surface_add_vertex(first * inner_ratio)
	mesh.surface_end()
	return _ground_marker(mesh, at, color)


func _lane_shape(from: Vector2, to: Vector2, width: float, color: Color) -> MeshInstance3D:
	var mesh := ImmediateMesh.new()
	mesh.surface_begin(Mesh.PRIMITIVE_TRIANGLES)
	var segment := to - from
	var normal := segment.normalized().orthogonal() * width
	var offset := Vector3(normal.x, 0.0, normal.y)
	var end := Vector3(segment.x, 0.0, segment.y)
	for band: Vector3 in [Vector3(-1.0, -0.78, 1.0), Vector3(-0.78, 0.78, 0.49), Vector3(0.78, 1.0, 1.0)]:
		var a := offset * band.x
		var b := offset * band.y
		mesh.surface_set_color(Color(1.0, 1.0, 1.0, band.z))
		for vertex: Vector3 in [a, b, end + b, a, end + b, end + a]:
			mesh.surface_add_vertex(vertex)
	mesh.surface_end()
	return _ground_marker(mesh, from, color)


func _pulse_warning(warning: MeshInstance3D, progress: float) -> void:
	var material := warning.material_override as StandardMaterial3D
	var tint := material.albedo_color
	tint.a = lerpf(0.40, 0.86, clampf(progress, 0.0, 1.0))
	material.albedo_color = tint


func _ground_marker(mesh: Mesh, at: Vector2, color: Color) -> MeshInstance3D:
	var shape := MeshInstance3D.new()
	shape.mesh = mesh
	var mat := _flat(color)
	mat.cull_mode = BaseMaterial3D.CULL_DISABLED
	mat.vertex_color_use_as_albedo = true
	mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	shape.material_override = mat
	shape.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	shape.position = world.position_on_land(at) + Vector3.UP * 0.054
	add_child(shape)
	return shape


func _tick_effects(delta: float) -> void:
	for i in range(effects.size() - 1, -1, -1):
		var effect := effects[i]
		effect.life -= delta
		var shape: MeshInstance3D = effect.node
		if effect.life <= 0.0:
			shape.queue_free()
			effects.remove_at(i)
		else:
			var tint: Color = effect.color
			tint.a *= effect.life / effect.max_life
			shape.material_override.albedo_color = tint


func _flat(color: Color) -> StandardMaterial3D:
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.albedo_color = color
	return mat


func _objective() -> String:
	if guardian != null:
		return "首领战 · 击败潮闸守卫"
	if at_night:
		return "夜潮 · 活到天亮"
	if _boss_unlocked():
		return "祭坛已就绪 · 前往北侧挑战"
	return "准备挑战 · 夜晚 %d/1　强化 %d/2" % [mini(nights_survived, 1), mini(weapon_level + armor_level, 2)]


func _interaction() -> String:
	if guardian != null:
		return "橙色地面为攻击预警　·　空格闪避"
	if at_night:
		return "橙色直线是冲锋　·　紫色扇面是弹幕"
	if _near_camp() and not at_night:
		return "1 攻击 +9〔%d 金币 / %d 材料〕　2 生命 +22〔%d 金币 / %d 材料〕" % [10 + weapon_level * 5, 6 + weapon_level * 3, 8 + armor_level * 5, 5 + armor_level * 3]
	if _near_altar():
		return "R 挑战潮闸守卫" if _boss_unlocked() and not at_night else "祭坛 · 撑过一夜并完成两次强化后，白天可挑战"
	if _find_deposit() != null:
		return "E 采集晶石"
	return "采集晶石和狩猎 · 回营灯强化"


func _minimap(at: Vector2) -> Vector2:
	return (at - world.ORIGIN) / (Vector2(world.GRID) * world.TILE)


func _update_hud() -> void:
	var has_boss := guardian != null
	hud.refresh({
		"phase": "夜晚" if at_night else "白天", "day": day, "night": at_night, "left": left,
		"objective": _objective(), "notice": notice_text if notice_time > 0.0 else "", "interaction": _interaction(),
		"hp": player.hp, "max_hp": player.max_hp, "coins": coins, "materials": materials, "upgrades": weapon_level + armor_level,
		"dash": dash_cooldown, "boss": has_boss, "boss_hp": guardian.hp if has_boss else 0, "boss_max_hp": guardian.max_hp if has_boss else 1,
	})
	if map_clock > 0.0:
		return
	map_clock = 0.15
	var sources := PackedVector2Array()
	if not at_night:
		for deposit in world.deposits:
			if deposit.visible:
				sources.push_back(_minimap(Vector2(deposit.position.x, deposit.position.z)))
	var threats := PackedVector2Array()
	for enemy in enemies:
		threats.push_back(_minimap(enemy.location))
	hud.sync_map(_minimap(player.location), _minimap(world.map_point(world.CAMP)), _minimap(world.map_point(world.ALTAR)), sources, threats, _boss_unlocked())


func _show_notice(message: String, seconds: float) -> void:
	notice_text = message
	notice_time = seconds


func _finish(won: bool) -> void:
	game_over = true
	_clear_tell()
	for enemy in enemies:
		_clear_enemy_warning(enemy)
	_update_hud()
	hud.finish(won, nights_survived)


func _restart() -> void:
	get_tree().reload_current_scene()
