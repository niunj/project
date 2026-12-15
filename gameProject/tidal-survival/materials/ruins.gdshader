shader_type spatial;
render_mode unshaded, cull_disabled;

uniform sampler2D terrain : source_color, filter_linear_mipmap_anisotropic, repeat_disable;
uniform float night = 0.0;
uniform vec2 camp_uv = vec2(0.55, 0.61);

void fragment() {
	vec3 painted = texture(terrain, UV).rgb;
	vec3 moonlit = painted * vec3(0.37, 0.52, 0.76);
	float distance_to_camp = length((UV - camp_uv) * vec2(1.778, 1.0));
	float lantern = 1.0 - smoothstep(0.015, 0.15, distance_to_camp);
	vec3 lamplit = mix(moonlit, painted * vec3(1.0, 0.76, 0.51), lantern * 0.81);
	ALBEDO = mix(painted, lamplit, night);
}
