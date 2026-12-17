import createMandelbrotModule from '../wasm/mandelbrot_core.js';

let modulePromise = null;
let wasm = null;
let context = 0;
let contextKey = '';
let colorKey = '';
const decoder = new TextDecoder();

async function initModule() {
  if (!modulePromise) {
    modulePromise = createMandelbrotModule({
      locateFile: (path) => new URL(`../wasm/${path}`, import.meta.url).href,
      print: () => {},
      printErr: (message) => console.warn('[wasm]', message),
    }).then((loaded) => {
      wasm = loaded;
      return loaded;
    });
  }
  return modulePromise;
}

function readCString(pointer) {
  if (!pointer) return '';
  const heap = wasm.HEAPU8;
  let end = pointer;
  while (end < heap.length && heap[end] !== 0) end += 1;
  return decoder.decode(heap.subarray(pointer, end));
}

function paletteIndex(name) {
  switch (name) {
    case 'grayscale': return 1;
    case 'classic': return 2;
    case 'custom': return 3;
    default: return 0;
  }
}

function ensureContext(config) {
  const key = `${config.width}x${config.height}:${config.maxIterations}:${config.precision}`;
  if (context && key === contextKey) return;
  if (context) {
    wasm._mbw_destroy(context);
    context = 0;
    colorKey = '';
  }
  const precision = config.precision === 'float32' ? 1 : 0;
  context = wasm._mbw_create(config.width, config.height, config.maxIterations, precision);
  if (!context) {
    throw new Error('WASM context creation failed');
  }
  contextKey = key;
}

function applyColor(config) {
  if (config.colorKey && config.colorKey === colorKey) return;
  const color = config.color;
  wasm._mbw_color_reset(context);
  wasm._mbw_color_set_palette(context, paletteIndex(color.palette));
  if (color.palette === 'custom') {
    for (const stop of color.stops) {
      const status = wasm._mbw_color_add_stop(
        context, stop.rgb[0], stop.rgb[1], stop.rgb[2], stop.position);
      if (status !== 0) {
        throw new Error(readCString(wasm._mbw_last_error(context)) || 'invalid palette stop');
      }
    }
  }
  wasm._mbw_color_set_cycle(context, color.cycle | 0);
  wasm._mbw_color_set_smooth(context, color.smooth ? 1 : 0);
  wasm._mbw_color_set_interior(context, color.interior[0], color.interior[1], color.interior[2]);
  const status = wasm._mbw_color_commit(context);
  if (status !== 0) {
    throw new Error(readCString(wasm._mbw_last_error(context)) || 'invalid color settings');
  }
  colorKey = config.colorKey || '';
}

async function handleRender(message) {
  const { id, tile, config } = message;
  try {
    await initModule();
    ensureContext(config);
    applyColor(config);
    const viewStatus = wasm._mbw_set_view(context, config.zoom, config.cx, config.cy);
    if (viewStatus !== 0) {
      throw new Error(readCString(wasm._mbw_last_error(context)) || 'invalid view');
    }
    const status = wasm._mbw_render_region(context, tile.x, tile.y, tile.width, tile.height);
    if (status !== 0) {
      throw new Error(readCString(wasm._mbw_last_error(context)) || 'render failed');
    }
    const pointer = wasm._mbw_region_data(context);
    const pixelCount = tile.width * tile.height;
    const source = wasm.HEAPU8.subarray(pointer, pointer + pixelCount * 3);
    const rgba = new Uint8ClampedArray(pixelCount * 4);
    for (let index = 0, offset = 0; index < pixelCount; index += 1, offset += 3) {
      const target = index * 4;
      rgba[target] = source[offset];
      rgba[target + 1] = source[offset + 1];
      rgba[target + 2] = source[offset + 2];
      rgba[target + 3] = 255;
    }
    self.postMessage({
      type: 'result',
      id,
      tile,
      width: tile.width,
      height: tile.height,
      pixels: rgba.buffer,
      meta: message.meta,
    }, [rgba.buffer]);
  } catch (error) {
    self.postMessage({
      type: 'error',
      id,
      tile,
      error: error && error.message ? error.message : String(error),
    });
  }
}

self.onmessage = async (event) => {
  const message = event.data;
  if (!message || typeof message !== 'object') return;
  if (message.type === 'warmup') {
    try {
      await initModule();
      self.postMessage({ type: 'ready' });
    } catch (error) {
      self.postMessage({ type: 'init-error', error: error && error.message ? error.message : String(error) });
    }
    return;
  }
  if (message.type === 'render') {
    await handleRender(message);
  }
};
