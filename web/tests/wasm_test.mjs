// Node smoke test for the Emscripten WASM module (no browser required).
// Usage: node web/tests/wasm_test.mjs [path/to/mandelbrot_core.js]
import assert from 'node:assert/strict';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const modulePath = process.argv[2] || path.resolve('build/wasm-emscripten-web/mandelbrot_core.js');
const factory = (await import(pathToFileURL(path.resolve(modulePath)).href)).default;
const wasm = await factory();

const ctx = wasm._mbw_create(64, 64, 64, 0);
assert.ok(ctx, 'context creation');
assert.equal(wasm._mbw_set_view(ctx, 1.0, 0.0, 0.0), 0, 'set view');

// Custom palette + interior color sanity: center pixel (0,0) is interior.
assert.equal(wasm._mbw_color_reset(ctx), undefined);
wasm._mbw_color_set_palette(ctx, 2); // classic
wasm._mbw_color_set_smooth(ctx, 1);
wasm._mbw_color_set_interior(ctx, 0x10, 0x20, 0x30);
assert.equal(wasm._mbw_color_commit(ctx), 0, 'commit color');

assert.equal(wasm._mbw_render_region(ctx, 0, 0, 64, 64), 0, 'render region');
const pointer = wasm._mbw_region_data(ctx);
assert.ok(pointer > 0, 'region pointer');
const center = (32 * 64 + 32) * 3;
assert.deepEqual(
  Array.from(wasm.HEAPU8.subarray(pointer + center, pointer + center + 3)),
  [0x10, 0x20, 0x30],
  'interior color at center',
);

// Rendering a sub-region (tile) must match the corresponding pixels of the full frame.
const full = wasm.HEAPU8.slice(pointer, pointer + 64 * 64 * 3);
assert.equal(wasm._mbw_render_region(ctx, 16, 16, 16, 16), 0, 'render tile');
const tilePointer = wasm._mbw_region_data(ctx);
const tile = wasm.HEAPU8.slice(tilePointer, tilePointer + 16 * 16 * 3);
for (let row = 0; row < 16; row += 1) {
  const fullOffset = ((16 + row) * 64 + 16) * 3;
  const tileOffset = row * 16 * 3;
  assert.deepEqual(
    Array.from(tile.subarray(tileOffset, tileOffset + 16 * 3)),
    Array.from(full.subarray(fullOffset, fullOffset + 16 * 3)),
    `tile row ${row}`,
  );
}

// ViewSequence parity for the linear animation used by the web exporter.
const zoom = wasm._mbw_animation_zoom(2, 9, 1.0, 256.0, 1);
assert.ok(Math.abs(zoom - 4.0) < 1e-12, `linear animation zoom: ${zoom}`);
assert.ok(Math.abs(wasm._mbw_float64_min_step_ulps(ctx)) > 0, 'min step diagnostic');

wasm._mbw_destroy(ctx);
console.log('wasm web core smoke test passed');
