shader_type canvas_item;
render_mode unshaded;

uniform vec2 artwork_size;
uniform vec4 light_color : source_color;
uniform int surface_style;
uniform float clock;
uniform float power;
uniform vec2 emitter_uv = vec2(0.5);
varying vec2 local_uv;

void vertex() {
	local_uv = VERTEX / artwork_size + vec2(0.5);
}

void fragment() {
	vec4 art = COLOR;
	float lightness = max(art.r, max(art.g, art.b));
	float chroma = lightness - min(art.r, min(art.g, art.b));
	float band_at = fract(clock * 0.27) * 2.4 - 0.6;
	float reflection = 1.0 - smoothstep(0.025, 0.17, abs(local_uv.x + local_uv.y * 0.34 - band_at));
	float emitter = (0.22 + 0.78 * smoothstep(0.10, 0.38, chroma)) * smoothstep(0.32, 0.84, lightness);
	float breathing = 0.5 + 0.5 * sin(clock * 3.8 - local_uv.y * 5.5);
	vec3 rgb = art.rgb;
	if (surface_style == 2) {
		vec2 disk = (local_uv - vec2(0.5)) * 1.97;
		vec3 normal = vec3(disk, sqrt(max(0.0, 1.0 - dot(disk, disk))));
		vec3 sun = normalize(vec3(sin(clock * 0.50) * 0.99 - 0.16, -0.36, 0.58));
		float daylight = smoothstep(-0.48, 0.53, dot(normal, sun));
		rgb = rgb * mix(vec3(0.40, 0.52, 0.75), vec3(1.13, 1.10, 1.03), daylight);
		rgb += light_color.rgb * reflection * power * 0.21;
	} else if (surface_style == 3) {
		float scan_y = fract(clock * 0.50) * 1.38 - 0.16;
		float scan = 1.0 - smoothstep(0.014, 0.085, abs(local_uv.y - scan_y));
		float focus = 1.0 - smoothstep(0.04, 0.57, distance(local_uv, emitter_uv));
		rgb += light_color.rgb * (scan * 0.50 + power * focus * 0.34) * (0.30 + 0.70 * lightness);
	} else if (surface_style == 1) {
		float focus = 1.0 - smoothstep(0.07, 0.65, distance(local_uv, emitter_uv));
		rgb += light_color.rgb * emitter * (breathing * (0.14 + 0.20 * focus) + 0.23 * reflection + power * 0.64);
	} else if (surface_style == 4) {
		float focus = 1.0 - smoothstep(0.04, 0.65, distance(local_uv, emitter_uv));
		rgb += light_color.rgb * emitter * focus * (0.13 * breathing + 0.34 * power);
	} else {
		rgb += light_color.rgb * (reflection * 0.27 + power * 0.18) * smoothstep(0.27, 0.84, lightness);
	}
	COLOR = vec4(rgb, art.a * (surface_style == 4 ? 1.0 : smoothstep(0.17, 0.69, art.a)));
}
