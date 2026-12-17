import createMandelbrotHp from '../wasm/mandelbrot_hp.js';

let modulePromise = null;
let wasm = null;
let colorKey = '';
const decoder = new TextDecoder();

async function initModule() {
  if (!modulePromise) {
    modulePromise = createMandelbrotHp({
      locateFile: (path) => new URL(`../wasm/${path}`, import.meta.url).href,
      print: () => {},
      printErr: (message) => console.warn('[hp-wasm]', message),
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

function applyColor(config) {
  if (config.colorKey && config.colorKey === colorKey) return;
  const color = config.color;
  wasm._mbh_color_reset();
  wasm._mbh_color_set_palette(paletteIndex(color.palette));
  if (color.palette === 'custom') {
    for (const stop of color.stops) {
      const status = wasm._mbh_color_add_stop(
        stop.rgb[0], stop.rgb[1], stop.rgb[2], stop.position);
      if (status !== 0) {
        throw new Error(readCString(wasm._mbh_last_error()) || 'invalid palette stop');
      }
    }
  }
  wasm._mbh_color_set_cycle(color.cycle | 0);
  wasm._mbh_color_set_smooth(color.smooth ? 1 : 0);
  wasm._mbh_color_set_interior(color.interior[0], color.interior[1], color.interior[2]);
  const status = wasm._mbh_color_commit();
  if (status !== 0) {
    throw new Error(readCString(wasm._mbh_last_error()) || 'invalid color settings');
  }
  colorKey = config.colorKey || '';
}

async function handleRender(message) {
  try {
    await initModule();
    const config = message.config;
    applyColor(config);
    const tile = message.tile || config.tile || null;
    const pointer = tile
      ? wasm.ccall(
          'mbh_render_region',
          'number',
          ['string', 'string', 'number', 'number', 'number', 'number', 'number',
            'number', 'number', 'number', 'number'],
          [
            config.cxText,
            config.cyText,
            config.zoom,
            config.width,
            config.height,
            config.maxIterations,
            config.multi ? 1 : 0,
            tile.x,
            tile.y,
            tile.width,
            tile.height,
          ],
        )
      : wasm.ccall(
          'mbh_render',
          'number',
          ['string', 'string', 'number', 'number', 'number', 'number', 'number'],
          [
            config.cxText,
            config.cyText,
            config.zoom,
            config.width,
            config.height,
            config.maxIterations,
            config.multi ? 1 : 0,
          ],
        );
    if (!pointer) {
      throw new Error(readCString(wasm._mbh_last_error()) || 'high-precision render failed');
    }
    const outWidth = tile ? tile.width : config.width;
    const outHeight = tile ? tile.height : config.height;
    const byteLength = outWidth * outHeight * 4;
    const source = new Uint8ClampedArray(wasm.HEAPU8.buffer, pointer, byteLength);
    const pixels = new Uint8ClampedArray(source);
    self.postMessage({
      type: 'result',
      id: message.id,
      tile,
      width: outWidth,
      height: outHeight,
      pixels: pixels.buffer,
      renderMs: wasm._mbh_last_ms(),
      bits: wasm._mbh_last_bits(),
      meta: message.meta,
    }, [pixels.buffer]);
  } catch (error) {
    self.postMessage({
      type: 'error',
      id: message.id,
      tile: message.tile || null,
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
      self.postMessage({
        type: 'init-error',
        error: error && error.message ? error.message : String(error),
      });
    }
    return;
  }
  if (message.type === 'render') {
    await handleRender(message);
  }
};
