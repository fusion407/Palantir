/*{
  "DESCRIPTION": "The audio input: spectrum bars behind the waveforms of the left (top) and right (bottom) channels",
  "CREDIT": "Palantir",
  "ISFVSN": "2",
  "CATEGORIES": ["Audio"],
  "INPUTS": [
    {"NAME": "waveImage", "TYPE": "audio"},
    {"NAME": "fftImage", "TYPE": "audioFFT"},
    {"NAME": "gain", "LABEL": "Gain", "TYPE": "float", "DEFAULT": 1.0, "MIN": 0.0, "MAX": 4.0},
    {"NAME": "color", "LABEL": "Colour", "TYPE": "color", "DEFAULT": [0.2, 0.8, 1.0, 1.0]}
  ]
}*/

void main() {
  vec2 uv = isf_FragNormCoord;
  // Spectrum: more room for the low end (x squared), one bar column per pixel.
  float level = IMG_NORM_PIXEL(fftImage, vec2(uv.x * uv.x, 0.25)).r;
  vec3 col = uv.y < level ? color.rgb * (0.25 + 0.5 * uv.y) : vec3(0.0);
  // Waveforms: row 0 of the audio image is the left channel, row 1 the right; 0.5 is silence.
  float left = (IMG_NORM_PIXEL(waveImage, vec2(uv.x, 0.25)).r - 0.5) * gain * 0.5 + 0.75;
  float right = (IMG_NORM_PIXEL(waveImage, vec2(uv.x, 0.75)).r - 0.5) * gain * 0.5 + 0.25;
  float px = 1.5 / RENDERSIZE.y;
  col += vec3(smoothstep(px, 0.0, abs(uv.y - left)) + smoothstep(px, 0.0, abs(uv.y - right)));
  gl_FragColor = vec4(col, 1.0);
}
