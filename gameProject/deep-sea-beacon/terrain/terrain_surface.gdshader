shader_type canvas_item;
render_mode unshaded;

// World coordinates anchor the material motion through chunk loads and origin shifts.
uniform vec2 absolute_origin;
varying vec2 ground_position;

void vertex() {
	ground_position = (MODEL_MATRIX * vec4(VERTEX, 0.0, 1.0)).xy + absolute_origin;
}

void fragment() {
	vec4 ground = COLOR;
	vec2 p = floor(ground_position / 3.0);
	vec3 rgb = ground.rgb;
	if (ground.a < 0.31) {
		float wave = sin(p.y * 0.20 + sin(p.x * 0.080 + TIME * 0.66) * 1.9 - TIME * 1.20);
		float crest = smoothstep(0.76, 0.99, wave) * (0.44 + 0.56 * sin(p.x * 0.058 + p.y * 0.086 + TIME * 0.60));
		rgb += vec3(0.065, 0.18, 0.20) * max(crest, 0.0) + wave * 0.023;
	} else if (ground.a < 0.58) {
		float shearing = sin(p.y * 0.19 + sin(p.x * 0.09 - TIME * 0.7) * 1.8 - TIME * 1.4);
		float heat = smoothstep(0.18, 0.98, shearing);
		rgb += vec3(0.09, 0.24, 0.11) * heat;
	} else if (ground.a < 0.75) {
		float glint = smoothstep(0.97, 1.0, sin(p.x * 0.27 + p.y * 0.56 - TIME * 1.10));
		rgb += vec3(0.055, 0.074, 0.082) * glint;
	} else if (ground.a < 0.90) {
		float drift = sin(p.x * 0.043 + p.y * 0.19 + TIME * 0.72) * sin(p.y * 0.039 + TIME * 0.48);
		rgb += vec3(0.082, 0.067, 0.045) * smoothstep(0.72, 1.0, drift);
	}
	COLOR = vec4(rgb, 1.0);
}
