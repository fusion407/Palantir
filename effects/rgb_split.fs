/*{
  "DESCRIPTION": "Offset the red and blue channels in opposite directions.",
  "CREDIT": "Palantir",
  "ISFVSN": "2",
  "CATEGORIES": ["Color", "Glitch"],
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" },
    { "NAME": "amount", "LABEL": "Amount", "TYPE": "float", "DEFAULT": 0.01, "MIN": 0.0, "MAX": 0.1 },
    { "NAME": "angle",  "LABEL": "Angle",  "TYPE": "float", "DEFAULT": 0.0,  "MIN": 0.0, "MAX": 6.2832 }
  ]
}*/

void main() {
  vec2 uv = isf_FragNormCoord;
  vec2 d = amount * vec2(cos(angle), sin(angle));
  vec4 r = IMG_NORM_PIXEL(inputImage, uv + d);
  vec4 g = IMG_NORM_PIXEL(inputImage, uv);
  vec4 b = IMG_NORM_PIXEL(inputImage, uv - d);
  gl_FragColor = vec4(r.r, g.g, b.b, max(max(r.a, g.a), b.a));
}
