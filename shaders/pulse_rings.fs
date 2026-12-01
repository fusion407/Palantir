/*{
  "DESCRIPTION": "Palantir test generator: concentric rings pulsing at a fixed BPM (BPM clock arrives in M2).",
  "CREDIT": "Palantir",
  "ISFVSN": "2",
  "CATEGORIES": ["Generator"],
  "INPUTS": [
    { "NAME": "bpm",       "TYPE": "float",   "DEFAULT": 128.0, "MIN": 60.0, "MAX": 200.0 },
    { "NAME": "rings",     "TYPE": "float",   "DEFAULT": 10.0,  "MIN": 1.0,  "MAX": 40.0 },
    { "NAME": "center",    "TYPE": "point2D", "DEFAULT": [0.5, 0.5] },
    { "NAME": "invert",    "TYPE": "bool",    "DEFAULT": false }
  ]
}*/

void main() {
  vec2 aspect = vec2(RENDERSIZE.x / RENDERSIZE.y, 1.0);
  float d = length((isf_FragNormCoord - center) * aspect);
  float beat = fract(TIME * bpm / 60.0);
  float pulse = exp(-beat * 6.0);                // sharp attack, fast decay on each beat
  float r = 0.5 + 0.5 * sin(d * rings * 6.2831 - TIME * 3.0);
  float v = smoothstep(0.6, 0.62, r) * (0.35 + 0.65 * pulse);
  if (invert) v = 1.0 - v;
  gl_FragColor = vec4(vec3(v) * vec3(1.0, 0.85, 0.6), 1.0);
}
