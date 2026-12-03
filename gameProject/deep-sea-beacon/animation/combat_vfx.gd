extends Node2D
## The effects are sampled by time. Seeking directly to an impact draws the same frame.

const REAR := ["line_warn", "fan_warn", "circle_warn", "field", "trail"]
var events: Array = []
var seconds := 0.0
var rear := false


func _draw() -> void:
	for event: Array in events:
		var kind: String = event[0]
		var age := (seconds - float(event[1])) / float(event[2])
		if age < 0.0 or age >= 1.0 or rear != (kind in REAR):
			continue
		var color: Color = event[3]
		var origin: Vector2 = event[4]
		var target: Vector2 = event[5]
		var extent: float = event[6]
		match kind:
			"line_warn":
				_line_warning(origin, target, color, extent, age)
			"fan_warn":
				_sector(origin, target, color, extent, age, true)
			"circle_warn":
				_circle_warning(origin, color, extent, age)
			"fan":
				_sector(origin, target, color, extent, age, false)
			"bolt":
				_bolt(origin, target, color, extent, age)
			"beam":
				_beam(origin, target, color, extent, age)
			"trail":
				_trail(origin, target, color, extent, age)
			"slash":
				_slash(origin, target, color, extent, age)
			"shield":
				_shield(origin, target, color, extent, age)
			"wave":
				_wave(origin, color, extent, age)
			"field":
				_field(origin, color, extent, age)
			"impact":
				_impact(origin, target, color, extent, age)
			"lock":
				_lock(origin, color, extent, age)
			"link":
				_link(origin, target, color, extent, age)
			"regen":
				_regen(origin, color, extent, age)
			"sync":
				_sync(origin, color, extent, age)
			"drone":
				_drone(origin, target, color, extent, age)


func _snap(point: Vector2) -> Vector2:
	return (point * 0.5).round() * 2.0


func _line(a: Vector2, b: Vector2, color: Color, width: float = 2.0) -> void:
	draw_line(_snap(a), _snap(b), color, width)


func _pixel(at: Vector2, diameter: float, color: Color) -> void:
	var side := maxf(2.0, roundf(diameter / 2.0) * 2.0)
	draw_rect(Rect2(_snap(at) - Vector2.ONE * side * 0.5, Vector2.ONE * side), color)


func _ring(origin: Vector2, radius: float, color: Color, width: float = 2.0, squash: float = 1.0, sides: int = 24) -> void:
	var points := PackedVector2Array()
	for index in range(sides + 1):
		var offset := Vector2.from_angle(TAU * index / sides) * Vector2(radius, radius * squash)
		points.append(_snap(origin + offset))
	draw_polyline(points, color, width)


func _envelope(age: float, rise: float = 0.13, release: float = 0.47) -> float:
	return smoothstep(0.0, rise, age) * (1.0 - smoothstep(release, 1.0, age))


func _line_warning(a: Vector2, b: Vector2, color: Color, extent: float, age: float) -> void:
	var across := (b - a).normalized().orthogonal() * extent * 0.5
	draw_colored_polygon(PackedVector2Array([_snap(a + across), _snap(a - across), _snap(b - across), _snap(b + across)]), Color(color, 0.105 + age * 0.11))
	_line(a + across, b + across, Color(color, 0.69))
	_line(a - across, b - across, Color(color, 0.69))
	var count := maxi(1, floori(a.distance_to(b) / 21.0))
	for index in count:
		var along := float(index) / count
		var point := a.lerp(b, along)
		_line(point - across * 0.51, point + across * 0.51 + (b - a).normalized() * 7.0, Color(color, 0.38 + age * 0.21))


func _sector(a: Vector2, b: Vector2, color: Color, extent: float, age: float, warning: bool) -> void:
	var sweep := 0.49 if warning else 0.59
	var center := (b - a).angle()
	var alpha := 0.46 + age * 0.27 if warning else 0.84 * _envelope(age)
	var radius := extent if warning else lerpf(extent * 0.25, extent, smoothstep(0.0, 0.76, age))
	var outline := PackedVector2Array([_snap(a)])
	for index in 19:
		var heading := center - sweep + 2.0 * sweep * index / 18.0
		outline.append(_snap(a + Vector2.from_angle(heading) * radius))
	draw_colored_polygon(outline, Color(color, alpha * 0.29))
	var closed := outline.duplicate()
	closed.append(_snap(a))
	draw_polyline(closed, Color(color, alpha), 2.0)
	if not warning:
		for index in range(1, 5):
			var ray := center - sweep + 2.0 * sweep * index / 5.0
			_line(a + Vector2.from_angle(ray) * radius * 0.64, a + Vector2.from_angle(ray) * radius, Color(color, alpha * 0.59))


func _circle_warning(origin: Vector2, color: Color, extent: float, age: float) -> void:
	draw_circle(_snap(origin), extent, Color(color, 0.10 + age * 0.09))
	_ring(origin, extent, Color(color, 0.7), 2.0)
	_ring(origin, extent * (1.0 - age * 0.79), Color(color, 0.34), 2.0)
	for index in 12:
		var ray := Vector2.from_angle(index * TAU / 12.0)
		_line(origin + ray * extent, origin + ray * (extent - 9.0), Color(color, 0.88))


func _bolt(a: Vector2, b: Vector2, color: Color, extent: float, age: float) -> void:
	var front := a.lerp(b, age)
	var tail := front - (b - a).normalized() * minf(extent * 2.3, a.distance_to(front))
	_line(tail, front, Color(color, 0.33), extent * 0.67)
	_line(tail.lerp(front, 0.29), front, color, maxf(2.0, extent * 0.23))
	_pixel(front, 5.0, Color("f9ffff"))


func _beam(a: Vector2, b: Vector2, color: Color, extent: float, age: float) -> void:
	var pulse := _envelope(age, 0.08, 0.44)
	var width := maxf(3.0, extent * pulse)
	_line(a, b, Color(color, 0.22 * pulse), width * 1.52)
	_line(a, b, Color(color, 0.78 * pulse), width * 0.66)
	_line(a, b, Color(Color("fff6de"), 0.83 * pulse), maxf(2.0, width * 0.20))
	_ring(a, 8.0 + pulse * 12.0, Color(color, pulse), 2.0, 1.0, 8)


func _trail(a: Vector2, b: Vector2, color: Color, extent: float, age: float) -> void:
	var ink := _envelope(age, 0.08, 0.41)
	var length_vector := b - a
	var across := length_vector.normalized().orthogonal()
	var front := a.lerp(b, smoothstep(0.0, 0.69, age))
	var tail := a.lerp(front, age * 0.65)
	for lane in 5:
		var offset := across * (lane - 2) * extent * 0.135
		var end := front - length_vector.normalized() * (lane % 2) * 11.0
		var start := tail + offset * 0.58
		_line(start, end + offset, Color(color, ink * (0.31 if lane == 2 else 0.18)), 3.0 if lane == 2 else 2.0)
		_pixel(start.lerp(end + offset, 0.53 + lane * 0.06), 3.0, Color(color, ink * 0.48))


func _slash(a: Vector2, b: Vector2, color: Color, extent: float, age: float) -> void:
	var angle := (b - a).angle() - 0.70 + age * 0.70
	var weight := _envelope(age, 0.08, 0.44)
	var radius := extent * (0.76 + 0.35 * age)
	var outline := PackedVector2Array()
	for index in 16:
		var theta := angle - 1.15 + 2.10 * index / 15.0
		outline.append(a + Vector2.from_angle(theta) * radius)
	for index in range(14, 0, -1):
		var theta := angle - 1.15 + 2.10 * index / 15.0
		var inner := radius - sin(PI * index / 15.0) * extent * 0.28 * weight
		outline.append(a + Vector2.from_angle(theta) * inner)
	# Near the first and final frames the crescent is only a line.
	if weight > 0.2:
		draw_colored_polygon(outline, Color(color, 0.60 * weight))
	draw_polyline(outline.slice(0, 16), Color(Color("edfcff"), weight * 0.90), 3.0)


func _shield(a: Vector2, b: Vector2, color: Color, extent: float, age: float) -> void:
	var power := _envelope(age, 0.12, 0.82)
	var direction := (b - a).angle()
	var points := PackedVector2Array()
	for index in 6:
		var heading := direction - 1.05 + 2.10 * index / 5.0
		points.append(_snap(a + Vector2.from_angle(heading) * extent))
	if power > 0.03:
		draw_colored_polygon(points, Color(color, power * 0.16))
	draw_polyline(points, Color(color, power * 0.88), 4.0)
	for index in 5:
		var from := points[index]
		var to := points[index + 1]
		_line(from.lerp(a, 0.13), to.lerp(a, 0.13), Color(color, power * 0.30))
		var flash := points[index].lerp(points[index + 1], fposmod(age * 3.0 + index * 0.27, 1.0))
		_pixel(flash, 5.0, Color(Color("fff8df"), power * 0.87))


func _wave(origin: Vector2, color: Color, extent: float, age: float) -> void:
	var radius := extent * lerpf(0.18, 1.0, 1.0 - pow(1.0 - age, 2.0))
	var opacity := (1.0 - age) * 0.84
	_ring(origin, radius, Color(color, opacity), 4.0, 0.68, 24)
	_ring(origin, radius * 0.88, Color(color, opacity * 0.36), 2.0, 0.68, 24)


func _field(origin: Vector2, color: Color, extent: float, age: float) -> void:
	var power := _envelope(age, 0.09, 0.68)
	var shape := PackedVector2Array()
	for index in 12:
		shape.append(_snap(origin + Vector2.from_angle(TAU * index / 12.0) * Vector2(extent, extent * 0.68)))
	draw_colored_polygon(shape, Color(color, power * 0.12))
	_ring(origin, extent, Color(color, power * 0.63), 2.0, 0.68, 12)
	for index in 12:
		var offset := Vector2.from_angle(TAU * index / 12.0) * Vector2(extent * 0.83, extent * 0.51)
		var flicker := 0.37 + 0.36 * sin(float(index) * 5.0 + age * 15.0)
		_pixel(origin + offset, 3.0, Color(color, power * flicker))


func _impact(a: Vector2, b: Vector2, color: Color, extent: float, age: float) -> void:
	var lift := 1.0 - pow(1.0 - age, 2.4)
	var strength := (1.0 - age) * (1.0 - 0.4 * age)
	_ring(a, lerpf(10.0, extent * 0.94, lift), Color(color, strength * 0.78), 3.0, 0.75, 12)
	if age < 0.23:
		var beam := extent * (0.60 - age * 1.7)
		_line(a - Vector2(beam, 0), a + Vector2(beam, 0), Color(color, strength * 0.82), 3.0)
		_line(a - Vector2(0, beam * 0.62), a + Vector2(0, beam * 0.62), Color(Color("fff5db"), strength * 0.90), 3.0)
		_pixel(a, extent * (0.24 - age * 0.62), Color(Color("fff9ec"), strength))
	var bias := (b - a).normalized().angle()
	for index in 18:
		var spoke := bias + float(index) * 2.39996
		var reach := extent * (0.41 + float((index * 19) % 17) / 20.0)
		var direction := Vector2.from_angle(spoke)
		var point := a + direction * reach * lift + Vector2(0, extent * 0.20 * age * age)
		var tint := Color(color if index % 3 != 0 else Color("fff8dc"), strength)
		_line(point - direction * (7.0 - age * 5.0), point, tint)
		_pixel(point, 4.0 if index % 3 == 0 else 2.0, tint)


func _lock(origin: Vector2, color: Color, extent: float, age: float) -> void:
	var radius := extent * lerpf(1.32, 1.0, smoothstep(0.0, 0.39, age))
	var opacity := _envelope(age, 0.09, 0.76)
	for corner: Vector2 in [Vector2(-1, -1), Vector2(-1, 1), Vector2(1, -1), Vector2(1, 1)]:
		var target := origin + corner * Vector2(radius, radius * 0.70)
		_line(target, target - Vector2(corner.x * 13.0, 0.0), Color(color, opacity), 3.0)
		_line(target, target - Vector2(0.0, corner.y * 13.0), Color(color, opacity), 3.0)
	_pixel(origin, 4.0, Color(color, opacity))


func _link(a: Vector2, b: Vector2, color: Color, extent: float, age: float) -> void:
	var opacity := _envelope(age, 0.1, 0.76)
	var count := maxi(2, floori(a.distance_to(b) / extent))
	for index in count:
		var start := (float(index) + fposmod(age * 4.0, 1.0) * 0.61) / count
		var finish := minf(1.0, start + 0.55 / count)
		_line(a.lerp(b, start), a.lerp(b, finish), Color(color, opacity * 0.78))
	_ring(b, 7.0 + age * 5.0, Color(color, opacity * 0.76), 2.0, 1.0, 6)


func _regen(origin: Vector2, color: Color, extent: float, age: float) -> void:
	var veil := _envelope(age, 0.09, 0.8)
	for index in 12:
		var heading := index * TAU / 12.0 + age * 0.62
		var direction := Vector2.from_angle(heading)
		var radius := extent * (1.0 - age) * (0.70 + float(index % 4) * 0.16)
		var fragment_center := origin + direction * radius
		_line(fragment_center, fragment_center + direction.orthogonal() * 7.0, Color(color, veil), 4.0)
	_ring(origin, extent * (0.78 - age * 0.56), Color(color, veil * 0.72), 2.0, 0.83, 10)


func _sync(origin: Vector2, color: Color, extent: float, age: float) -> void:
	var power := _envelope(age, 0.09, 0.74)
	var radius := lerpf(extent, extent * 0.35, smoothstep(0.0, 0.83, age))
	_ring(origin, radius, Color(color, power * 0.88), 3.0, 0.77, 12)
	_ring(origin, radius * 1.07, Color(Color("8aefff"), power * 0.52), 2.0, 0.77, 24)
	for index in 6:
		var offset := Vector2.from_angle(index * TAU / 6.0 + age * 0.31)
		_line(origin + offset * Vector2(radius * 0.92, radius * 0.69), origin + offset * Vector2(radius * 1.18, radius * 0.86), Color(Color("fff0b7"), power))
	_pixel(origin, 4.0 + power * 6.0, Color(Color("ffffff"), power))


func _drone(a: Vector2, b: Vector2, color: Color, extent: float, age: float) -> void:
	var travel := smoothstep(0.0, 0.42, age)
	var point := a.lerp(b, travel) + Vector2(0.0, -extent * sin(travel * PI))
	var opacity := _envelope(age, 0.08, 0.85)
	draw_rect(Rect2(_snap(point) - Vector2(13, 3), Vector2(26, 5)), Color(color, opacity * 0.71))
	_pixel(point, 10, Color(Color("25415e"), opacity))
	_pixel(point, 5, Color(Color("e8cbff"), opacity))
	_ring(point + Vector2(0, 6), extent * 0.57, Color(color, opacity * 0.48), 2.0, 0.38, 8)
