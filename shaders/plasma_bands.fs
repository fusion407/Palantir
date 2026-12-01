/*{
  "DESCRIPTION": "Palantir test generator: drifting plasma bands.",
  "CREDIT": "Palantir",
  "ISFVSN": "2",
  "CATEGORIES": ["Generator"],
  "INPUTS": [
    { "NAME": "speed",  "TYPE": "float", "DEFAULT": 0.6, "MIN": 0.0, "MAX": 4.0 },
    { "NAME": "scale",  "TYPE": "float", "DEFAULT": 6.0, "MIN": 1.0, "MAX": 30.0 },
    { "NAME": "tint",   "TYPE": "color", "DEFAULT": [0.2, 0.6, 1.0, 1.0] }
  ]
}*/

void main() {
  vec2 uv = isf_FragNormCoord;
  vec2 p = (uv - 0.5) * vec2(RENDERSIZE.x / RENDERSIZE.y, 1.0) * scale;
  float t = TIME * speed;
  float v = sin(p.x + t) + sin(p.y * 1.3 - t * 0.7) + sin(length(p) * 1.7 - t * 1.3);
  vec3 col = 0.5 + 0.5 * cos(v * 1.4 + vec3(0.0, 2.1, 4.2));
  gl_FragColor = vec4(mix(col, tint.rgb, 0.35), 1.0);
}
