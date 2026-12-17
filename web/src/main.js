import { RenderPool, defaultWorkerCount } from './pool.js';
import { createVideoWriter, describeVideoSupport } from './video.js';
import {
  createGpuRenderer,
  gpuBackendLabel,
  GPU_EXPORT_TILE_SIZE,
  probeGpuSupport,
} from './gpu.js';

const $ = (id) => document.getElementById(id);

const DEFAULT_CENTER = {
  x: -0.7436438870371587,
  y: 0.13182590420531197,
};
const DEFAULT_VIEW = { zoom: 0.8, cx: DEFAULT_CENTER.x, cy: DEFAULT_CENTER.y };
const DEFAULT_STOPS = [
  { color: '#000000', position: 0.0 },
  { color: '#ffffff', position: 1.0 },
];
const TILE_SIZE = 256;
const MAX_EXPORT_DIMENSION = 4096;
const MAX_EXPORT_PIXELS = 16 * 1024 * 1024;
const MAX_VIDEO_FRAMES = 1800;

const PRESETS = {
  default: { zoom: 0.8, cx: DEFAULT_CENTER.x, cy: DEFAULT_CENTER.y },
  deep: { zoom: 1e6, cx: DEFAULT_CENTER.x, cy: DEFAULT_CENTER.y },
  misiurewicz: { zoom: 1e9, cx: -0.10109636384562, cy: 0.95628651080914 },
  elephant: { zoom: 200, cx: 0.281717, cy: 0.577135 },
};

const state = {
  view: { ...DEFAULT_VIEW },
  render: {
    maxIterations: 2000,
    precision: 'float64',
    backend: 'auto',
    palette: 'blackbody',
    smooth: false,
    interiorColor: '#000000',
    cycle: 0,
    stops: DEFAULT_STOPS.map((stop) => ({ ...stop })),
  },
  animation: {
    easing: 'smoothstep',
    startZoom: 0.8,
    endZoom: 100000,
    duration: 4,
    fps: 24,
  },
  export: {
    width: 1920,
    height: 1080,
    format: 'png',
    quality: 0.92,
    videoBitrate: 8_000_000,
  },
};

const canvas = $('canvas');
const viewport = $('viewport');
const ctx2d = canvas.getContext('2d', { alpha: false });
let pool = null;
let poolPromise = null;
let renderGeneration = 0;
let fullRenderTimer = null;
let pointerRenderScheduled = false;
let exporting = false;
let exportAbort = null;
let playing = false;
let playTimer = null;
let playbackFrame = 0;
const gpuRenderers = new Map();
const failedGpuBackends = new Map();
let gpuSupport = null;

function hexToRgb(hex) {
  const match = /^#?([0-9a-f]{6})$/i.exec(String(hex).trim());
  if (!match) return [0, 0, 0];
  const value = parseInt(match[1], 16);
  return [(value >> 16) & 0xff, (value >> 8) & 0xff, value & 0xff];
}

function rgbToHex(rgb) {
  return '#' + rgb.map((value) => Math.max(0, Math.min(255, value)).toString(16).padStart(2, '0')).join('');
}

function formatNumber(value) {
  if (!Number.isFinite(value)) return '0';
  return Number(value.toPrecision(12)).toString();
}

function setStatus(message, kind = '') {
  const element = $('status');
  element.textContent = message;
  element.className = 'status' + (kind ? ` ${kind}` : '');
}

function setProgress(fraction) {
  const clamped = Math.max(0, Math.min(1, Number.isFinite(fraction) ? fraction : 0));
  $('progress-bar').style.width = `${(clamped * 100).toFixed(1)}%`;
}

function setLoading(visible) {
  $('loading').hidden = !visible;
}

function formatBytes(bytes) {
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
}

function animationZoom(frame, frameCount, animation) {
  const startZoom = animation.startZoom;
  if (frame <= 0 || frameCount <= 1) return startZoom;
  const endZoom = animation.endZoom > 0
    ? animation.endZoom
    : startZoom * Math.pow(1.05, 280);
  const progress = Math.min(frame / (frameCount - 1), 1);
  const x = progress;
  const eased = animation.easing === 'linear'
    ? progress
    : x * x * (3 - 2 * x);
  const ratio = endZoom / startZoom;
  if (Number.isFinite(ratio) && ratio > 0) {
    const result = startZoom * Math.pow(ratio, eased);
    if (Number.isFinite(result) && result > 0) return result;
  }
  return Math.exp(Math.log(startZoom) + (Math.log(endZoom) - Math.log(startZoom)) * eased);
}

function ulpAt(value, isFloat32 = false) {
  const magnitude = Math.abs(value);
  if (magnitude === 0) return isFloat32 ? Number.MIN_VALUE : Number.MIN_VALUE;
  const buffer = new ArrayBuffer(8);
  const view = new DataView(buffer);
  if (isFloat32) {
    const rounded = Math.fround(magnitude);
    view.setFloat32(0, rounded, false);
    const bits = view.getUint32(0, false);
    view.setUint32(0, bits + 1, false);
    return view.getFloat32(0, false) - rounded;
  }
  view.setFloat64(0, magnitude, false);
  const bits = view.getBigUint64(0, false);
  view.setBigUint64(0, bits + 1n, false);
  return view.getFloat64(0, false) - magnitude;
}

function estimateMinStepUlps(width, height, zoom, cx, cy, precision) {
  if (!(zoom > 0) || !Number.isFinite(zoom)) return 0;
  const delta = 4 / Math.max(width, height) / zoom;
  const magnitude = Math.max(
    Math.abs(cx) + 2 / zoom,
    Math.abs(cy) + (2 * height) / (width * zoom),
  );
  // Double-single carries roughly 48 significant bits (24 + 24), i.e. about
  // 32 double ULPs at the coordinate magnitude.
  const ulp = precision === 'float32'
    ? ulpAt(magnitude, true)
    : precision === 'double-single'
      ? ulpAt(magnitude, false) * 32
      : ulpAt(magnitude, false);
  return ulp > 0 ? delta / ulp : 0;
}

function updatePrecisionWarning() {
  const warning = $('precision-warning');
  const precision = state.render.precision;
  const ulps = estimateMinStepUlps(
    canvas.width, canvas.height, state.view.zoom, state.view.cx, state.view.cy, precision);
  const threshold = precision === 'float32' ? 2 : 4;
  if (ulps > 0 && ulps < threshold) {
    warning.hidden = false;
    const ulpText = ulps < 0.01 ? ulps.toExponential(1) : ulps.toFixed(2);
    warning.textContent = precision === 'float32'
      ? `当前 float32 坐标间距仅约 ${ulpText} ULP，可能出现块状/量化；请切换到 float64。`
      : precision === 'double-single'
        ? `当前 double-single（约 48 位）坐标间距仅约 ${ulpText} ULP，深层结果可能失真；可切换到 float64 (WASM CPU) 或使用桌面 HP 构建。`
        : `当前 double 坐标间距仅约 ${ulpText} ULP，深层结果可能失真；浏览器 WASM 不含 MPFR 高精度路径。`;
  } else {
    warning.hidden = true;
  }
}

function buildColorConfig() {
  const palette = state.render.palette;
  const stops = palette === 'custom'
    ? state.render.stops.map((stop) => ({
      rgb: hexToRgb(stop.color),
      position: Number(stop.position),
    }))
    : [];
  const color = {
    palette,
    smooth: state.render.smooth,
    interior: hexToRgb(state.render.interiorColor),
    cycle: Number.isFinite(Number(state.render.cycle)) ? Math.trunc(Number(state.render.cycle)) : 0,
    stops,
  };
  return { color, colorKey: JSON.stringify(color) };
}

function makeRenderConfig(width, height, viewOverride = null) {
  const { color, colorKey } = buildColorConfig();
  const view = viewOverride || state.view;
  return {
    width,
    height,
    maxIterations: state.render.maxIterations,
    precision: state.render.precision,
    zoom: view.zoom,
    cx: view.cx,
    cy: view.cy,
    color,
    colorKey,
  };
}

async function getPool() {
  if (!pool) {
    const instance = new RenderPool(defaultWorkerCount());
    pool = instance;
    poolPromise = instance.init().catch((error) => {
      if (pool === instance) {
        pool = null;
        poolPromise = null;
      }
      throw error;
    });
  }
  await poolPromise;
  return pool;
}

function buildTiles(width, height, tileSize = TILE_SIZE) {
  const tiles = [];
  const columns = Math.ceil(width / tileSize);
  const rows = Math.ceil(height / tileSize);
  for (let ty = 0; ty < rows; ty += 1) {
    for (let tx = 0; tx < columns; tx += 1) {
      const x = tx * tileSize;
      const y = ty * tileSize;
      tiles.push({
        x,
        y,
        width: Math.min(tileSize, width - x),
        height: Math.min(tileSize, height - y),
        tx,
        ty,
      });
    }
  }
  return tiles;
}

function orderedTiles(width, height, coarseOnly) {
  const all = buildTiles(width, height);
  const coarse = all.filter((tile) => tile.tx % 2 === 0 && tile.ty % 2 === 0);
  if (coarseOnly) return coarse;
  const rest = all.filter((tile) => !(tile.tx % 2 === 0 && tile.ty % 2 === 0));
  return [...coarse, ...rest];
}

function markGpuFailed(backend, error) {
  const message = error && error.message ? error.message : String(error);
  failedGpuBackends.set(backend, message);
  const rendererPromise = gpuRenderers.get(backend);
  gpuRenderers.delete(backend);
  if (rendererPromise) {
    rendererPromise.then((renderer) => {
      try { renderer.destroy(); } catch { /* ignore */ }
    }).catch(() => {});
  }
  updateGpuSupportHint();
}

async function getGpuRenderer(backend) {
  if (failedGpuBackends.has(backend)) {
    throw new Error(failedGpuBackends.get(backend));
  }
  if (!gpuRenderers.has(backend)) {
    const promise = createGpuRenderer(backend);
    gpuRenderers.set(backend, promise);
    promise.catch(() => {
      if (gpuRenderers.get(backend) === promise) gpuRenderers.delete(backend);
    });
  }
  return gpuRenderers.get(backend);
}

function chooseRenderPath() {
  const precision = state.render.precision;
  if (precision !== 'double-single') {
    return { kind: 'cpu', precision, label: `${precision} (WASM CPU)` };
  }
  const backend = state.render.backend || 'auto';
  if (backend === 'cpu') {
    return {
      kind: 'cpu',
      precision: 'float64',
      label: 'float64 (WASM CPU 回退)',
      fallbackReason: '已选择 WASM CPU',
    };
  }
  const candidates = backend === 'auto' ? ['webgpu', 'webgl'] : [backend];
  for (const candidate of candidates) {
    if (failedGpuBackends.has(candidate)) continue;
    if (gpuSupport && !gpuSupport[candidate]) continue;
    return {
      kind: 'gpu',
      gpuBackend: candidate,
      precision: 'double-single',
      label: `double-single (${gpuBackendLabel(candidate)})`,
    };
  }
  const reasons = [];
  for (const candidate of candidates) {
    const label = gpuBackendLabel(candidate);
    if (failedGpuBackends.has(candidate)) {
      reasons.push(`${label}: ${failedGpuBackends.get(candidate)}`);
    } else if (gpuSupport && !gpuSupport[candidate]) {
      const errorKey = candidate === 'webgpu' ? 'webgpuError' : 'webglError';
      reasons.push(`${label}: ${gpuSupport[errorKey] || '不可用'}`);
    }
  }
  return {
    kind: 'cpu',
    precision: 'float64',
    label: 'float64 (WASM CPU 回退)',
    fallbackReason: reasons.join('；') || '没有可用的 GPU 后端',
  };
}

function updateGpuSupportHint() {
  const element = $('gpu-support');
  if (!element) return;
  if (state.render.precision !== 'double-single') {
    element.textContent = gpuSupport
      ? `GPU double-single：WebGPU ${gpuSupport.webgpu ? '可用' : '不可用'} · WebGL2 ${gpuSupport.webgl ? '可用' : '不可用'}；当前精度使用 WASM CPU。`
      : '正在检测 WebGPU / WebGL2 支持…';
    return;
  }
  const path = chooseRenderPath();
  if (path.kind === 'gpu') {
    element.textContent = `double-single 将使用 ${gpuBackendLabel(path.gpuBackend)}（约 48 位坐标精度，失败时回退 WASM CPU）。`;
  } else {
    element.textContent = `double-single 不可用，回退 WASM CPU float64${path.fallbackReason ? `：${path.fallbackReason}` : ''}`;
  }
}

function syncBackendControls() {
  const select = $('backend');
  const gpuPrecision = state.render.precision === 'double-single';
  select.disabled = !gpuPrecision;
  select.value = state.render.backend;
  updateGpuSupportHint();
}

async function renderInteractiveGpu(generation, width, height, config, path) {
  const renderer = await getGpuRenderer(path.gpuBackend);
  if (generation !== renderGeneration || exporting) return;
  setStatus(`正在使用 ${path.label} 渲染…`);
  const pixels = await renderer.renderFrame({
    width,
    height,
    zoom: config.zoom,
    cx: config.cx,
    cy: config.cy,
    maxIterations: config.maxIterations,
    color: config.color,
    colorKey: config.colorKey,
    tile: { x: 0, y: 0, width, height },
    shouldSkip: () => generation !== renderGeneration || exporting,
  });
  if (!pixels || generation !== renderGeneration || exporting) return;
  ctx2d.putImageData(new ImageData(new Uint8ClampedArray(pixels), width, height), 0, 0);
  setLoading(false);
  setProgress(1);
  setStatus(`渲染完成 · ${width}×${height} · ${path.label}`);
}

async function renderInteractiveCpu(generation, width, height, tiles, config, path) {
  setStatus(`正在渲染 ${tiles.length} 个瓦片…`);
  let completed = 0;
  const activePool = await getPool();
  if (generation !== renderGeneration || exporting) return;
  await Promise.all(tiles.map(async (tile) => {
    if (generation !== renderGeneration || exporting) return;
    let result = null;
    try {
      result = await activePool.renderTile(tile, config, undefined, generation);
    } catch (error) {
      if (generation !== renderGeneration || exporting) return;
      throw error;
    }
    if (!result || generation !== renderGeneration || exporting) return;
    const image = new ImageData(new Uint8ClampedArray(result.pixels), result.width, result.height);
    ctx2d.putImageData(image, tile.x, tile.y);
    completed += 1;
    if (generation === renderGeneration && !exporting) {
      setProgress(completed / tiles.length);
      setStatus(`正在渲染 ${completed}/${tiles.length} 个瓦片…`);
    }
  }));
  if (generation === renderGeneration && !exporting) {
    setLoading(false);
    setProgress(1);
    setStatus(`渲染完成 · ${width}×${height} · ${path.label}`);
  }
}

async function scheduleRender({ coarseOnly = false } = {}) {
  if (exporting) return;
  const generation = ++renderGeneration;
  if (pool) pool.dropStale(generation);
  const width = canvas.width;
  const height = canvas.height;
  if (width <= 0 || height <= 0) return;
  const tiles = orderedTiles(width, height, coarseOnly);
  const baseConfig = makeRenderConfig(width, height);
  setLoading(true);
  try {
    for (;;) {
      if (generation !== renderGeneration || exporting) return;
      const path = chooseRenderPath();
      if (path.kind === 'gpu') {
        try {
          await renderInteractiveGpu(generation, width, height, baseConfig, path);
          return;
        } catch (error) {
          if (generation !== renderGeneration || exporting) return;
          markGpuFailed(path.gpuBackend, error);
          continue;
        }
      }
      const config = { ...baseConfig, precision: path.precision };
      await renderInteractiveCpu(generation, width, height, tiles, config, path);
      return;
    }
  } catch (error) {
    if (generation === renderGeneration && !exporting) {
      setLoading(false);
      setStatus(`渲染失败：${error.message || error}`, 'error');
    }
  }
}

function scheduleCoarseRender() {
  if (exporting) return;
  if (pointerRenderScheduled) return;
  pointerRenderScheduled = true;
  requestAnimationFrame(() => {
    pointerRenderScheduled = false;
    scheduleRender({ coarseOnly: true });
  });
}

function requestFullRender(delay = 0) {
  clearTimeout(fullRenderTimer);
  fullRenderTimer = setTimeout(() => {
    if (!exporting) scheduleRender({ coarseOnly: false });
  }, delay);
}

function syncViewInputs() {
  $('zoom').value = formatNumber(state.view.zoom);
  $('center-x').value = formatNumber(state.view.cx);
  $('center-y').value = formatNumber(state.view.cy);
  updatePrecisionWarning();
}

function animationFrameCount() {
  return Math.max(1e-9, state.animation.duration * state.animation.fps);
}

function totalAnimationFrames() {
  return Math.max(1, Math.ceil(animationFrameCount() - 1e-9));
}

function updateTimeline() {
  const total = totalAnimationFrames();
  const slider = $('timeline');
  slider.max = String(Math.max(0, total - 1));
  slider.value = String(Math.max(0, Math.min(total - 1, playbackFrame)));
}

function renderStops() {
  const list = $('stops-list');
  list.innerHTML = '';
  state.render.stops.forEach((stop, index) => {
    const row = document.createElement('div');
    row.className = 'stop-row';
    const color = document.createElement('input');
    color.type = 'color';
    color.value = stop.color;
    color.addEventListener('change', () => {
      stop.color = color.value;
      scheduleRender({ coarseOnly: false });
    });
    const position = document.createElement('input');
    position.type = 'number';
    position.min = '0';
    position.max = '1';
    position.step = '0.01';
    position.value = String(stop.position);
    position.addEventListener('change', () => {
      stop.position = Number(position.value);
      scheduleRender({ coarseOnly: false });
    });
    const remove = document.createElement('button');
    remove.type = 'button';
    remove.textContent = '删除';
    remove.disabled = state.render.stops.length <= 2;
    remove.addEventListener('click', () => {
      if (state.render.stops.length <= 2) return;
      state.render.stops.splice(index, 1);
      renderStops();
      scheduleRender({ coarseOnly: false });
    });
    row.append(color, position, remove);
    list.appendChild(row);
  });
}

function syncPaletteVisibility() {
  $('custom-stops').hidden = state.render.palette !== 'custom';
}

function applyView(view, schedule = true) {
  state.view.zoom = view.zoom;
  state.view.cx = view.cx;
  state.view.cy = view.cy;
  syncViewInputs();
  if (schedule) requestFullRender(0);
}

function resetView() {
  stopPlayback();
  applyView({ ...DEFAULT_VIEW });
}

function stopPlayback() {
  playing = false;
  if (playTimer) {
    clearTimeout(playTimer);
    playTimer = null;
  }
  $('play-button').textContent = '▶ 播放';
}

function startPlayback() {
  if (playing) {
    stopPlayback();
    requestFullRender(0);
    return;
  }
  playing = true;
  $('play-button').textContent = '⏸ 暂停';
  const total = totalAnimationFrames();
  const frameCount = animationFrameCount();
  const fps = Math.max(1, state.animation.fps);
  if (playbackFrame >= total - 1) playbackFrame = 0;
  const startTime = performance.now() - (playbackFrame / fps) * 1000;
  const tick = () => {
    if (!playing) return;
    const elapsed = (performance.now() - startTime) / 1000;
    playbackFrame = Math.floor(elapsed * fps) % total;
    const zoom = animationZoom(playbackFrame, frameCount, state.animation);
    state.view.zoom = zoom;
    syncViewInputs();
    updateTimeline();
    scheduleCoarseRender();
    playTimer = setTimeout(tick, Math.max(16, 1000 / fps));
  };
  tick();
}

function setExporting(active) {
  exporting = active;
  $('export-image').disabled = active;
  $('export-video').disabled = active;
  $('cancel-export').hidden = !active;
  if (active) {
    stopPlayback();
    clearTimeout(fullRenderTimer);
    renderGeneration += 1;
    setLoading(false);
    if (pool) {
      try { pool.terminate(); } catch { /* ignore */ }
      pool = null;
      poolPromise = null;
    }
  }
}

function cancelExport() {
  if (!exportAbort) return;
  exportAbort.cancelled = true;
  if (exportAbort.writer) {
    try { exportAbort.writer.abort(); } catch { /* ignore */ }
  }
  if (exportAbort.pool) {
    try { exportAbort.pool.terminate(); } catch { /* ignore */ }
  }
  setStatus('正在取消导出…');
}

function downloadBlob(blob, filename) {
  const url = URL.createObjectURL(blob);
  const anchor = document.createElement('a');
  anchor.href = url;
  anchor.download = filename;
  anchor.rel = 'noopener';
  document.body.appendChild(anchor);
  anchor.click();
  anchor.remove();
  setTimeout(() => URL.revokeObjectURL(url), 30_000);
}

function copyTileRgba(pixels, frameWidth, tile, source, sourceWidth, sourceHeight) {
  const rowBytes = sourceWidth * 4;
  for (let row = 0; row < sourceHeight; row += 1) {
    const destination = ((tile.y + row) * frameWidth + tile.x) * 4;
    pixels.set(source.subarray(row * rowBytes, (row + 1) * rowBytes), destination);
  }
}

async function renderCpuFullFrame(activePool, width, height, view, config, onProgress, abort) {
  const tiles = buildTiles(width, height);
  const pixels = new Uint8ClampedArray(width * height * 4);
  let completed = 0;
  const jobConfig = {
    ...config,
    width,
    height,
    zoom: view.zoom,
    cx: view.cx,
    cy: view.cy,
  };
  try {
    await Promise.all(tiles.map(async (tile) => {
      if (abort.cancelled) return;
      const result = await activePool.renderTile(tile, jobConfig, undefined, 0);
      if (abort.cancelled) return;
      if (!result) throw new Error('cancelled');
      const source = new Uint8ClampedArray(result.pixels);
      copyTileRgba(pixels, width, tile, source, tile.width, tile.height);
      completed += 1;
      if (onProgress) onProgress(completed / tiles.length);
    }));
    if (abort.cancelled) throw new Error('cancelled');
    return pixels;
  } catch (error) {
    if (abort.cancelled) throw new Error('cancelled');
    throw error;
  }
}

async function renderGpuFullFrame(renderer, width, height, view, config, onProgress, abort) {
  const tiles = buildTiles(width, height, GPU_EXPORT_TILE_SIZE);
  const pixels = new Uint8ClampedArray(width * height * 4);
  let completed = 0;
  for (const tile of tiles) {
    if (abort.cancelled) throw new Error('cancelled');
    const result = await renderer.renderFrame({
      width,
      height,
      zoom: view.zoom,
      cx: view.cx,
      cy: view.cy,
      maxIterations: config.maxIterations,
      color: config.color,
      colorKey: config.colorKey,
      tile: { x: tile.x, y: tile.y, width: tile.width, height: tile.height },
      shouldSkip: () => abort.cancelled,
    });
    if (abort.cancelled) throw new Error('cancelled');
    if (!result) throw new Error('cancelled');
    copyTileRgba(pixels, width, tile, result, tile.width, tile.height);
    completed += 1;
    if (onProgress) onProgress(completed / tiles.length);
  }
  return pixels;
}

function createExportSession(width, height, renderConfig, abort) {
  let path = chooseRenderPath();
  let gpuRenderer = null;
  let cpuPool = null;

  const ensureCpuPool = async () => {
    if (!cpuPool) {
      const instance = new RenderPool(defaultWorkerCount());
      abort.pool = instance;
      try {
        await instance.init();
      } catch (error) {
        try { instance.terminate(); } catch { /* ignore */ }
        abort.pool = null;
        throw error;
      }
      cpuPool = instance;
    }
    return cpuPool;
  };

  const renderFrame = async (view, onProgress) => {
    for (;;) {
      if (abort.cancelled) throw new Error('cancelled');
      if (path.kind === 'gpu') {
        try {
          if (!gpuRenderer) {
            gpuRenderer = await getGpuRenderer(path.gpuBackend);
            if (abort.cancelled) throw new Error('cancelled');
          }
          return await renderGpuFullFrame(
            gpuRenderer, width, height, view, renderConfig, onProgress, abort);
        } catch (error) {
          if (abort.cancelled) throw new Error('cancelled');
          markGpuFailed(path.gpuBackend, error);
          path = chooseRenderPath();
          gpuRenderer = null;
          continue;
        }
      }
      const activePool = await ensureCpuPool();
      if (abort.cancelled) throw new Error('cancelled');
      const config = { ...renderConfig, precision: path.precision };
      return await renderCpuFullFrame(
        activePool, width, height, view, config, onProgress, abort);
    }
  };

  return {
    activePath: () => path,
    renderFrame,
    terminate() {
      if (cpuPool) {
        try { cpuPool.terminate(); } catch { /* ignore */ }
        cpuPool = null;
      }
    },
  };
}

function readExportDimensions() {
  const width = Math.trunc(Number($('export-width').value));
  const height = Math.trunc(Number($('export-height').value));
  if (!Number.isFinite(width) || !Number.isFinite(height) ||
      width < 16 || height < 16 || width > MAX_EXPORT_DIMENSION || height > MAX_EXPORT_DIMENSION) {
    throw new Error(`导出分辨率必须在 16–${MAX_EXPORT_DIMENSION} 之间`);
  }
  if (width * height > MAX_EXPORT_PIXELS) {
    throw new Error('导出分辨率过大，请降低尺寸');
  }
  return { width, height };
}

async function exportImage() {
  if (exporting) return;
  let dimensions;
  try {
    dimensions = readExportDimensions();
  } catch (error) {
    setStatus(error.message, 'error');
    return;
  }
  const { width, height } = dimensions;
  const format = $('image-format').value;
  const quality = Number($('image-quality').value);
  const viewSnapshot = { ...state.view };
  const renderConfig = makeRenderConfig(width, height, viewSnapshot);
  const abort = { cancelled: false, pool: null, writer: null };
  exportAbort = abort;
  setExporting(true);
  setProgress(0);
  setStatus('正在渲染图片…');
  const session = createExportSession(width, height, renderConfig, abort);
  try {
    const pixels = await session.renderFrame(
      viewSnapshot, (fraction) => setProgress(fraction));
    if (abort.cancelled) throw new Error('cancelled');
    const outputCanvas = document.createElement('canvas');
    outputCanvas.width = width;
    outputCanvas.height = height;
    const outputCtx = outputCanvas.getContext('2d', { alpha: false });
    outputCtx.putImageData(new ImageData(pixels, width, height), 0, 0);
    const mime = format === 'jpeg' ? 'image/jpeg' : format === 'webp' ? 'image/webp' : 'image/png';
    const blob = await new Promise((resolve, reject) => {
      outputCanvas.toBlob(
        (result) => result ? resolve(result) : reject(new Error('图片编码失败')),
        mime,
        format === 'png' ? undefined : quality,
      );
    });
    if (abort.cancelled) throw new Error('cancelled');
    const extension = format === 'jpeg' ? 'jpg' : format;
    const filename = `mandelbrot-${width}x${height}.${extension}`;
    downloadBlob(blob, filename);
    setProgress(1);
    setStatus(`已保存 ${filename}（${formatBytes(blob.size)}，${session.activePath().label}）`, 'success');
  } catch (error) {
    if (abort.cancelled) {
      setStatus('图片导出已取消');
    } else {
      setStatus(`图片导出失败：${error.message || error}`, 'error');
    }
  } finally {
    session.terminate();
    exportAbort = null;
    setExporting(false);
  }
}

async function exportVideo() {
  if (exporting) return;
  let dimensions;
  try {
    dimensions = readExportDimensions();
  } catch (error) {
    setStatus(error.message, 'error');
    return;
  }
  const width = Math.floor(dimensions.width / 2) * 2;
  const height = Math.floor(dimensions.height / 2) * 2;
  const fps = Math.max(1, Number(state.animation.fps) || 24);
  const duration = Math.max(0.1, Number(state.animation.duration) || 4);
  const frameCount = duration * fps;
  const totalFrames = Math.max(1, Math.ceil(frameCount - 1e-9));
  if (totalFrames > MAX_VIDEO_FRAMES) {
    setStatus(`视频帧数 ${totalFrames} 超过上限 ${MAX_VIDEO_FRAMES}，请降低时长或 FPS`, 'error');
    return;
  }
  const bitrate = Math.max(500_000, Math.min(50_000_000, Number($('video-bitrate').value) || 8_000_000));
  const viewSnapshot = { ...state.view };
  const animationSnapshot = { ...state.animation };
  const renderConfig = makeRenderConfig(width, height, viewSnapshot);
  const abort = { cancelled: false, pool: null, writer: null };
  exportAbort = abort;
  setExporting(true);
  setProgress(0);
  setStatus('正在准备视频编码器…');
  const session = createExportSession(width, height, renderConfig, abort);
  const outputCanvas = document.createElement('canvas');
  outputCanvas.width = width;
  outputCanvas.height = height;
  const outputCtx = outputCanvas.getContext('2d', { alpha: false });
  try {
    let modeText = '';
    const writer = await createVideoWriter({
      canvas: outputCanvas,
      width,
      height,
      fps,
      bitrate,
      onMode: (mode) => { modeText = mode; },
    });
    if (!writer) {
      throw new Error('当前浏览器不支持本地视频编码（需要 WebCodecs 或 MediaRecorder）');
    }
    abort.writer = writer;
    for (let frame = 0; frame < totalFrames; frame += 1) {
      if (abort.cancelled) throw new Error('cancelled');
      const zoom = animationZoom(frame, frameCount, animationSnapshot);
      const view = { zoom, cx: viewSnapshot.cx, cy: viewSnapshot.cy };
      setStatus(`正在渲染视频 ${frame + 1}/${totalFrames} 帧…`);
      const pixels = await session.renderFrame(
        view,
        (tileFraction) => setProgress((frame + tileFraction) / totalFrames),
      );
      if (abort.cancelled) throw new Error('cancelled');
      outputCtx.putImageData(new ImageData(pixels, width, height), 0, 0);
      await writer.addFrame(frame);
      setProgress((frame + 1) / totalFrames);
    }
    if (abort.cancelled) throw new Error('cancelled');
    setStatus(`正在完成视频编码（${modeText}）…`);
    const blob = await writer.finish();
    if (abort.cancelled) throw new Error('cancelled');
    const filename = `mandelbrot-${width}x${height}-${totalFrames}f.webm`;
    downloadBlob(blob, filename);
    setProgress(1);
    setStatus(
      `已保存 ${filename}（${formatBytes(blob.size)}，${session.activePath().label}，${modeText}）`,
      'success',
    );
  } catch (error) {
    if (abort.cancelled) {
      setStatus('视频导出已取消');
    } else {
      setStatus(`视频导出失败：${error.message || error}`, 'error');
    }
  } finally {
    if (abort.writer) {
      try { abort.writer.abort(); } catch { /* ignore */ }
    }
    session.terminate();
    exportAbort = null;
    setExporting(false);
  }
}

function bindEvents() {
  $('precision').addEventListener('change', (event) => {
    state.render.precision = event.target.value;
    syncBackendControls();
    updatePrecisionWarning();
    requestFullRender(0);
  });
  $('backend').addEventListener('change', (event) => {
    state.render.backend = event.target.value;
    updateGpuSupportHint();
    requestFullRender(0);
  });
  $('maxiter').addEventListener('change', (event) => {
    const value = Math.max(1, Math.min(100000, Math.trunc(Number(event.target.value) || 2000)));
    state.render.maxIterations = value;
    event.target.value = String(value);
    requestFullRender(0);
  });
  $('palette').addEventListener('change', (event) => {
    state.render.palette = event.target.value;
    if (state.render.palette === 'custom' && state.render.stops.length < 2) {
      state.render.stops = DEFAULT_STOPS.map((stop) => ({ ...stop }));
      renderStops();
    }
    syncPaletteVisibility();
    requestFullRender(0);
  });
  $('smooth').addEventListener('change', (event) => {
    state.render.smooth = event.target.checked;
    requestFullRender(0);
  });
  $('interior-color').addEventListener('change', (event) => {
    state.render.interiorColor = event.target.value;
    requestFullRender(0);
  });
  $('cycle').addEventListener('change', (event) => {
    const value = Math.max(0, Math.min(1_000_000, Math.trunc(Number(event.target.value) || 0)));
    state.render.cycle = value;
    event.target.value = String(value);
    requestFullRender(0);
  });
  $('add-stop').addEventListener('click', () => {
    const stops = state.render.stops;
    if (stops.length >= 16) {
      setStatus('自定义调色板最多 16 个色标', 'error');
      return;
    }
    let position = 0.5;
    let insertAt = stops.length;
    if (stops.length >= 2) {
      const last = stops[stops.length - 1];
      const previous = stops[stops.length - 2];
      position = (previous.position + last.position) / 2;
      insertAt = stops.length - 1;
    } else if (stops.length === 1) {
      position = Math.min(1, stops[0].position + 0.1);
    }
    stops.splice(insertAt, 0, { color: '#808080', position });
    renderStops();
    requestFullRender(0);
  });
  $('zoom').addEventListener('change', (event) => {
    const value = Number(event.target.value);
    if (Number.isFinite(value) && value > 0) {
      state.view.zoom = value;
      syncViewInputs();
      requestFullRender(0);
    } else {
      syncViewInputs();
    }
  });
  $('center-x').addEventListener('change', (event) => {
    const value = Number(event.target.value);
    if (Number.isFinite(value)) {
      state.view.cx = value;
      syncViewInputs();
      requestFullRender(0);
    } else {
      syncViewInputs();
    }
  });
  $('center-y').addEventListener('change', (event) => {
    const value = Number(event.target.value);
    if (Number.isFinite(value)) {
      state.view.cy = value;
      syncViewInputs();
      requestFullRender(0);
    } else {
      syncViewInputs();
    }
  });
  $('reset-view').addEventListener('click', resetView);
  $('fit-view').addEventListener('click', () => {
    state.view.cx = DEFAULT_CENTER.x;
    state.view.cy = DEFAULT_CENTER.y;
    syncViewInputs();
    requestFullRender(0);
  });
  $('apply-preset').addEventListener('click', () => {
    const preset = PRESETS[$('preset').value];
    if (!preset) return;
    stopPlayback();
    applyView(preset);
  });
  $('easing').addEventListener('change', (event) => {
    state.animation.easing = event.target.value;
    updateTimeline();
  });
  $('start-zoom').addEventListener('change', (event) => {
    const value = Number(event.target.value);
    if (Number.isFinite(value) && value > 0) {
      state.animation.startZoom = value;
      updateTimeline();
    } else {
      event.target.value = formatNumber(state.animation.startZoom);
    }
  });
  $('end-zoom').addEventListener('change', (event) => {
    const value = Number(event.target.value);
    if (Number.isFinite(value) && value > 0) {
      state.animation.endZoom = value;
      updateTimeline();
    } else {
      event.target.value = formatNumber(state.animation.endZoom);
    }
  });
  $('duration').addEventListener('change', (event) => {
    const value = Math.max(0.1, Math.min(120, Number(event.target.value) || 4));
    state.animation.duration = value;
    event.target.value = String(value);
    updateTimeline();
  });
  $('fps').addEventListener('change', (event) => {
    const value = Math.max(1, Math.min(60, Math.trunc(Number(event.target.value) || 24)));
    state.animation.fps = value;
    event.target.value = String(value);
    updateTimeline();
  });
  $('play-button').addEventListener('click', startPlayback);
  $('stop-button').addEventListener('click', () => {
    stopPlayback();
    requestFullRender(0);
  });
  $('timeline').addEventListener('input', (event) => {
    stopPlayback();
    playbackFrame = Math.max(0, Math.trunc(Number(event.target.value) || 0));
    const zoom = animationZoom(playbackFrame, animationFrameCount(), state.animation);
    state.view.zoom = zoom;
    syncViewInputs();
    scheduleCoarseRender();
    requestFullRender(180);
  });
  $('image-quality').addEventListener('input', () => {
    // Quality only affects the final encode; no rerender needed.
  });
  $('export-image').addEventListener('click', exportImage);
  $('export-video').addEventListener('click', exportVideo);
  $('cancel-export').addEventListener('click', cancelExport);
  $('toggle-sidebar').addEventListener('click', () => {
    $('sidebar').classList.toggle('collapsed');
  });

  let drag = null;
  viewport.addEventListener('pointerdown', (event) => {
    if (event.button !== 0) return;
    if ($('sidebar').contains(event.target)) return;
    stopPlayback();
    viewport.setPointerCapture(event.pointerId);
    viewport.classList.add('dragging');
    drag = {
      pointerId: event.pointerId,
      lastX: event.clientX,
      lastY: event.clientY,
      moved: false,
    };
  });
  viewport.addEventListener('pointermove', (event) => {
    if (!drag || event.pointerId !== drag.pointerId) return;
    const rect = canvas.getBoundingClientRect();
    const scaleX = canvas.width / Math.max(1, rect.width);
    const scaleY = canvas.height / Math.max(1, rect.height);
    const dx = (event.clientX - drag.lastX) * scaleX;
    const dy = (event.clientY - drag.lastY) * scaleY;
    if (dx !== 0 || dy !== 0) {
      const delta = 4 / Math.max(canvas.width, canvas.height) / state.view.zoom;
      state.view.cx -= dx * delta;
      state.view.cy -= dy * delta;
      drag.lastX = event.clientX;
      drag.lastY = event.clientY;
      drag.moved = true;
      syncViewInputs();
      scheduleCoarseRender();
    }
  });
  const finishDrag = (event) => {
    if (!drag || event.pointerId !== drag.pointerId) return;
    const moved = drag.moved;
    drag = null;
    viewport.classList.remove('dragging');
    if (moved) requestFullRender(80);
  };
  viewport.addEventListener('pointerup', finishDrag);
  viewport.addEventListener('pointercancel', finishDrag);
  viewport.addEventListener('wheel', (event) => {
    event.preventDefault();
    stopPlayback();
    const rect = canvas.getBoundingClientRect();
    const px = ((event.clientX - rect.left) / Math.max(1, rect.width)) * canvas.width;
    const py = ((event.clientY - rect.top) / Math.max(1, rect.height)) * canvas.height;
    const delta = 4 / Math.max(canvas.width, canvas.height) / state.view.zoom;
    const worldX = state.view.cx + (px - canvas.width / 2) * delta;
    const worldY = state.view.cy + (py - canvas.height / 2) * delta;
    const factor = Math.pow(1.25, -event.deltaY / 100);
    const nextZoom = Math.max(1e-12, Math.min(1e300, state.view.zoom * factor));
    const nextDelta = 4 / Math.max(canvas.width, canvas.height) / nextZoom;
    state.view.zoom = nextZoom;
    state.view.cx = worldX - (px - canvas.width / 2) * nextDelta;
    state.view.cy = worldY - (py - canvas.height / 2) * nextDelta;
    syncViewInputs();
    scheduleCoarseRender();
    requestFullRender(180);
  }, { passive: false });
  viewport.addEventListener('dblclick', resetView);

  window.addEventListener('keydown', (event) => {
    const target = event.target;
    if (target && (target.tagName === 'INPUT' || target.tagName === 'TEXTAREA' || target.tagName === 'SELECT')) {
      return;
    }
    if (event.key === 'r' || event.key === 'R') {
      resetView();
    } else if (event.key === 'h' || event.key === 'H') {
      $('sidebar').classList.toggle('collapsed');
    } else if (event.code === 'Space') {
      event.preventDefault();
      startPlayback();
    }
  });
}

function resizeCanvas() {
  const rect = viewport.getBoundingClientRect();
  const width = Math.max(64, Math.min(1600, Math.floor(rect.width || 800)));
  const height = Math.max(64, Math.min(1000, Math.floor(rect.height || 600)));
  if (canvas.width !== width || canvas.height !== height) {
    canvas.width = width;
    canvas.height = height;
    ctx2d.fillStyle = '#000000';
    ctx2d.fillRect(0, 0, width, height);
    updatePrecisionWarning();
    if (!exporting) {
      requestFullRender(0);
    }
  }
}

function init() {
  $('smooth').checked = state.render.smooth;
  $('interior-color').value = state.render.interiorColor;
  $('palette').value = state.render.palette;
  $('precision').value = state.render.precision;
  $('backend').value = state.render.backend;
  $('easing').value = state.animation.easing;
  $('video-support').textContent = describeVideoSupport();
  renderStops();
  syncPaletteVisibility();
  syncBackendControls();
  syncViewInputs();
  updateTimeline();
  bindEvents();
  resizeCanvas();
  if (typeof ResizeObserver !== 'undefined') {
    new ResizeObserver(() => resizeCanvas()).observe(viewport);
  } else {
    window.addEventListener('resize', resizeCanvas);
  }
  probeGpuSupport()
    .then((support) => {
      gpuSupport = support;
      updateGpuSupportHint();
      return support;
    })
    .catch((error) => {
      gpuSupport = {
        webgpu: false,
        webgl: false,
        webgpuError: error && error.message ? error.message : String(error),
        webglError: error && error.message ? error.message : String(error),
      };
      updateGpuSupportHint();
      return gpuSupport;
    });
  requestFullRender(0);
}

init();
