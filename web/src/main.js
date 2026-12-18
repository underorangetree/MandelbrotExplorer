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
const DEFAULT_CENTER_TEXT = {
  x: '-0.743643887037158704752191506114774',
  y: '0.131825904205311970493132056385139',
};
const DEFAULT_VIEW = {
  zoom: 0.8,
  cx: DEFAULT_CENTER.x,
  cy: DEFAULT_CENTER.y,
  cxText: DEFAULT_CENTER_TEXT.x,
  cyText: DEFAULT_CENTER_TEXT.y,
};
const DEFAULT_STOPS = [
  { color: '#000000', position: 0.0 },
  { color: '#ffffff', position: 1.0 },
];
const TILE_SIZE = 256;
const HP_TILE_SIZE = 64;
const HP_PREVIEW_TILE_SIZE = 64;
const MAX_EXPORT_DIMENSION = 4096;
const MAX_EXPORT_PIXELS = 16 * 1024 * 1024;
const MAX_VIDEO_FRAMES = 1800;
const EXPORT_PRESETS = {
  '720p': { width: 1280, height: 720 },
  '1080p': { width: 1920, height: 1080 },
  '1440p': { width: 2560, height: 1440 },
  '4k': { width: 3840, height: 2160 },
};

const PRESETS = {
  default: { ...DEFAULT_VIEW },
  deep: { ...DEFAULT_VIEW, zoom: 1e6 },
  misiurewicz: {
    zoom: 1e9,
    cx: -0.10109636384562,
    cy: 0.95628651080914,
    cxText: '-0.10109636384562',
    cyText: '0.95628651080914',
  },
  elephant: {
    zoom: 200,
    cx: 0.281717,
    cy: 0.577135,
    cxText: '0.281717',
    cyText: '0.577135',
  },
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
const PREVIEW_SCALE = 0.25;
const previewCanvas = document.createElement('canvas');
const previewCtx = previewCanvas.getContext('2d', { alpha: false });
let previewBackBuffer = null;
let fullBackBuffer = null;
let presentedView = null;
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
let hpPool = null;
let hpPoolPromise = null;
let hpFailed = false;
let hpFailureReason = '';
let pendingExport = null;
let wakeLockSentinel = null;
let urlSyncScheduled = false;
let urlSyncSuppressed = false;
let lastAppliedHash = '';
let wheelHistoryTimer = null;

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

function formatCenterDouble(value) {
  return Number.isFinite(value) ? String(value) : '0';
}

function decimalParts(text) {
  const trimmed = String(text ?? '').trim();
  const match = /^([+-]?)(\d*)(?:\.(\d*))?(?:[eE]([+-]?\d+))?$/.exec(trimmed);
  if (!match) return null;
  const intPart = match[2] || '';
  const fracPart = match[3] || '';
  if (!intPart && !fracPart) return null;
  const exp = match[4] ? Number(match[4]) : 0;
  if (!Number.isFinite(exp)) return null;
  return {
    negative: match[1] === '-',
    digits: (intPart + fracPart).replace(/^0+(?=\d)/, '') || '0',
    fracLength: fracPart.length,
    exp,
  };
}

function decimalFractionDigits(text) {
  const parts = decimalParts(text);
  if (!parts) return 0;
  return Math.max(0, parts.fracLength - parts.exp);
}

function parseDecimalScaled(text, scale) {
  const parts = decimalParts(text);
  if (!parts) return null;
  const shift = parts.exp - parts.fracLength + scale;
  const magnitude = BigInt(parts.digits);
  let scaled;
  if (shift >= 0) {
    scaled = magnitude * (10n ** BigInt(shift));
  } else {
    scaled = magnitude / (10n ** BigInt(-shift));
  }
  return parts.negative ? -scaled : scaled;
}

function formatScaledDecimal(value, scale) {
  const negative = value < 0n;
  let digits = (negative ? -value : value).toString();
  if (digits.length <= scale) {
    digits = '0'.repeat(scale - digits.length + 1) + digits;
  }
  const intPart = digits.slice(0, digits.length - scale) || '0';
  const fracPart = digits.slice(digits.length - scale).replace(/0+$/, '');
  return (negative ? '-' : '') + intPart + (fracPart ? `.${fracPart}` : '');
}

function decimalScaleFor(zoom, ...texts) {
  const zoomDigits = Math.ceil(Math.log10(Math.max(1, zoom))) + 24;
  let scale = Math.max(24, Number.isFinite(zoomDigits) ? zoomDigits : 24);
  for (const text of texts) {
    scale = Math.max(scale, decimalFractionDigits(text));
  }
  return Math.min(scale, 2000);
}

function doubleToScaled(value, scale) {
  if (!Number.isFinite(value) || value === 0) return 0n;
  return parseDecimalScaled(value.toExponential(20), scale);
}

// Adds a double offset to a decimal center string without losing precision at
// deep zooms, where a single pixel step is far below one double ULP.
function shiftCenterText(text, offset, zoom, otherText = '') {
  if (!Number.isFinite(offset) || offset === 0) return text;
  const scale = decimalScaleFor(zoom, text, otherText);
  const base = parseDecimalScaled(text, scale);
  const delta = doubleToScaled(offset, scale);
  if (base === null || delta === null) {
    return formatCenterDouble(Number(text) + offset);
  }
  return formatScaledDecimal(base + delta, scale);
}

function shiftViewCenter(offsetX, offsetY) {
  const zoom = state.view.zoom;
  const cxText = state.view.cxText ?? formatCenterDouble(state.view.cx);
  const cyText = state.view.cyText ?? formatCenterDouble(state.view.cy);
  state.view.cxText = shiftCenterText(cxText, offsetX, zoom, cyText);
  state.view.cyText = shiftCenterText(cyText, offsetY, zoom, cxText);
  // Keep numeric fields as a coarse fallback for direct rendering; the
  // decimal texts are authoritative for HP and display-transform math.
  state.view.cx += offsetX;
  state.view.cy += offsetY;
}

// Returns a - b in the c-plane as doubles (used for the CSS display
// transform; the subtraction itself is done on the decimal center strings).
function centerDifference(a, b, zoom) {
  const ax = a.cxText ?? formatCenterDouble(a.cx);
  const ay = a.cyText ?? formatCenterDouble(a.cy);
  const bx = b.cxText ?? formatCenterDouble(b.cx);
  const by = b.cyText ?? formatCenterDouble(b.cy);
  const scale = decimalScaleFor(zoom, ax, ay, bx, by);
  const axs = parseDecimalScaled(ax, scale);
  const bxs = parseDecimalScaled(bx, scale);
  const ays = parseDecimalScaled(ay, scale);
  const bys = parseDecimalScaled(by, scale);
  if (axs === null || bxs === null || ays === null || bys === null) {
    return [a.cx - b.cx, a.cy - b.cy];
  }
  return [
    Number(formatScaledDecimal(axs - bxs, scale)),
    Number(formatScaledDecimal(ays - bys, scale)),
  ];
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

function buildPermalinkHash() {
  const params = new URLSearchParams();
  params.set('cx', state.view.cxText ?? formatCenterDouble(state.view.cx));
  params.set('cy', state.view.cyText ?? formatCenterDouble(state.view.cy));
  params.set('zoom', String(state.view.zoom));
  params.set('iter', String(state.render.maxIterations));
  params.set('precision', state.render.precision);
  params.set('backend', state.render.backend);
  params.set('palette', state.render.palette);
  params.set('smooth', state.render.smooth ? '1' : '0');
  params.set('interior', state.render.interiorColor);
  params.set('cycle', String(state.render.cycle));
  if (state.render.palette === 'custom') {
    params.set(
      'stops',
      state.render.stops.map((stop) => `${stop.color}@${stop.position}`).join(','),
    );
  }
  return '#' + params.toString();
}

function updateViewUrlHash({ push = false } = {}) {
  const hash = buildPermalinkHash();
  if (location.hash === hash) {
    lastAppliedHash = hash;
    return;
  }
  try {
    if (push && history.pushState) {
      history.pushState(null, '', hash);
    } else if (history.replaceState) {
      history.replaceState(null, '', hash);
    } else {
      location.hash = hash;
    }
  } catch {
    return;
  }
  lastAppliedHash = hash;
}

function scheduleUrlSync() {
  if (urlSyncScheduled || urlSyncSuppressed) return;
  urlSyncScheduled = true;
  requestAnimationFrame(() => {
    urlSyncScheduled = false;
    if (!exporting && !urlSyncSuppressed) updateViewUrlHash();
  });
}

function parseStopsFromUrl(text) {
  if (!text) return null;
  const items = text.split(',');
  if (items.length < 2 || items.length > 16) return null;
  const stops = [];
  let previous = -Infinity;
  for (const item of items) {
    const separator = item.lastIndexOf('@');
    if (separator <= 0) return null;
    const color = item.slice(0, separator).trim().toLowerCase();
    const position = Number(item.slice(separator + 1));
    if (!/^#[0-9a-f]{6}$/i.test(color)) return null;
    if (!Number.isFinite(position) || position < 0 || position > 1 || position <= previous) {
      return null;
    }
    stops.push({ color, position });
    previous = position;
  }
  return stops;
}

function applyStateFromHash(hash = location.hash) {
  const raw = String(hash || '').replace(/^#/, '');
  if (!raw) return false;
  const params = new URLSearchParams(raw);
  let changed = false;
  const cx = params.get('cx');
  const cy = params.get('cy');
  if (cx !== null && cy !== null &&
      Number.isFinite(Number(cx)) && Number.isFinite(Number(cy))) {
    state.view.cx = Number(cx);
    state.view.cy = Number(cy);
    state.view.cxText = cx.trim();
    state.view.cyText = cy.trim();
    changed = true;
  }
  if (params.has('zoom')) {
    const zoom = Number(params.get('zoom'));
    if (Number.isFinite(zoom) && zoom > 0) {
      state.view.zoom = Math.max(1e-12, Math.min(1e300, zoom));
      changed = true;
    }
  }
  if (params.has('iter')) {
    const iterations = Number(params.get('iter'));
    if (Number.isFinite(iterations)) {
      state.render.maxIterations = Math.max(1, Math.min(100000, Math.trunc(iterations)));
      changed = true;
    }
  }
  const precision = params.get('precision');
  if (['float64', 'float32', 'double-single'].includes(precision)) {
    state.render.precision = precision;
    changed = true;
  }
  const backend = params.get('backend');
  if (['auto', 'webgpu', 'webgl', 'cpu'].includes(backend)) {
    state.render.backend = backend;
    changed = true;
  }
  const palette = params.get('palette');
  if (['blackbody', 'grayscale', 'classic', 'custom'].includes(palette)) {
    state.render.palette = palette;
    changed = true;
  }
  if (params.has('smooth')) {
    const smooth = params.get('smooth');
    state.render.smooth = smooth === '1' || smooth === 'true';
    changed = true;
  }
  if (params.has('interior')) {
    const interior = params.get('interior');
    if (/^#[0-9a-f]{6}$/i.test(interior)) {
      state.render.interiorColor = interior.toLowerCase();
      changed = true;
    }
  }
  if (params.has('cycle')) {
    const cycle = Number(params.get('cycle'));
    if (Number.isFinite(cycle)) {
      state.render.cycle = Math.max(0, Math.min(1000000, Math.trunc(cycle)));
      changed = true;
    }
  }
  const stops = parseStopsFromUrl(params.get('stops'));
  if (stops != null) {
    state.render.stops = stops;
    changed = true;
  }
  return changed;
}

async function acquireWakeLock() {
  if (wakeLockSentinel) return;
  try {
    if (navigator.wakeLock && typeof navigator.wakeLock.request === 'function') {
      wakeLockSentinel = await navigator.wakeLock.request('screen');
      wakeLockSentinel.addEventListener('release', () => {
        wakeLockSentinel = null;
      });
    }
  } catch {
    wakeLockSentinel = null;
  }
}

function releaseWakeLock() {
  if (!wakeLockSentinel) return;
  try {
    wakeLockSentinel.release();
  } catch { /* ignore */ }
  wakeLockSentinel = null;
}

function isLikelyMobile() {
  if (navigator.userAgentData && navigator.userAgentData.mobile === true) {
    return true;
  }
  const coarse = typeof matchMedia === 'function' && matchMedia('(pointer: coarse)').matches;
  const mobileUserAgent = /Android|iPhone|iPad|iPod|Mobile/i.test(navigator.userAgent || '');
  return coarse || mobileUserAgent;
}

function canShareFile(file) {
  if (!file || typeof navigator.share !== 'function' ||
      typeof navigator.canShare !== 'function') {
    return false;
  }
  try {
    return Boolean(navigator.canShare({ files: [file] }));
  } catch {
    return false;
  }
}

function deliverExportBlob(blob, filename, detail, kind) {
  let file = null;
  try {
    const type = blob.type || (kind === 'video' ? 'video/webm' : 'image/png');
    file = new File([blob], filename, { type });
  } catch {
    file = null;
  }
  if (isLikelyMobile() && canShareFile(file)) {
    pendingExport = { blob, filename, file, detail, kind };
    const button = $('share-export');
    button.textContent = kind === 'video' ? '分享 / 保存视频' : '分享 / 保存图片';
    button.hidden = false;
    setStatus(
      `已生成 ${filename}（${formatBytes(blob.size)}，${detail}），请点击“分享 / 保存”`,
      'success',
    );
    return;
  }
  pendingExport = null;
  $('share-export').hidden = true;
  downloadBlob(blob, filename);
  setStatus(`已保存 ${filename}（${formatBytes(blob.size)}，${detail}）`, 'success');
}

async function sharePendingExport() {
  if (!pendingExport) return;
  const { blob, filename, file, detail } = pendingExport;
  if (!canShareFile(file)) {
    downloadBlob(blob, filename);
    pendingExport = null;
    $('share-export').hidden = true;
    setStatus(`已保存 ${filename}（${formatBytes(blob.size)}，${detail}）`, 'success');
    return;
  }
  try {
    await navigator.share({ files: [file], title: filename, text: 'Mandelbrot Explorer 导出' });
    pendingExport = null;
    $('share-export').hidden = true;
    setStatus(`已分享 ${filename}（${formatBytes(blob.size)}）`, 'success');
  } catch (error) {
    if (error && error.name === 'AbortError') return;
    downloadBlob(blob, filename);
    pendingExport = null;
    $('share-export').hidden = true;
    setStatus(
      `无法调起系统分享，已开始下载 ${filename}（${formatBytes(blob.size)}）`,
      'success',
    );
  }
}

async function shareOrCopyLink() {
  updateViewUrlHash();
  const url = location.href;
  if (isLikelyMobile() && typeof navigator.share === 'function') {
    try {
      await navigator.share({ title: 'Mandelbrot Explorer', url });
      setStatus('已分享当前视角链接', 'success');
      return;
    } catch (error) {
      if (error && error.name === 'AbortError') return;
    }
  }
  try {
    if (navigator.clipboard && typeof navigator.clipboard.writeText === 'function' &&
        window.isSecureContext) {
      await navigator.clipboard.writeText(url);
      setStatus('已复制当前视角链接到剪贴板', 'success');
      return;
    }
  } catch { /* fall back below */ }
  try {
    const textarea = document.createElement('textarea');
    textarea.value = url;
    textarea.setAttribute('readonly', '');
    textarea.style.position = 'fixed';
    textarea.style.opacity = '0';
    document.body.appendChild(textarea);
    textarea.select();
    const copied = document.execCommand('copy');
    textarea.remove();
    if (!copied) throw new Error('copy failed');
    setStatus('已复制当前视角链接到剪贴板', 'success');
  } catch (error) {
    setStatus(`复制链接失败：${error.message || error}`, 'error');
  }
}

function restoreFromLocationHash() {
  if (location.hash === lastAppliedHash) return;
  lastAppliedHash = location.hash;
  if (!applyStateFromHash(location.hash)) return;
  syncRenderInputs();
  requestFullRender(0);
}

function registerServiceWorker() {
  if (!('serviceWorker' in navigator) || location.protocol === 'file:') return;
  if (new URLSearchParams(location.search).has('no-sw')) return;
  navigator.serviceWorker
    .register(new URL('../sw.js', import.meta.url))
    .catch(() => { /* offline support is optional */ });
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

function shouldUseHp(view = state.view, width = canvas.width, height = canvas.height) {
  if (hpFailed) return false;
  const precision = state.render.precision;
  if (precision !== 'float64' && precision !== 'double-single') return false;
  const ulps = estimateMinStepUlps(width, height, view.zoom, view.cx, view.cy, precision);
  return ulps > 0 && ulps < 4;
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
    if (precision === 'float32') {
      warning.textContent = `当前 float32 坐标间距仅约 ${ulpText} ULP，可能出现块状/量化；请切换到 float64。`;
    } else if (!hpFailed) {
      warning.textContent = `当前 ${precision} 坐标间距仅约 ${ulpText} ULP，直接渲染会失真；将使用 MPFR/HP 高精度路径。`;
    } else if (precision === 'double-single') {
      warning.textContent = `当前 double-single（约 48 位）坐标间距仅约 ${ulpText} ULP，深层结果可能失真；MPFR/HP 不可用${hpFailureReason ? `（${hpFailureReason}）` : ''}。`;
    } else {
      warning.textContent = `当前 double 坐标间距仅约 ${ulpText} ULP，直接渲染会失真；MPFR/HP 模块不可用${hpFailureReason ? `（${hpFailureReason}）` : ''}。`;
    }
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
    cxText: view.cxText ?? formatCenterDouble(view.cx),
    cyText: view.cyText ?? formatCenterDouble(view.cy),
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

function defaultHpWorkerCount() {
  const override = new URLSearchParams(location.search).get('hpWorkers');
  if (override) {
    const parsed = Math.trunc(Number(override));
    if (parsed >= 1 && parsed <= 32) return parsed;
  }
  const hardware = typeof navigator !== 'undefined' && navigator.hardwareConcurrency
    ? navigator.hardwareConcurrency
    : 2;
  // Leave one hardware thread for the UI/main thread and cap the pool so
  // each worker's WASM heap stays reasonable on high-core-count machines.
  return Math.max(1, Math.min(24, (hardware || 2) - 1 || 1));
}

function markHpFailed(error) {
  let message = error && error.message ? error.message : String(error);
  if (message === 'cancelled' && hpPool && hpPool.lastWorkerError) {
    message = hpPool.lastWorkerError;
  }
  if (!hpFailed) {
    hpFailed = true;
    hpFailureReason = message;
  }
  if (hpPool) {
    try { hpPool.terminate(); } catch { /* ignore */ }
    hpPool = null;
    hpPoolPromise = null;
  }
  updatePrecisionWarning();
  updateGpuSupportHint();
}

async function getHpPool() {
  if (hpFailed) {
    throw new Error(hpFailureReason || 'high-precision renderer unavailable');
  }
  if (!hpPool) {
    const instance = new RenderPool(defaultHpWorkerCount(), {
      workerUrl: new URL('./hp-worker.js', import.meta.url),
    });
    hpPool = instance;
    hpPoolPromise = instance.init().catch((error) => {
      if (hpPool === instance) {
        hpPool = null;
        hpPoolPromise = null;
      }
      throw error;
    });
  }
  await hpPoolPromise;
  if (hpFailed) {
    throw new Error(hpFailureReason || 'high-precision renderer unavailable');
  }
  return hpPool;
}

async function renderHpFrameTiles(width, height, config, options = {}) {
  const {
    preview = false,
    jobGeneration = 0,
    shouldCancel = () => false,
    onProgress = null,
  } = options;
  if (shouldCancel()) return null;
  const activePool = await getHpPool();
  if (shouldCancel()) return null;
  const tileSize = activePool.workerCount > 1
    ? (preview ? HP_PREVIEW_TILE_SIZE : HP_TILE_SIZE)
    : Math.max(width, height);
  const tiles = buildTiles(width, height, tileSize);
  const pixels = new Uint8ClampedArray(width * height * 4);
  let completed = 0;
  let bits = 0;
  const jobConfig = {
    width,
    height,
    zoom: config.zoom,
    cx: config.cx,
    cy: config.cy,
    cxText: config.cxText ?? formatCenterDouble(config.cx),
    cyText: config.cyText ?? formatCenterDouble(config.cy),
    maxIterations: config.maxIterations,
    multi: 1,
    color: config.color,
    colorKey: config.colorKey,
  };
  await Promise.all(tiles.map(async (tile) => {
    if (shouldCancel()) return;
    const result = await activePool.renderTile(tile, jobConfig, undefined, jobGeneration);
    if (!result || shouldCancel()) return;
    const source = new Uint8ClampedArray(result.pixels);
    copyTileRgba(pixels, width, tile, source, tile.width, tile.height);
    if (result.bits) bits = result.bits;
    completed += 1;
    if (onProgress) onProgress(completed / tiles.length);
  }));
  if (shouldCancel()) return null;
  return { pixels, bits, completed, total: tiles.length };
}

function chooseRenderPath(view = state.view, width = canvas.width, height = canvas.height) {
  if (shouldUseHp(view, width, height)) {
    return { kind: 'hp', precision: 'float64', label: 'high-precision (MPFR/HP)' };
  }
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
    if (shouldUseHp()) {
      element.textContent = '当前深度 float64 精度不足，将使用 MPFR/HP 高精度渲染。';
    } else {
      element.textContent = gpuSupport
        ? `GPU double-single：WebGPU ${gpuSupport.webgpu ? '可用' : '不可用'} · WebGL2 ${gpuSupport.webgl ? '可用' : '不可用'}；当前精度使用 WASM CPU。`
        : '正在检测 WebGPU / WebGL2 支持…';
    }
    return;
  }
  const path = chooseRenderPath();
  if (path.kind === 'hp') {
    element.textContent = '当前深度 double-single 精度不足，将使用 MPFR/HP 高精度渲染。';
  } else if (path.kind === 'gpu') {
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

function getBackBuffer(kind, width, height) {
  let buffer = kind === 'preview' ? previewBackBuffer : fullBackBuffer;
  if (!buffer || buffer.width !== width || buffer.height !== height) {
    buffer = { width, height, pixels: new Uint8ClampedArray(width * height * 4) };
    if (kind === 'preview') {
      previewBackBuffer = buffer;
    } else {
      fullBackBuffer = buffer;
    }
  }
  return buffer;
}

// Shows the last complete frame transformed to the current view while the
// next frame is being rendered. This gives immediate pan/zoom feedback without
// exposing partial tile updates.
function updateCanvasTransform() {
  if (!presentedView || presentedView.width !== canvas.width || presentedView.height !== canvas.height) {
    canvas.style.transform = '';
    return;
  }
  const size = Math.max(canvas.width, canvas.height);
  const delta0 = 4 / size / presentedView.zoom;
  const delta = 4 / size / state.view.zoom;
  if (!(delta0 > 0) || !(delta > 0) || !Number.isFinite(delta0) || !Number.isFinite(delta)) {
    canvas.style.transform = '';
    return;
  }
  const scale = delta0 / delta;
  const [dxWorld, dyWorld] = centerDifference(presentedView, state.view, state.view.zoom);
  const tx = (canvas.width / 2) * (1 - scale) + dxWorld / delta;
  const ty = (canvas.height / 2) * (1 - scale) + dyWorld / delta;
  if (!Number.isFinite(scale) || scale <= 0 || !Number.isFinite(tx) || !Number.isFinite(ty)) {
    canvas.style.transform = '';
    return;
  }
  if (Math.abs(scale - 1) < 1e-9 && Math.abs(tx) < 1e-6 && Math.abs(ty) < 1e-6) {
    canvas.style.transform = '';
    return;
  }
  const cssWidth = canvas.clientWidth || canvas.width;
  const cssHeight = canvas.clientHeight || canvas.height;
  const cssX = tx * (cssWidth / canvas.width);
  const cssY = ty * (cssHeight / canvas.height);
  canvas.style.transformOrigin = '0 0';
  canvas.style.transform = `translate(${cssX}px, ${cssY}px) scale(${scale})`;
}

function presentFullPixels(pixels, width, height, view) {
  ctx2d.putImageData(new ImageData(pixels, width, height), 0, 0);
  presentedView = {
    zoom: view.zoom,
    cx: view.cx,
    cy: view.cy,
    cxText: view.cxText ?? formatCenterDouble(view.cx),
    cyText: view.cyText ?? formatCenterDouble(view.cy),
    width: canvas.width,
    height: canvas.height,
  };
  updateCanvasTransform();
}

function presentPreviewPixels(pixels, width, height, view) {
  if (previewCanvas.width !== width || previewCanvas.height !== height) {
    previewCanvas.width = width;
    previewCanvas.height = height;
  }
  previewCtx.putImageData(new ImageData(pixels, width, height), 0, 0);
  ctx2d.imageSmoothingEnabled = true;
  ctx2d.drawImage(previewCanvas, 0, 0, canvas.width, canvas.height);
  presentedView = {
    zoom: view.zoom,
    cx: view.cx,
    cy: view.cy,
    cxText: view.cxText ?? formatCenterDouble(view.cx),
    cyText: view.cyText ?? formatCenterDouble(view.cy),
    width: canvas.width,
    height: canvas.height,
  };
  updateCanvasTransform();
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
  presentFullPixels(new Uint8ClampedArray(pixels), width, height, config);
  setLoading(false);
  setProgress(1);
  setStatus(`渲染完成 · ${width}×${height} · ${path.label}`);
}

async function renderInteractiveCpu(generation, width, height, config, path, preview) {
  const renderWidth = preview ? Math.max(64, Math.round(width * PREVIEW_SCALE)) : width;
  const renderHeight = preview ? Math.max(64, Math.round(height * PREVIEW_SCALE)) : height;
  const tiles = orderedTiles(renderWidth, renderHeight, false);
  const jobConfig = { ...config, width: renderWidth, height: renderHeight };
  const backBuffer = getBackBuffer(preview ? 'preview' : 'full', renderWidth, renderHeight);
  const pixels = backBuffer.pixels;
  setStatus(preview ? '正在渲染低分辨率预览…' : `正在渲染 ${tiles.length} 个瓦片…`);
  let completed = 0;
  const activePool = await getPool();
  if (generation !== renderGeneration || exporting) return;
  await Promise.all(tiles.map(async (tile) => {
    if (generation !== renderGeneration || exporting) return;
    let result = null;
    try {
      result = await activePool.renderTile(tile, jobConfig, undefined, generation);
    } catch (error) {
      if (generation !== renderGeneration || exporting) return;
      throw error;
    }
    if (!result || generation !== renderGeneration || exporting) return;
    const source = new Uint8ClampedArray(result.pixels);
    const rowBytes = tile.width * 4;
    for (let row = 0; row < tile.height; row += 1) {
      const destination = ((tile.y + row) * renderWidth + tile.x) * 4;
      pixels.set(source.subarray(row * rowBytes, (row + 1) * rowBytes), destination);
    }
    completed += 1;
    if (generation === renderGeneration && !exporting) {
      setProgress(completed / tiles.length);
      setStatus(preview
        ? `正在渲染低分辨率预览 ${completed}/${tiles.length}…`
        : `正在渲染 ${completed}/${tiles.length} 个瓦片…`);
    }
  }));
  if (generation !== renderGeneration || exporting) return;
  if (preview) {
    presentPreviewPixels(pixels, renderWidth, renderHeight, config);
    setLoading(false);
    setProgress(1);
    setStatus(`预览已更新 · ${width}×${height} · ${path.label}`);
  } else {
    presentFullPixels(pixels, width, height, config);
    setLoading(false);
    setProgress(1);
    setStatus(`渲染完成 · ${width}×${height} · ${path.label}`);
  }
}

async function renderInteractiveHp(generation, width, height, config, path, preview) {
  const renderWidth = preview ? Math.max(64, Math.round(width * PREVIEW_SCALE)) : width;
  const renderHeight = preview ? Math.max(64, Math.round(height * PREVIEW_SCALE)) : height;
  const activePool = await getHpPool();
  if (generation !== renderGeneration || exporting) return;
  setStatus(preview
    ? `正在使用 MPFR/HP 渲染预览（${activePool.workerCount} 个 Worker）…`
    : `正在使用 MPFR/HP 高精度渲染（${activePool.workerCount} 个 Worker）…`);
  const result = await renderHpFrameTiles(renderWidth, renderHeight, config, {
    preview,
    jobGeneration: generation,
    shouldCancel: () => generation !== renderGeneration || exporting,
    onProgress: (fraction) => {
      if (generation === renderGeneration && !exporting) {
        setProgress(fraction);
        if (!preview) {
          setStatus(`正在使用 MPFR/HP 高精度渲染 ${Math.round(fraction * 100)}%…`);
        }
      }
    },
  });
  if (!result || generation !== renderGeneration || exporting) return;
  const pixels = result.pixels;
  if (preview) {
    presentPreviewPixels(pixels, renderWidth, renderHeight, config);
    setLoading(false);
    setProgress(1);
    setStatus(`预览已更新 · ${width}×${height} · ${path.label}`);
  } else {
    presentFullPixels(pixels, width, height, config);
    setLoading(false);
    setProgress(1);
    setStatus(
      `渲染完成 · ${width}×${height} · ${path.label}${result.bits ? ` · ${result.bits} bits` : ''}`,
    );
  }
}

async function scheduleRender({ coarseOnly = false } = {}) {
  if (exporting) return;
  scheduleUrlSync();
  const generation = ++renderGeneration;
  if (pool) pool.dropStale(generation);
  if (hpPool) hpPool.dropStale(generation);
  const width = canvas.width;
  const height = canvas.height;
  if (width <= 0 || height <= 0) return;
  const baseConfig = makeRenderConfig(width, height);
  setLoading(true);
  try {
    for (;;) {
      if (generation !== renderGeneration || exporting) return;
      const path = chooseRenderPath();
      if (path.kind === 'hp') {
        try {
          await renderInteractiveHp(generation, width, height, baseConfig, path, coarseOnly);
          return;
        } catch (error) {
          if (generation !== renderGeneration || exporting) return;
          markHpFailed(error);
          continue;
        }
      }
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
      await renderInteractiveCpu(generation, width, height, config, path, coarseOnly);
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
  $('center-x').value = state.view.cxText ?? formatCenterDouble(state.view.cx);
  $('center-y').value = state.view.cyText ?? formatCenterDouble(state.view.cy);
  updatePrecisionWarning();
  updateCanvasTransform();
  scheduleUrlSync();
}

function syncRenderInputs() {
  $('maxiter').value = String(state.render.maxIterations);
  $('cycle').value = String(state.render.cycle);
  $('smooth').checked = state.render.smooth;
  $('interior-color').value = state.render.interiorColor;
  $('palette').value = state.render.palette;
  $('precision').value = state.render.precision;
  $('backend').value = state.render.backend;
  renderStops();
  syncPaletteVisibility();
  syncBackendControls();
  syncViewInputs();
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
  state.view.cxText = view.cxText ?? formatCenterDouble(view.cx);
  state.view.cyText = view.cyText ?? formatCenterDouble(view.cy);
  syncViewInputs();
  updateViewUrlHash({ push: true });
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
  $('copy-image').disabled = active;
  $('export-video').disabled = active;
  $('cancel-export').hidden = !active;
  if (active) {
    acquireWakeLock();
    stopPlayback();
    clearTimeout(fullRenderTimer);
    renderGeneration += 1;
    if (hpPool) hpPool.dropStale(renderGeneration);
    setLoading(false);
    pendingExport = null;
    $('share-export').hidden = true;
    if (pool) {
      try { pool.terminate(); } catch { /* ignore */ }
      pool = null;
      poolPromise = null;
    }
  } else {
    releaseWakeLock();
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
  if (hpPool) hpPool.cancelQueued();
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

async function renderHpFullFrame(width, height, view, config, onProgress, abort) {
  if (abort.cancelled) throw new Error('cancelled');
  const frameConfig = {
    ...config,
    zoom: view.zoom,
    cx: view.cx,
    cy: view.cy,
  };
  const result = await renderHpFrameTiles(width, height, frameConfig, {
    preview: false,
    jobGeneration: renderGeneration,
    shouldCancel: () => abort.cancelled,
    onProgress,
  });
  if (abort.cancelled) throw new Error('cancelled');
  if (!result) throw new Error('cancelled');
  return result.pixels;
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
      if (path.kind !== 'hp' && shouldUseHp(view, width, height)) {
        path = { kind: 'hp', precision: 'float64', label: 'high-precision (MPFR/HP)' };
      }
      if (path.kind === 'hp') {
        try {
          return await renderHpFullFrame(width, height, view, renderConfig, onProgress, abort);
        } catch (error) {
          if (abort.cancelled) throw new Error('cancelled');
          markHpFailed(error);
          path = chooseRenderPath(view, width, height);
          continue;
        }
      }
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
          path = chooseRenderPath(view, width, height);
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

function syncExportPresetFromInputs() {
  const width = Math.trunc(Number($('export-width').value));
  const height = Math.trunc(Number($('export-height').value));
  let matched = 'custom';
  for (const [name, preset] of Object.entries(EXPORT_PRESETS)) {
    if (preset.width === width && preset.height === height) {
      matched = name;
      break;
    }
  }
  $('export-preset').value = matched;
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

async function exportImage(action = 'download') {
  if (exporting) return;
  let dimensions;
  try {
    dimensions = readExportDimensions();
  } catch (error) {
    setStatus(error.message, 'error');
    return;
  }
  const { width, height } = dimensions;
  const format = action === 'clipboard' ? 'png' : $('image-format').value;
  const quality = Number($('image-quality').value);
  const viewSnapshot = { ...state.view };
  const renderConfig = makeRenderConfig(width, height, viewSnapshot);
  const abort = { cancelled: false, pool: null, writer: null };
  exportAbort = abort;
  setExporting(true);
  setProgress(0);
  setStatus(action === 'clipboard' ? '正在渲染并复制图片…' : '正在渲染图片…');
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
    if (action === 'clipboard') {
      if (typeof ClipboardItem === 'undefined' || !navigator.clipboard ||
          typeof navigator.clipboard.write !== 'function') {
        throw new Error('当前浏览器不支持复制图片到剪贴板');
      }
      await navigator.clipboard.write([new ClipboardItem({ [mime]: blob })]);
      if (abort.cancelled) throw new Error('cancelled');
      setProgress(1);
      setStatus(
        `已复制图片到剪贴板（${width}×${height}，${formatBytes(blob.size)}，${session.activePath().label}）`,
        'success',
      );
    } else {
      const extension = format === 'jpeg' ? 'jpg' : format;
      const filename = `mandelbrot-${width}x${height}.${extension}`;
      deliverExportBlob(blob, filename, session.activePath().label, 'image');
      setProgress(1);
    }
  } catch (error) {
    if (abort.cancelled) {
      setStatus(action === 'clipboard' ? '图片复制已取消' : '图片导出已取消');
    } else {
      setStatus(
        `${action === 'clipboard' ? '图片复制失败' : '图片导出失败'}：${error.message || error}`,
        'error',
      );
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
    deliverExportBlob(blob, filename, `${session.activePath().label}，${modeText}`, 'video');
    setProgress(1);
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
      state.view.cxText = event.target.value.trim();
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
      state.view.cyText = event.target.value.trim();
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
    state.view.cxText = DEFAULT_CENTER_TEXT.x;
    state.view.cyText = DEFAULT_CENTER_TEXT.y;
    syncViewInputs();
    updateViewUrlHash({ push: true });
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
  $('export-preset').addEventListener('change', (event) => {
    const preset = EXPORT_PRESETS[event.target.value];
    if (!preset) return;
    $('export-width').value = String(preset.width);
    $('export-height').value = String(preset.height);
  });
  for (const id of ['export-width', 'export-height']) {
    $(id).addEventListener('input', syncExportPresetFromInputs);
    $(id).addEventListener('change', syncExportPresetFromInputs);
  }
  $('image-quality').addEventListener('input', () => {
    // Quality only affects the final encode; no rerender needed.
  });
  $('export-image').addEventListener('click', () => exportImage('download'));
  $('copy-image').addEventListener('click', () => exportImage('clipboard'));
  $('export-video').addEventListener('click', exportVideo);
  $('cancel-export').addEventListener('click', cancelExport);
  $('share-export').addEventListener('click', sharePendingExport);
  $('share-link').addEventListener('click', shareOrCopyLink);
  window.addEventListener('popstate', restoreFromLocationHash);
  window.addEventListener('hashchange', restoreFromLocationHash);
  document.addEventListener('visibilitychange', () => {
    if (!document.hidden && exporting) acquireWakeLock();
  });
  $('toggle-sidebar').addEventListener('click', () => {
    $('sidebar').classList.add('collapsed');
  });
  $('show-sidebar').addEventListener('click', () => {
    $('sidebar').classList.remove('collapsed');
  });

  const activePointers = new Map();
  let drag = null;
  let pinch = null;
  let gestureMoved = false;

  const beginDrag = (pointer) => {
    pinch = null;
    drag = {
      pointerId: pointer.id,
      lastX: pointer.clientX,
      lastY: pointer.clientY,
    };
    viewport.classList.add('dragging');
  };

  const beginPinch = () => {
    const pointers = [...activePointers.values()].slice(0, 2);
    if (pointers.length < 2) {
      pinch = null;
      return;
    }
    const [a, b] = pointers;
    pinch = {
      distance: Math.hypot(b.clientX - a.clientX, b.clientY - a.clientY),
      midX: (a.clientX + b.clientX) / 2,
      midY: (a.clientY + b.clientY) / 2,
    };
    drag = null;
    viewport.classList.remove('dragging');
  };

  const applyPinchStep = (event) => {
    if (!pinch) return;
    const [a, b] = [...activePointers.values()].slice(0, 2);
    if (!a || !b) return;
    const distance = Math.hypot(b.clientX - a.clientX, b.clientY - a.clientY);
    const midX = (a.clientX + b.clientX) / 2;
    const midY = (a.clientY + b.clientY) / 2;
    const previousDistance = pinch.distance;
    const previousMidX = pinch.midX;
    const previousMidY = pinch.midY;
    pinch.distance = distance;
    pinch.midX = midX;
    pinch.midY = midY;
    if (!(distance > 0) || !(previousDistance > 0)) return;
    const rect = viewport.getBoundingClientRect();
    const scaleX = canvas.width / Math.max(1, rect.width);
    const scaleY = canvas.height / Math.max(1, rect.height);
    const prevPx = (previousMidX - rect.left) * scaleX;
    const prevPy = (previousMidY - rect.top) * scaleY;
    const curPx = (midX - rect.left) * scaleX;
    const curPy = (midY - rect.top) * scaleY;
    const factor = distance / previousDistance;
    const currentZoom = state.view.zoom;
    const nextZoom = Math.max(1e-12, Math.min(1e300, currentZoom * factor));
    if (nextZoom === currentZoom && curPx === prevPx && curPy === prevPy) return;
    const size = Math.max(canvas.width, canvas.height);
    const delta0 = 4 / size / currentZoom;
    const delta1 = 4 / size / nextZoom;
    const offsetX =
      ((prevPx - canvas.width / 2) * delta0) - ((curPx - canvas.width / 2) * delta1);
    const offsetY =
      ((prevPy - canvas.height / 2) * delta0) - ((curPy - canvas.height / 2) * delta1);
    state.view.zoom = nextZoom;
    shiftViewCenter(offsetX, offsetY);
    gestureMoved = true;
    syncViewInputs();
    scheduleCoarseRender();
  };

  viewport.addEventListener('pointerdown', (event) => {
    if (event.pointerType === 'mouse' && event.button !== 0) return;
    if ($('sidebar').contains(event.target)) return;
    stopPlayback();
    try {
      viewport.setPointerCapture(event.pointerId);
    } catch { /* ignore */ }
    if (activePointers.size === 0) {
      gestureMoved = false;
      urlSyncSuppressed = true;
    }
    activePointers.set(event.pointerId, {
      id: event.pointerId,
      clientX: event.clientX,
      clientY: event.clientY,
    });
    if (activePointers.size === 1) {
      beginDrag(activePointers.values().next().value);
    } else if (activePointers.size === 2) {
      beginPinch();
    }
  });

  viewport.addEventListener('pointermove', (event) => {
    const pointer = activePointers.get(event.pointerId);
    if (!pointer) return;
    pointer.clientX = event.clientX;
    pointer.clientY = event.clientY;
    if (activePointers.size >= 2) {
      if (!pinch) beginPinch();
      applyPinchStep(event);
      return;
    }
    if (!drag || event.pointerId !== drag.pointerId) return;
    const rect = viewport.getBoundingClientRect();
    const scaleX = canvas.width / Math.max(1, rect.width);
    const scaleY = canvas.height / Math.max(1, rect.height);
    const dx = (event.clientX - drag.lastX) * scaleX;
    const dy = (event.clientY - drag.lastY) * scaleY;
    if (dx !== 0 || dy !== 0) {
      const delta = 4 / Math.max(canvas.width, canvas.height) / state.view.zoom;
      shiftViewCenter(-dx * delta, -dy * delta);
      drag.lastX = event.clientX;
      drag.lastY = event.clientY;
      gestureMoved = true;
      syncViewInputs();
      scheduleCoarseRender();
    }
  });

  const finishPointer = (event) => {
    if (!activePointers.has(event.pointerId)) return;
    activePointers.delete(event.pointerId);
    try {
      viewport.releasePointerCapture(event.pointerId);
    } catch { /* ignore */ }
    if (activePointers.size === 1) {
      beginDrag(activePointers.values().next().value);
    } else if (activePointers.size === 0) {
      drag = null;
      pinch = null;
      viewport.classList.remove('dragging');
      urlSyncSuppressed = false;
      if (gestureMoved) {
        gestureMoved = false;
        updateViewUrlHash({ push: true });
        requestFullRender(80);
      }
    } else {
      beginPinch();
    }
  };
  viewport.addEventListener('pointerup', finishPointer);
  viewport.addEventListener('pointercancel', finishPointer);
  viewport.addEventListener('wheel', (event) => {
    event.preventDefault();
    stopPlayback();
    const rect = viewport.getBoundingClientRect();
    const px = ((event.clientX - rect.left) / Math.max(1, rect.width)) * canvas.width;
    const py = ((event.clientY - rect.top) / Math.max(1, rect.height)) * canvas.height;
    const delta = 4 / Math.max(canvas.width, canvas.height) / state.view.zoom;
    const factor = Math.pow(1.25, -event.deltaY / 100);
    const nextZoom = Math.max(1e-12, Math.min(1e300, state.view.zoom * factor));
    const nextDelta = 4 / Math.max(canvas.width, canvas.height) / nextZoom;
    const offsetX = (px - canvas.width / 2) * (delta - nextDelta);
    const offsetY = (py - canvas.height / 2) * (delta - nextDelta);
    state.view.zoom = nextZoom;
    shiftViewCenter(offsetX, offsetY);
    syncViewInputs();
    scheduleCoarseRender();
    requestFullRender(180);
    urlSyncSuppressed = true;
    clearTimeout(wheelHistoryTimer);
    wheelHistoryTimer = setTimeout(() => {
      urlSyncSuppressed = false;
      updateViewUrlHash({ push: true });
    }, 250);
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
    presentedView = null;
    canvas.style.transform = '';
    ctx2d.fillStyle = '#000000';
    ctx2d.fillRect(0, 0, width, height);
    updatePrecisionWarning();
    if (!exporting) {
      requestFullRender(0);
    }
  }
}

function init() {
  applyStateFromHash(location.hash);
  lastAppliedHash = location.hash;
  $('maxiter').value = String(state.render.maxIterations);
  $('cycle').value = String(state.render.cycle);
  $('smooth').checked = state.render.smooth;
  $('interior-color').value = state.render.interiorColor;
  $('palette').value = state.render.palette;
  $('precision').value = state.render.precision;
  $('backend').value = state.render.backend;
  $('easing').value = state.animation.easing;
  $('video-support').textContent = describeVideoSupport();
  syncExportPresetFromInputs();
  renderStops();
  syncPaletteVisibility();
  syncBackendControls();
  syncViewInputs();
  updateTimeline();
  bindEvents();
  registerServiceWorker();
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
