/*{
  "DESCRIPTION": "Scale the image around a centre point.",
  "CREDIT": "Palantir",
  "ISFVSN": "2",
  "CATEGORIES": ["Geometry"],
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" },
    { "NAME": "zoom",   "LABEL": "Zoom",   "TYPE": "float",   "DEFAULT": 1.0, "MIN": 0.25, "MAX": 4.0 },
    { "NAME": "center", "LABEL": "Center", "TYPE": "point2D", "DEFAULT": [0.5, 0.5], "MIN": [0.0, 0.0], "MAX": [1.0, 1.0] }
  ]
}*/

void main() {
  vec2 uv = (isf_FragNormCoord - center) / zoom + center;
  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
    gl_FragColor = vec4(0.0);
    return;
  }
  gl_FragColor = IMG_NORM_PIXEL(inputImage, uv);
}
