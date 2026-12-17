// Node test for the JS palette mirror used by the GPU backends. The expected
// hashes were produced by src/ColorPalette.cpp (build_color_map RGB output and
// smooth_table float32 bytes) so the GPU color tables stay bit-identical to
// the WASM CPU path.
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import { buildColorMapRgba, smoothTable } from '../src/palette.js';

const cases = [
  {
    name: 'blackbody',
    maxIterations: 500,
    color: { palette: 'blackbody', interior: [0, 0, 0] },
    hash: 'e05270e8fb99e276a7897f355c143a82565f67f114d2ccfd2700fdbbf6e0c059',
  },
  {
    name: 'grayscale',
    maxIterations: 300,
    color: { palette: 'grayscale', interior: [0, 0, 0] },
    hash: '986cf66cff1e3a73106ee83898ef8d5ee8b25a43a28318f743e4b89d82438091',
  },
  {
    name: 'classic',
    maxIterations: 400,
    color: { palette: 'classic', interior: [0, 0, 0] },
    hash: '6b6e796ba56ce2fc73734fa18c01ee9ba71b5ab99cd79e2823d4d8ab475aeaf8',
  },
  {
    name: 'custom uniform',
    maxIterations: 200,
    color: {
      palette: 'custom',
      cycle: 0,
      interior: [1, 2, 3],
      stops: [
        { rgb: [255, 0, 0], position: 0 },
        { rgb: [0, 255, 0], position: 0.25 },
        { rgb: [0, 0, 255], position: 1 },
      ],
    },
    hash: 'a371f3b049cee36692af38f76dd09905fd75dd7dd01a14c649e925d89ba7da57',
  },
  {
    name: 'custom cyclic',
    maxIterations: 200,
    color: {
      palette: 'custom',
      cycle: 50,
      interior: [10, 20, 30],
      stops: [
        { rgb: [10, 20, 30], position: 0.1 },
        { rgb: [200, 100, 50], position: 0.6 },
        { rgb: [250, 240, 230], position: 0.9 },
      ],
    },
    hash: '6020bfe3efcb1d0f953e0571f83e404566c61c991767866d34a0132d49811f02',
  },
];

for (const testCase of cases) {
  const rgba = buildColorMapRgba(testCase.color, testCase.maxIterations);
  const rgb = Buffer.alloc((testCase.maxIterations + 1) * 3);
  for (let index = 0; index < testCase.maxIterations + 1; index += 1) {
    rgb[index * 3] = rgba[index * 4];
    rgb[index * 3 + 1] = rgba[index * 4 + 1];
    rgb[index * 3 + 2] = rgba[index * 4 + 2];
  }
  const actual = crypto.createHash('sha256').update(rgb).digest('hex');
  assert.equal(actual, testCase.hash, `${testCase.name} color map`);
}

const smooth = smoothTable();
assert.equal(smooth.length, 513);
const smoothHash = crypto
  .createHash('sha256')
  .update(Buffer.from(smooth.buffer, smooth.byteOffset, smooth.byteLength))
  .digest('hex');
assert.equal(smoothHash, 'e5df80fc9d2aa440bf171b3bf88e98308a1227879d7d023e104728d85ca2b9ee', 'smooth table');

console.log('web palette test passed');
