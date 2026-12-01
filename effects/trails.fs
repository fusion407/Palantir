/*{
  "DESCRIPTION": "Motion trails: blends each frame into a persistent buffer that fades slowly.",
  "CREDIT": "Palantir",
  "ISFVSN": "2",
  "CATEGORIES": ["Feedback"],
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" },
    { "NAME": "decay", "LABEL": "Decay", "TYPE": "float", "DEFAULT": 0.9, "MIN": 0.0, "MAX": 0.99 },
    { "NAME": "zoom",  "LABEL": "Drift zoom", "TYPE": "float", "DEFAULT": 1.0, "MIN": 0.95, "MAX": 1.05 }
  ],
  "PASSES": [
    { "TARGET": "accum", "PERSISTENT": true, "FLOAT": true },
    { }
  ]
}*/

void main() {
  vec2 uv = isf_FragNormCoord;
  if (PASSINDEX == 0) {
    // Previous frame, slightly zoomed for a drifting feel, faded, then the new frame on top.
    vec2 prevUv = (uv - 0.5) / zoom + 0.5;
    vec4 prev = IMG_NORM_PIXEL(accum, prevUv) * decay;
    vec4 cur = IMG_THIS_PIXEL(inputImage);
    gl_FragColor = max(prev, cur);
  } else {
    gl_FragColor = IMG_THIS_PIXEL(accum);
  }
}
