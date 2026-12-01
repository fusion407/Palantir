/*{
  "DESCRIPTION": "Brightness, contrast and saturation.",
  "CREDIT": "Palantir",
  "ISFVSN": "2",
  "CATEGORIES": ["Color"],
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" },
    { "NAME": "brightness", "LABEL": "Brightness", "TYPE": "float", "DEFAULT": 0.0, "MIN": -1.0, "MAX": 1.0 },
    { "NAME": "contrast",   "LABEL": "Contrast",   "TYPE": "float", "DEFAULT": 1.0, "MIN": 0.0,  "MAX": 3.0 },
    { "NAME": "saturation", "LABEL": "Saturation", "TYPE": "float", "DEFAULT": 1.0, "MIN": 0.0,  "MAX": 3.0 }
  ]
}*/

void main() {
  vec4 c = IMG_THIS_PIXEL(inputImage);
  vec3 rgb = (c.rgb - 0.5) * contrast + 0.5 + brightness;
  float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
  rgb = mix(vec3(luma), rgb, saturation);
  gl_FragColor = vec4(clamp(rgb, 0.0, 1.0), c.a);
}
