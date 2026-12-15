import { phosphorGlsl, scanlineProfiles, screenColorCode, type ScanlineMode, type ScreenColor } from './displayEffects';
import { getLastTvError, linkProgram } from './tvRenderer';

const vertexSource = `
attribute vec2 a_position;
varying vec2 v_uv;
void main() {
  gl_Position = vec4(a_position, 0.0, 1.0);
  v_uv = a_position * vec2(0.5, -0.5) + 0.5;
}`;

// GLSL port of screen.hlsl::scanlineMain from Famiclone
// 419d00e85af66d4a83998d02001c9ef7d0759195 (sungbin, GPL-3.0-only).
const fragmentSource = `
uniform sampler2D u_frame;
uniform vec4 u_scan;
uniform vec4 u_beam;
uniform vec3 u_mask;
varying vec2 v_uv;
${phosphorGlsl}
void main() {
  float row = v_uv.y * u_scan.y;
  vec2 uv = vec2(v_uv.x, (floor(row) + 0.5) / u_scan.y);
  vec3 beam = texture2D(u_frame, uv).rgb;
  if (u_beam.x > 0.0) {
    vec2 halfTexel = vec2(0.5 / u_scan.x, 0.0);
    vec3 left = texture2D(u_frame, uv - halfTexel).rgb;
    vec3 right = texture2D(u_frame, uv + halfTexel).rgb;
    beam = mix(beam, beam * 0.5 + (left + right) * 0.25, u_beam.x);
  }
  float gap = pow(max(cos(row * 6.2831853) * 0.5 + 0.5, 0.0001), u_scan.w);
  float dark = gap * u_scan.z * u_beam.w * (1.0 - u_mask.z * dot(beam, phosphorWeights));
  float column = fract(v_uv.x * u_mask.x / 3.0) * 3.0;
  vec3 pick = step(abs(column - vec3(0.5, 1.5, 2.5)), vec3(0.5));
  vec3 mask = 1.0 - u_mask.y * u_beam.w * (1.0 - pick);
  vec3 lit = clamp(beam * (1.0 - dark) * mask * u_beam.y, 0.0, 1.0);
  gl_FragColor = vec4(screenColor(lit, u_beam.z), 1.0);
}`;

export function createScanlineRenderer(canvas: HTMLCanvasElement) {
  const gl = canvas.getContext('webgl', { alpha: false, antialias: false, preserveDrawingBuffer: true });
  if (!gl) throw new Error('创建 WebGL 上下文失败');

  const program = linkProgram(gl, vertexSource, fragmentSource);
  if (!program) throw new Error(getLastTvError() || '创建扫描线着色程序失败');
  const quad = gl.createBuffer();
  const texture = gl.createTexture();
  if (!quad || !texture) {
    gl.deleteBuffer(quad);
    gl.deleteTexture(texture);
    gl.deleteProgram(program);
    throw new Error('分配扫描线渲染资源失败');
  }

  gl.useProgram(program);
  gl.bindBuffer(gl.ARRAY_BUFFER, quad);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
  const position = gl.getAttribLocation(program, 'a_position');
  gl.enableVertexAttribArray(position);
  gl.vertexAttribPointer(position, 2, gl.FLOAT, false, 0, 0);
  gl.activeTexture(gl.TEXTURE0);
  gl.bindTexture(gl.TEXTURE_2D, texture);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  gl.uniform1i(gl.getUniformLocation(program, 'u_frame'), 0);
  const scanParams = gl.getUniformLocation(program, 'u_scan');
  const beamParams = gl.getUniformLocation(program, 'u_beam');
  const maskParams = gl.getUniformLocation(program, 'u_mask');
  let textureWidth = 0;
  let textureHeight = 0;
  let sampling: number | undefined;

  return {
    draw(data: Uint8ClampedArray, width: number, height: number, mode: ScanlineMode, color: ScreenColor) {
      const frame = new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
      if (width !== textureWidth || height !== textureHeight) {
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, width, height, 0, gl.RGBA, gl.UNSIGNED_BYTE, frame);
        textureWidth = width;
        textureHeight = height;
      } else {
        gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, width, height, gl.RGBA, gl.UNSIGNED_BYTE, frame);
      }

      const profile = scanlineProfiles[mode];
      const filter = profile.blur > 0 ? gl.LINEAR : gl.NEAREST;
      if (sampling !== filter) {
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter);
        sampling = filter;
      }
      const outputWidth = gl.drawingBufferWidth;
      const outputHeight = gl.drawingBufferHeight;
      const strength = Math.max(0, Math.min(1, (outputHeight / height - 1) / 2));
      gl.viewport(0, 0, outputWidth, outputHeight);
      gl.uniform4f(scanParams, width, height, profile.depth, profile.power);
      gl.uniform4f(beamParams, profile.blur, 1 + (profile.gain - 1) * strength, screenColorCode[color], strength);
      gl.uniform3f(maskParams, outputWidth, profile.mask, profile.bloom);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    },
    clear() {
      gl.clearColor(0, 0, 0, 1);
      gl.clear(gl.COLOR_BUFFER_BIT);
    },
    dispose() {
      gl.deleteTexture(texture);
      gl.deleteBuffer(quad);
      gl.deleteProgram(program);
    },
  };
}
