// Ported from sungbin's Ember (GPL-3.0-only), Famiclone commit
// 419d00e85af66d4a83998d02001c9ef7d0759195, ember/win32/app/src/platform/display/.
// The profile values are from screen-window.cpp. The phosphor constants are from screen.hlsl.
export const scanlineProfiles = {
  soft:     { depth: 0.45, power: 1.0, blur: 0.5, mask: 0.0, bloom: 0.5, gain: 1.20 },
  standard: { depth: 0.60, power: 1.5, blur: 0.0, mask: 0.0, bloom: 0.5, gain: 1.23 },
  ntsc:     { depth: 0.55, power: 1.5, blur: 1.0, mask: 0.2, bloom: 0.5, gain: 1.40 },
  pal:      { depth: 0.65, power: 2.5, blur: 0.0, mask: 0.2, bloom: 0.4, gain: 1.40 },
};

export type ScanlineMode = keyof typeof scanlineProfiles;
export type RenderMode = 'webgl' | 'canvas2d' | ScanlineMode;

export const renderModeLabels: Record<RenderMode, string> = {
  webgl: '3D 电视',
  canvas2d: 'Canvas2D',
  soft: '扫描线（柔和）',
  standard: '扫描线（标准）',
  ntsc: 'NTSC 电视',
  pal: 'PAL-D 电视',
};

// sungbindev/Ember 0f191d74, win32/app/src/platform/display/screen.hlsl:
// 0 = full color, 1 = green phosphor, 2 = grayscale.
export const screenColors = { color: '彩色', green: '绿屏', gray: '黑白' } as const;
export type ScreenColor = keyof typeof screenColors;
export const screenColorCode: Record<ScreenColor, number> = { color: 0, green: 1, gray: 2 };

const phosphorWeights = [0.299, 0.587, 0.114] as const;
const phosphorGreen = [0.2, 1.0, 0.25] as const;

export const phosphorGlsl = `
const vec3 phosphorWeights = vec3(${phosphorWeights.join(', ')});
const vec3 phosphorGreen = vec3(${phosphorGreen.map(value => value === 1 ? '1.0' : value).join(', ')});
vec3 screenColor(vec3 rgb, float mode) {
  vec3 tint = mix(phosphorGreen, vec3(1.0), clamp(mode - 1.0, 0.0, 1.0));
  return mix(rgb, dot(rgb, phosphorWeights) * tint, clamp(mode, 0.0, 1.0));
}`;

/** Apply the tint to a copy, leaving the emulator frame and alpha intact. */
export function tintPixels(pixels: Uint8ClampedArray, color: ScreenColor): void {
  if (color === 'color') return;
  const tint = color === 'green' ? phosphorGreen : [1, 1, 1];
  for (let i = 0; i < pixels.length; i += 4) {
    const luma = pixels[i] * phosphorWeights[0]
      + pixels[i + 1] * phosphorWeights[1]
      + pixels[i + 2] * phosphorWeights[2];
    pixels[i] = luma * tint[0];
    pixels[i + 1] = luma * tint[1];
    pixels[i + 2] = luma * tint[2];
  }
}
