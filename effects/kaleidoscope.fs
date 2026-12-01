/*{
  "DESCRIPTION": "Mirror the image into rotating wedge segments.",
  "CREDIT": "Palantir",
  "ISFVSN": "2",
  "CATEGORIES": ["Geometry"],
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" },
    { "NAME": "segments", "LABEL": "Segments", "TYPE": "float", "DEFAULT": 6.0, "MIN": 2.0, "MAX": 24.0 },
    { "NAME": "rotation", "LABEL": "Rotation", "TYPE": "float", "DEFAULT": 0.0, "MIN": 0.0, "MAX": 6.2832 }
  ]
}*/

void main() {
  vec2 aspect = vec2(RENDERSIZE.x / RENDERSIZE.y, 1.0);
  vec2 p = (isf_FragNormCoord - 0.5) * aspect;
  float r = length(p);
  float a = atan(p.y, p.x) + rotation;
  float wedge = 6.2831853 / floor(segments);
  a = mod(a, wedge);
  a = abs(a - wedge * 0.5);   // mirror inside the wedge
  vec2 q = vec2(cos(a), sin(a)) * r / aspect + 0.5;
  gl_FragColor = IMG_NORM_PIXEL(inputImage, clamp(q, 0.0, 1.0));
}
