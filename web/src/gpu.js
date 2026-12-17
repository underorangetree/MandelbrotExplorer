// GPU double-single renderers for the static web page.
//
// Both backends implement the same double-single (two float32 values, ~48-bit
// precision) direct Mandelbrot recurrence as shaders/mandelbrot_ds.comp and
// src/CudaKernel.cu (mandelbrot_ds). The WebGL2 path uses a fragment shader
// (widest browser support); WebGPU uses a compute shader. Coordinates are
// precomputed per column/row in double on the CPU and uploaded as (hi, lo)
// pairs so only the iteration arithmetic runs in double-single.

import { buildColorMapRgba, smoothTable, SMOOTH_TABLE_SEGMENTS } from './palette.js';

export const GPU_EXPORT_TILE_SIZE = 1024;
const COLOR_MAP_TEXTURE_WIDTH = 1024;

function splitDouble(value) {
  const hi = Math.fround(value);
  const lo = Math.fround(value - hi);
  return [hi, lo];
}

function buildCoordinateArrays(width, height, zoom, cx, cy) {
  if (!(zoom > 0) || !Number.isFinite(zoom) || !Number.isFinite(cx) || !Number.isFinite(cy)) {
    throw new Error('无效的视图参数');
  }
  const delta = 4.0 / Math.max(width, height) / zoom;
  if (!Number.isFinite(delta) || delta === 0) {
    throw new Error('缩放超出 double-single 可表示范围');
  }
  const halfWidth = Math.floor(width / 2);
  const halfHeight = Math.floor(height / 2);
  const rData = new Float32Array(width * 2);
  const iData = new Float32Array(height * 2);
  for (let x = 0; x < width; x += 1) {
    const value = cx + (x - halfWidth) * delta;
    const [hi, lo] = splitDouble(value);
    if (!Number.isFinite(hi) || !Number.isFinite(lo)) {
      throw new Error('视图中心超出 double-single 可表示范围');
    }
    rData[x * 2] = hi;
    rData[x * 2 + 1] = lo;
  }
  for (let y = 0; y < height; y += 1) {
    const value = cy + (y - halfHeight) * delta;
    const [hi, lo] = splitDouble(value);
    if (!Number.isFinite(hi) || !Number.isFinite(lo)) {
      throw new Error('视图中心超出 double-single 可表示范围');
    }
    iData[y * 2] = hi;
    iData[y * 2 + 1] = lo;
  }
  return { rData, iData };
}

function paletteKeyOf(config) {
  const colorKey = config.colorKey || JSON.stringify(config.color);
  return `${config.maxIterations}|${colorKey}`;
}

class QueuedRenderer {
  constructor() {
    this.pending = Promise.resolve();
  }

  renderFrame(options) {
    const run = async () => {
      if (options.shouldSkip && options.shouldSkip()) return null;
      return this._renderFrame(options);
    };
    const result = this.pending.then(run, run);
    this.pending = result.catch(() => {});
    return result;
  }
}

// ---------------------------------------------------------------------------
// WebGL2 fragment shader backend

const WEBGL_VERTEX_SHADER = `#version 300 es
void main() {
  vec2 pos = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);
}
`;

const WEBGL_FRAGMENT_SHADER = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;

uniform sampler2D uRData;
uniform sampler2D uIData;
uniform sampler2D uColorMap;
uniform sampler2D uSmoothTable;
uniform ivec4 uMeta; // width, height, maxIterations, colorMapWidth
uniform ivec4 uTile; // x, y, width, height
uniform int uSmooth;
uniform sampler2D uOpaqueTex;

out vec4 outColor;

// ANGLE/D3D11 shader compilers algebraically simplify the error-free
// transformations in double-single arithmetic (for example turning
// e - ((p + e) - p) into 0). Adding a zero loaded once from a 1x1 texture
// keeps the compiler from folding intermediates away; a uniform zero was not
// reliable on ANGLE/D3D11. gOpaqueZero is 0, so the value is unchanged.
float gOpaqueZero;

float opaque(float x) {
  return x + gOpaqueZero;
}

vec2 ds_add(vec2 a, vec2 b) {
  float s = opaque(a.x + b.x);
  float v = opaque(s - a.x);
  float t0 = opaque(s - v);
  float t1 = opaque(a.x - t0);
  float t2 = opaque(b.x - v);
  float t3 = opaque(t1 + t2);
  float t4 = opaque(t3 + a.y);
  float e = opaque(t4 + b.y);
  float hi = opaque(s + e);
  float hi_minus_s = opaque(hi - s);
  return vec2(hi, opaque(e - hi_minus_s));
}

vec2 ds_sub(vec2 a, vec2 b) {
  return ds_add(a, vec2(-b.x, -b.y));
}

vec2 ds_mul(vec2 a, vec2 b) {
  float p = opaque(a.x * b.x);
  // Dekker/Veltkamp split (same as the WGSL/CUDA implementation), with
  // opaque barriers so the compiler cannot fold ca - (ca - a.x) back to a.x.
  float ca = opaque(4097.0 * a.x);
  float a_hi = opaque(ca - opaque(ca - a.x));
  float a_lo = opaque(a.x - a_hi);
  float cb = opaque(4097.0 * b.x);
  float b_hi = opaque(cb - opaque(cb - b.x));
  float b_lo = opaque(b.x - b_hi);
  float hh = opaque(a_hi * b_hi);
  float e = opaque(hh - p);
  float t1 = opaque(a_hi * b_lo);
  float t2 = opaque(a_lo * b_hi);
  float t3 = opaque(t1 + t2);
  e = opaque(e + t3);
  float t4 = opaque(a_lo * b_lo);
  e = opaque(e + t4);
  float t5 = opaque(a.x * b.y);
  float t6 = opaque(a.y * b.x);
  float t7 = opaque(t5 + t6);
  e = opaque(e + t7);
  float hi = opaque(p + e);
  float hi_minus_p = opaque(hi - p);
  return vec2(hi, opaque(e - hi_minus_p));
}

float ds_value(vec2 a) {
  return a.x + a.y;
}

ivec2 map_coord(int index) {
  return ivec2(index % uMeta.w, index / uMeta.w);
}

vec4 fetch_color(int index) {
  return texelFetch(uColorMap, map_coord(index), 0);
}

void main() {
  gOpaqueZero = texelFetch(uOpaqueTex, ivec2(0, 0), 0).r;
  ivec2 frag = ivec2(gl_FragCoord.xy);
  int px = uTile.x + frag.x;
  int py = uTile.y + frag.y;
  vec2 cr = texelFetch(uRData, ivec2(px, 0), 0).rg;
  vec2 ci = texelFetch(uIData, ivec2(py, 0), 0).rg;
  int max_iter = uMeta.z;

  vec2 y2 = ds_mul(ci, ci);
  vec2 y2_over_4 = ds_mul(y2, vec2(0.25, 0.0));
  vec2 xq = ds_add(cr, vec2(-0.25, 0.0));
  vec2 q = ds_add(ds_mul(xq, xq), y2);
  bool in_cardioid = ds_value(ds_mul(q, ds_add(q, xq))) <= ds_value(y2_over_4);
  vec2 xp1 = ds_add(cr, vec2(1.0, 0.0));
  bool in_bulb = ds_value(ds_add(ds_mul(xp1, xp1), y2)) <= 0.0625;

  int iter = 0;
  float escape_r2 = 0.0;
  if (in_cardioid || in_bulb) {
    iter = max_iter;
  } else {
    vec2 r = vec2(0.0, 0.0);
    vec2 im = vec2(0.0, 0.0);
    vec2 ri = vec2(0.0, 0.0);
    vec2 r2 = vec2(0.0, 0.0);
    vec2 i2 = vec2(0.0, 0.0);
    while (ds_value(ds_add(r2, i2)) < 4.0 && iter < max_iter) {
      im = ds_add(ds_mul(vec2(2.0, 0.0), ri), ci);
      r = ds_add(ds_sub(r2, i2), cr);
      i2 = ds_mul(im, im);
      r2 = ds_mul(r, r);
      ri = ds_mul(r, im);
      iter++;
    }
    escape_r2 = ds_value(ds_add(r2, i2));
  }

  vec3 color;
  if (uSmooth == 0 || iter >= max_iter) {
    color = fetch_color(iter).rgb;
  } else {
    float value = clamp(escape_r2, 4.0, 256.0);
    float scaled = (value - 4.0) * (512.0 / 252.0);
    int table_index = int(scaled);
    if (table_index >= 512) table_index = 511;
    if (table_index < 0) table_index = 0;
    float fraction = scaled - float(table_index);
    float a = texelFetch(uSmoothTable, ivec2(table_index, 0), 0).r;
    float b = texelFetch(uSmoothTable, ivec2(table_index + 1, 0), 0).r;
    float correction = a + (b - a) * fraction;
    float max_position = max_iter > 1 ? float(max_iter - 1) : 0.0;
    float position = float(iter) + correction;
    if (!(position >= 0.0)) position = 0.0;
    else if (position > max_position) position = max_position;
    int index = int(position);
    if (index >= max_iter) index = max_iter - 1;
    if (index < 0) index = 0;
    int next = index + 1 < max_iter ? index + 1 : index;
    float t = position - float(index);
    vec3 ca = floor(fetch_color(index).rgb * 255.0 + 0.5);
    vec3 cb = floor(fetch_color(next).rgb * 255.0 + 0.5);
    vec3 blended = floor(ca + (cb - ca) * t + 0.5);
    color = clamp(blended, 0.0, 255.0) / 255.0;
  }
  outColor = vec4(color, 1.0);
}
`;

function compileShader(gl, type, source) {
  const shader = gl.createShader(type);
  if (!shader) throw new Error('WebGL2 创建着色器失败');
  gl.shaderSource(shader, source);
  gl.compileShader(shader);
  if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
    const log = gl.getShaderInfoLog(shader) || '着色器编译失败';
    gl.deleteShader(shader);
    throw new Error(`WebGL2 着色器编译失败：${log}`);
  }
  return shader;
}

function linkProgram(gl, vertexSource, fragmentSource) {
  const vertex = compileShader(gl, gl.VERTEX_SHADER, vertexSource);
  const fragment = compileShader(gl, gl.FRAGMENT_SHADER, fragmentSource);
  const program = gl.createProgram();
  if (!program) {
    gl.deleteShader(vertex);
    gl.deleteShader(fragment);
    throw new Error('WebGL2 创建程序失败');
  }
  gl.attachShader(program, vertex);
  gl.attachShader(program, fragment);
  gl.linkProgram(program);
  gl.deleteShader(vertex);
  gl.deleteShader(fragment);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
    const log = gl.getProgramInfoLog(program) || '程序链接失败';
    gl.deleteProgram(program);
    throw new Error(`WebGL2 程序链接失败：${log}`);
  }
  return program;
}

function createTexture(gl) {
  const texture = gl.createTexture();
  if (!texture) throw new Error('WebGL2 创建纹理失败');
  gl.bindTexture(gl.TEXTURE_2D, texture);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  return texture;
}

class WebGL2Renderer extends QueuedRenderer {
  constructor(gl) {
    super();
    this.label = 'WebGL2';
    this.gl = gl;
    this.lost = false;
    this.lostReason = '';
    this.coordKey = '';
    this.coordWidth = 0;
    this.coordHeight = 0;
    this.paletteKey = '';
    this.framebufferSize = [0, 0];
    this.readBuffer = null;
    this.initResources();
  }

  initResources() {
    const gl = this.gl;
    this.maxTextureSize = gl.getParameter(gl.MAX_TEXTURE_SIZE);
    this.program = linkProgram(gl, WEBGL_VERTEX_SHADER, WEBGL_FRAGMENT_SHADER);
    this.uniforms = {
      rData: gl.getUniformLocation(this.program, 'uRData'),
      iData: gl.getUniformLocation(this.program, 'uIData'),
      colorMap: gl.getUniformLocation(this.program, 'uColorMap'),
      smoothTable: gl.getUniformLocation(this.program, 'uSmoothTable'),
      meta: gl.getUniformLocation(this.program, 'uMeta'),
      tile: gl.getUniformLocation(this.program, 'uTile'),
      smooth: gl.getUniformLocation(this.program, 'uSmooth'),
      opaqueTex: gl.getUniformLocation(this.program, 'uOpaqueTex'),
    };
    this.vertexArray = gl.createVertexArray();
    if (!this.vertexArray) throw new Error('WebGL2 创建顶点数组失败');

    this.rDataTexture = createTexture(gl);
    this.iDataTexture = createTexture(gl);
    this.colorMapTexture = createTexture(gl);
    this.smoothTexture = createTexture(gl);
    this.opaqueZeroTexture = createTexture(gl);

    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
    gl.bindTexture(gl.TEXTURE_2D, this.smoothTexture);
    gl.texImage2D(
      gl.TEXTURE_2D, 0, gl.R32F,
      SMOOTH_TABLE_SEGMENTS + 1, 1, 0, gl.RED, gl.FLOAT, smoothTable(),
    );
    gl.bindTexture(gl.TEXTURE_2D, this.opaqueZeroTexture);
    gl.texImage2D(
      gl.TEXTURE_2D, 0, gl.R32F,
      1, 1, 0, gl.RED, gl.FLOAT, new Float32Array([0]),
    );

    this.framebuffer = gl.createFramebuffer();
    this.renderbuffer = gl.createRenderbuffer();
    if (!this.framebuffer || !this.renderbuffer) {
      throw new Error('WebGL2 创建帧缓冲失败');
    }
    gl.bindFramebuffer(gl.FRAMEBUFFER, this.framebuffer);
    gl.bindRenderbuffer(gl.RENDERBUFFER, this.renderbuffer);
    gl.disable(gl.DEPTH_TEST);
    gl.disable(gl.BLEND);
  }

  uploadCoordinates(width, height, zoom, cx, cy) {
    const key = `${width}|${height}|${zoom}|${cx}|${cy}`;
    if (key === this.coordKey) return;
    const { rData, iData } = buildCoordinateArrays(width, height, zoom, cx, cy);
    if (width > this.maxTextureSize || height > this.maxTextureSize) {
      throw new Error('图像尺寸超过 WebGL2 纹理上限');
    }
    const gl = this.gl;
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
    gl.bindTexture(gl.TEXTURE_2D, this.rDataTexture);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RG32F, width, 1, 0, gl.RG, gl.FLOAT, rData);
    gl.bindTexture(gl.TEXTURE_2D, this.iDataTexture);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RG32F, height, 1, 0, gl.RG, gl.FLOAT, iData);
    this.coordKey = key;
    this.coordWidth = width;
    this.coordHeight = height;
  }

  uploadColorMap(config) {
    const key = paletteKeyOf(config);
    if (key === this.paletteKey) return;
    const colorMap = buildColorMapRgba(config.color, config.maxIterations);
    const entries = config.maxIterations + 1;
    const texWidth = Math.min(COLOR_MAP_TEXTURE_WIDTH, Math.max(1, entries));
    const texHeight = Math.ceil(entries / texWidth);
    if (texWidth > this.maxTextureSize || texHeight > this.maxTextureSize) {
      throw new Error('最大迭代次数超过 WebGL2 调色板纹理上限');
    }
    const padded = new Uint8Array(texWidth * texHeight * 4);
    padded.set(colorMap.subarray(0, entries * 4));
    const gl = this.gl;
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
    gl.bindTexture(gl.TEXTURE_2D, this.colorMapTexture);
    gl.texImage2D(
      gl.TEXTURE_2D, 0, gl.RGBA8,
      texWidth, texHeight, 0, gl.RGBA, gl.UNSIGNED_BYTE, padded,
    );
    this.colorMapWidth = texWidth;
    this.paletteKey = key;
  }

  ensureFramebuffer(width, height) {
    if (this.framebufferSize[0] === width && this.framebufferSize[1] === height) return;
    const gl = this.gl;
    gl.bindFramebuffer(gl.FRAMEBUFFER, this.framebuffer);
    gl.bindRenderbuffer(gl.RENDERBUFFER, this.renderbuffer);
    gl.renderbufferStorage(gl.RENDERBUFFER, gl.RGBA8, width, height);
    gl.framebufferRenderbuffer(
      gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.RENDERBUFFER, this.renderbuffer,
    );
    if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE) {
      throw new Error('WebGL2 帧缓冲不完整');
    }
    this.framebufferSize = [width, height];
  }

  _renderFrame(options) {
    if (this.lost || this.gl.isContextLost()) {
      throw new Error(this.lostReason || 'WebGL2 上下文丢失');
    }
    const gl = this.gl;
    const { width, height, zoom, cx, cy, maxIterations, color } = options;
    const tile = options.tile || { x: 0, y: 0, width, height };
    this.uploadCoordinates(width, height, zoom, cx, cy);
    this.uploadColorMap(options);
    this.ensureFramebuffer(tile.width, tile.height);

    gl.bindFramebuffer(gl.FRAMEBUFFER, this.framebuffer);
    gl.viewport(0, 0, tile.width, tile.height);
    gl.useProgram(this.program);
    gl.bindVertexArray(this.vertexArray);

    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, this.rDataTexture);
    gl.uniform1i(this.uniforms.rData, 0);
    gl.activeTexture(gl.TEXTURE1);
    gl.bindTexture(gl.TEXTURE_2D, this.iDataTexture);
    gl.uniform1i(this.uniforms.iData, 1);
    gl.activeTexture(gl.TEXTURE2);
    gl.bindTexture(gl.TEXTURE_2D, this.colorMapTexture);
    gl.uniform1i(this.uniforms.colorMap, 2);
    gl.activeTexture(gl.TEXTURE3);
    gl.bindTexture(gl.TEXTURE_2D, this.smoothTexture);
    gl.uniform1i(this.uniforms.smoothTable, 3);
    gl.activeTexture(gl.TEXTURE4);
    gl.bindTexture(gl.TEXTURE_2D, this.opaqueZeroTexture);
    gl.uniform1i(this.uniforms.opaqueTex, 4);

    gl.uniform4i(this.uniforms.meta, width, height, maxIterations, this.colorMapWidth);
    gl.uniform4i(this.uniforms.tile, tile.x, tile.y, tile.width, tile.height);
    gl.uniform1i(this.uniforms.smooth, color.smooth ? 1 : 0);
    gl.drawArrays(gl.TRIANGLES, 0, 3);

    const byteLength = tile.width * tile.height * 4;
    if (!this.readBuffer || this.readBuffer.byteLength !== byteLength) {
      this.readBuffer = new Uint8Array(byteLength);
    }
    gl.readPixels(0, 0, tile.width, tile.height, gl.RGBA, gl.UNSIGNED_BYTE, this.readBuffer);
    const error = gl.getError();
    if (error !== gl.NO_ERROR) {
      throw new Error(`WebGL2 渲染错误（0x${error.toString(16)}）`);
    }
    return new Uint8ClampedArray(
      this.readBuffer.buffer, this.readBuffer.byteOffset, byteLength,
    );
  }

  destroy() {
    const gl = this.gl;
    if (!gl || gl.isContextLost()) return;
    try {
      gl.deleteFramebuffer(this.framebuffer);
      gl.deleteRenderbuffer(this.renderbuffer);
      gl.deleteTexture(this.rDataTexture);
      gl.deleteTexture(this.iDataTexture);
      gl.deleteTexture(this.colorMapTexture);
      gl.deleteTexture(this.smoothTexture);
      gl.deleteTexture(this.opaqueZeroTexture);
      gl.deleteVertexArray(this.vertexArray);
      gl.deleteProgram(this.program);
    } catch {
      // Ignore cleanup errors.
    }
  }
}

function createWebGL2Renderer() {
  const canvas = document.createElement('canvas');
  const gl = canvas.getContext('webgl2', {
    alpha: false,
    antialias: false,
    depth: false,
    stencil: false,
    preserveDrawingBuffer: false,
    powerPreference: 'high-performance',
  });
  if (!gl) throw new Error('浏览器不支持 WebGL2');
  const renderer = new WebGL2Renderer(gl);
  canvas.addEventListener('webglcontextlost', (event) => {
    event.preventDefault();
    renderer.lost = true;
    renderer.lostReason = 'WebGL2 上下文丢失';
  });
  return renderer;
}

// ---------------------------------------------------------------------------
// WebGPU compute shader backend

const WEBGPU_SHADER = `
struct Params {
  info: vec4<u32>, // width, height, maxIterations, smoothFlag
  tile: vec4<u32>, // x, y, width, height
  reserved0: vec4<f32>,
  reserved1: vec4<f32>,
};

@group(0) @binding(0) var<uniform> params: Params;
@group(0) @binding(1) var<storage, read> rData: array<vec2<f32>>;
@group(0) @binding(2) var<storage, read> iData: array<vec2<f32>>;
@group(0) @binding(3) var<storage, read> colorMap: array<u32>;
@group(0) @binding(4) var<storage, read> smoothTable: array<f32>;
@group(0) @binding(5) var<storage, read_write> output: array<u32>;

fn ds_add(a: vec2<f32>, b: vec2<f32>) -> vec2<f32> {
  let s = a.x + b.x;
  let v = s - a.x;
  let e = (a.x - (s - v)) + (b.x - v) + a.y + b.y;
  let hi = s + e;
  return vec2<f32>(hi, e - (hi - s));
}

fn ds_sub(a: vec2<f32>, b: vec2<f32>) -> vec2<f32> {
  return ds_add(a, vec2<f32>(-b.x, -b.y));
}

fn ds_mul(a: vec2<f32>, b: vec2<f32>) -> vec2<f32> {
  let p = a.x * b.x;
  let ca = 4097.0 * a.x;
  let a_hi = ca - (ca - a.x);
  let a_lo = a.x - a_hi;
  let cb = 4097.0 * b.x;
  let b_hi = cb - (cb - b.x);
  let b_lo = b.x - b_hi;
  var e = (a_hi * b_hi) - p;
  e = e + ((a_hi * b_lo) + (a_lo * b_hi));
  e = e + (a_lo * b_lo);
  e = e + ((a.x * b.y) + (a.y * b.x));
  let hi = p + e;
  return vec2<f32>(hi, e - (hi - p));
}

fn ds_value(a: vec2<f32>) -> f32 {
  return a.x + a.y;
}

fn color_for_pixel(iter: i32, escape_r2: f32, max_iter: i32, smooth_enabled: bool) -> u32 {
  if (!smooth_enabled || iter >= max_iter) {
    return colorMap[u32(iter)];
  }
  let value = clamp(escape_r2, 4.0, 256.0);
  let scaled = (value - 4.0) * (512.0 / 252.0);
  var table_index = i32(scaled);
  if (table_index >= 512) {
    table_index = 511;
  }
  if (table_index < 0) {
    table_index = 0;
  }
  let fraction = scaled - f32(table_index);
  let a = smoothTable[u32(table_index)];
  let b = smoothTable[u32(table_index + 1)];
  let correction = a + (b - a) * fraction;
  var max_position = 0.0;
  if (max_iter > 1) {
    max_position = f32(max_iter - 1);
  }
  var position = f32(iter) + correction;
  if (!(position >= 0.0)) {
    position = 0.0;
  } else if (position > max_position) {
    position = max_position;
  }
  var index = i32(position);
  if (index >= max_iter) {
    index = max_iter - 1;
  }
  if (index < 0) {
    index = 0;
  }
  var next = index;
  if (index + 1 < max_iter) {
    next = index + 1;
  }
  let t = position - f32(index);
  let ca = colorMap[u32(index)];
  let cb = colorMap[u32(next)];
  let ar = f32(ca & 255u);
  let ag = f32((ca >> 8u) & 255u);
  let ab = f32((ca >> 16u) & 255u);
  let br = f32(cb & 255u);
  let bg = f32((cb >> 8u) & 255u);
  let bb = f32((cb >> 16u) & 255u);
  let r = u32(floor(ar + (br - ar) * t + 0.5));
  let g = u32(floor(ag + (bg - ag) * t + 0.5));
  let bl = u32(floor(ab + (bb - ab) * t + 0.5));
  return r | (g << 8u) | (bl << 16u) | (255u << 24u);
}

@compute @workgroup_size(8, 8)
fn main(@builtin(global_invocation_id) gid: vec3<u32>) {
  let tile_w = params.tile.z;
  let tile_h = params.tile.w;
  if (gid.x >= tile_w || gid.y >= tile_h) {
    return;
  }
  let px = params.tile.x + gid.x;
  let py = params.tile.y + gid.y;
  let cr = rData[px];
  let ci = iData[py];
  let max_iter = i32(params.info.z);

  let y2 = ds_mul(ci, ci);
  let y2_over_4 = ds_mul(y2, vec2<f32>(0.25, 0.0));
  let xq = ds_add(cr, vec2<f32>(-0.25, 0.0));
  let q = ds_add(ds_mul(xq, xq), y2);
  let in_cardioid = ds_value(ds_mul(q, ds_add(q, xq))) <= ds_value(y2_over_4);
  let xp1 = ds_add(cr, vec2<f32>(1.0, 0.0));
  let in_bulb = ds_value(ds_add(ds_mul(xp1, xp1), y2)) <= 0.0625;

  var iter: i32 = 0;
  var escape_r2: f32 = 0.0;
  if (in_cardioid || in_bulb) {
    iter = max_iter;
  } else {
    var r = vec2<f32>(0.0, 0.0);
    var im = vec2<f32>(0.0, 0.0);
    var ri = vec2<f32>(0.0, 0.0);
    var r2 = vec2<f32>(0.0, 0.0);
    var i2 = vec2<f32>(0.0, 0.0);
    loop {
      if (!(ds_value(ds_add(r2, i2)) < 4.0 && iter < max_iter)) {
        break;
      }
      im = ds_add(ds_mul(vec2<f32>(2.0, 0.0), ri), ci);
      r = ds_add(ds_sub(r2, i2), cr);
      i2 = ds_mul(im, im);
      r2 = ds_mul(r, r);
      ri = ds_mul(r, im);
      iter = iter + 1;
    }
    escape_r2 = ds_value(ds_add(r2, i2));
  }
  let smooth_enabled = params.info.w != 0u;
  output[gid.y * tile_w + gid.x] = color_for_pixel(
    iter, escape_r2, max_iter, smooth_enabled);
}
`;

class WebGpuRenderer extends QueuedRenderer {
  constructor(device, pipeline) {
    super();
    this.label = 'WebGPU';
    this.device = device;
    this.pipeline = pipeline;
    this.bindGroupLayout = pipeline.getBindGroupLayout(0);
    this.lost = false;
    this.lostReason = '';
    this.coordKey = '';
    this.coordSize = [0, 0];
    this.paletteKey = '';
    this.outputSize = 0;
    this.buffers = {};
    this.mapModeRead = typeof GPUMapMode !== 'undefined' ? GPUMapMode.READ : 1;
    device.lost.then((info) => {
      this.lost = true;
      this.lostReason = info && info.message ? `WebGPU 设备丢失：${info.message}` : 'WebGPU 设备丢失';
    });
    this.initBuffers();
  }

  initBuffers() {
    const device = this.device;
    const makeBuffer = (size, usage) => {
      const buffer = device.createBuffer({ size: Math.max(4, size), usage });
      if (!buffer) throw new Error('WebGPU 创建缓冲失败');
      return buffer;
    };
    this.buffers.params = makeBuffer(64, GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST);
    this.buffers.smooth = makeBuffer(
      (SMOOTH_TABLE_SEGMENTS + 1) * 4, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST,
    );
    device.queue.writeBuffer(this.buffers.smooth, 0, smoothTable());
  }

  uploadCoordinates(width, height, zoom, cx, cy) {
    const key = `${width}|${height}|${zoom}|${cx}|${cy}`;
    if (key === this.coordKey) return;
    const { rData, iData } = buildCoordinateArrays(width, height, zoom, cx, cy);
    const device = this.device;
    const ensure = (name, byteLength) => {
      if (!this.buffers[name] || this.buffers[name].size < byteLength) {
        if (this.buffers[name]) this.buffers[name].destroy();
        this.buffers[name] = device.createBuffer({
          size: byteLength,
          usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST,
        });
      }
    };
    ensure('rData', rData.byteLength);
    ensure('iData', iData.byteLength);
    device.queue.writeBuffer(this.buffers.rData, 0, rData);
    device.queue.writeBuffer(this.buffers.iData, 0, iData);
    this.coordKey = key;
    this.coordSize = [width, height];
  }

  uploadColorMap(config) {
    const key = paletteKeyOf(config);
    if (key === this.paletteKey) return;
    const rgba = buildColorMapRgba(config.color, config.maxIterations);
    const entries = config.maxIterations + 1;
    const packed = new Uint32Array(entries);
    for (let index = 0; index < entries; index += 1) {
      const offset = index * 4;
      packed[index] = (
        rgba[offset] |
        (rgba[offset + 1] << 8) |
        (rgba[offset + 2] << 16) |
        (255 << 24)
      ) >>> 0;
    }
    const device = this.device;
    const byteLength = packed.byteLength;
    if (!this.buffers.colorMap || this.buffers.colorMap.size < byteLength) {
      if (this.buffers.colorMap) this.buffers.colorMap.destroy();
      this.buffers.colorMap = device.createBuffer({
        size: byteLength,
        usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST,
      });
    }
    device.queue.writeBuffer(this.buffers.colorMap, 0, packed);
    this.paletteKey = key;
  }

  ensureOutput(byteLength) {
    if (this.outputSize === byteLength) return;
    const device = this.device;
    if (this.buffers.output) this.buffers.output.destroy();
    if (this.buffers.readback) this.buffers.readback.destroy();
    this.buffers.output = device.createBuffer({
      size: byteLength,
      usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC,
    });
    this.buffers.readback = device.createBuffer({
      size: byteLength,
      usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST,
    });
    this.outputSize = byteLength;
  }

  async _renderFrame(options) {
    if (this.lost) {
      throw new Error(this.lostReason || 'WebGPU 设备丢失');
    }
    const device = this.device;
    const { width, height, zoom, cx, cy, maxIterations, color } = options;
    const tile = options.tile || { x: 0, y: 0, width, height };
    this.uploadCoordinates(width, height, zoom, cx, cy);
    this.uploadColorMap(options);
    const byteLength = tile.width * tile.height * 4;
    this.ensureOutput(byteLength);

    const params = new ArrayBuffer(64);
    const meta = new Uint32Array(params, 0, 4);
    const tileData = new Uint32Array(params, 16, 4);
    meta[0] = width;
    meta[1] = height;
    meta[2] = maxIterations;
    meta[3] = color.smooth ? 1 : 0;
    tileData[0] = tile.x;
    tileData[1] = tile.y;
    tileData[2] = tile.width;
    tileData[3] = tile.height;
    device.queue.writeBuffer(this.buffers.params, 0, params);

    const bindGroup = device.createBindGroup({
      layout: this.bindGroupLayout,
      entries: [
        { binding: 0, resource: { buffer: this.buffers.params } },
        { binding: 1, resource: { buffer: this.buffers.rData } },
        { binding: 2, resource: { buffer: this.buffers.iData } },
        { binding: 3, resource: { buffer: this.buffers.colorMap } },
        { binding: 4, resource: { buffer: this.buffers.smooth } },
        { binding: 5, resource: { buffer: this.buffers.output } },
      ],
    });

    const encoder = device.createCommandEncoder();
    const pass = encoder.beginComputePass();
    pass.setPipeline(this.pipeline);
    pass.setBindGroup(0, bindGroup);
    pass.dispatchWorkgroups(Math.ceil(tile.width / 8), Math.ceil(tile.height / 8), 1);
    pass.end();
    encoder.copyBufferToBuffer(this.buffers.output, 0, this.buffers.readback, 0, byteLength);
    device.queue.submit([encoder.finish()]);

    await this.buffers.readback.mapAsync(this.mapModeRead);
    const mapped = this.buffers.readback.getMappedRange();
    const pixels = new Uint8ClampedArray(mapped.slice(0));
    this.buffers.readback.unmap();
    return pixels;
  }

  destroy() {
    try {
      for (const buffer of Object.values(this.buffers)) {
        if (buffer) buffer.destroy();
      }
    } catch {
      // Ignore cleanup errors.
    }
    try {
      this.device.destroy();
    } catch {
      // Ignore cleanup errors.
    }
  }
}

async function createWebGpuRenderer() {
  if (typeof navigator === 'undefined' || !navigator.gpu) {
    throw new Error('浏览器不支持 WebGPU');
  }
  let adapter;
  try {
    adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' });
  } catch (error) {
    throw new Error(`WebGPU 请求适配器失败：${error && error.message ? error.message : error}`);
  }
  if (!adapter) throw new Error('未找到可用的 WebGPU 适配器');
  let device;
  try {
    device = await adapter.requestDevice();
  } catch (error) {
    throw new Error(`WebGPU 创建设备失败：${error && error.message ? error.message : error}`);
  }
  if (!device) throw new Error('WebGPU 创建设备失败');
  device.addEventListener?.('uncapturederror', (event) => {
    console.warn('[webgpu]', event.error && event.error.message ? event.error.message : event.error);
  });
  let module;
  let pipeline;
  try {
    module = device.createShaderModule({ code: WEBGPU_SHADER });
    if (module.getCompilationInfo) {
      const info = await module.getCompilationInfo();
      const errors = info.messages.filter((message) => message.type === 'error');
      if (errors.length > 0) {
        throw new Error(errors.map((message) => message.message).join('; '));
      }
    }
    pipeline = await device.createComputePipelineAsync({
      layout: 'auto',
      compute: { module, entryPoint: 'main' },
    });
  } catch (error) {
    try { device.destroy(); } catch { /* ignore */ }
    throw new Error(`WebGPU 着色器初始化失败：${error && error.message ? error.message : error}`);
  }
  return new WebGpuRenderer(device, pipeline);
}

// ---------------------------------------------------------------------------
// Public API

export function gpuBackendLabel(backend) {
  return backend === 'webgpu' ? 'WebGPU' : backend === 'webgl' ? 'WebGL2' : backend;
}

export async function createGpuRenderer(backend) {
  if (backend === 'webgpu') return createWebGpuRenderer();
  if (backend === 'webgl') return createWebGL2Renderer();
  throw new Error(`未知的 GPU 后端：${backend}`);
}

export async function probeGpuSupport() {
  const result = {
    webgpu: false,
    webgl: false,
    webgpuError: null,
    webglError: null,
  };
  if (typeof navigator !== 'undefined' && navigator.gpu) {
    try {
      const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' });
      if (adapter) {
        result.webgpu = true;
      } else {
        result.webgpuError = '未找到可用的 WebGPU 适配器';
      }
    } catch (error) {
      result.webgpuError = error && error.message ? error.message : String(error);
    }
  } else {
    result.webgpuError = '浏览器不支持 WebGPU';
  }
  try {
    const canvas = document.createElement('canvas');
    const gl = canvas.getContext('webgl2');
    if (gl) {
      result.webgl = true;
      const lose = gl.getExtension('WEBGL_lose_context');
      if (lose) lose.loseContext();
    } else {
      result.webglError = '浏览器不支持 WebGL2';
    }
  } catch (error) {
    result.webglError = error && error.message ? error.message : String(error);
  }
  return result;
}
