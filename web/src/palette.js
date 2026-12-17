// JS mirror of src/ColorPalette.cpp used by the browser GPU backends.
// Keeping the formulas identical means the WebGPU/WebGL2 double-single
// renderers produce the same palette/interior/smooth colors as the WASM CPU
// path without loading a second WASM instance on the main thread.

export const SMOOTH_TABLE_SEGMENTS = 512;
export const SMOOTH_TABLE_MIN_R2 = 4.0;
export const SMOOTH_TABLE_MAX_R2 = 256.0;

const f32 = Math.fround;

function clampByteFloat(value) {
  const clamped = Math.min(255.0, Math.max(0.0, value));
  return Math.trunc(clamped);
}

function sampleStops(stops, t) {
  if (!stops || stops.length === 0) return [0, 0, 0];
  if (t <= stops[0].position) return stops[0].rgb;
  if (t >= stops[stops.length - 1].position) return stops[stops.length - 1].rgb;
  for (let index = 0; index + 1 < stops.length; index += 1) {
    const a = stops[index];
    const b = stops[index + 1];
    if (t >= a.position && t <= b.position) {
      const span = b.position - a.position;
      const fraction = span > 0 ? (t - a.position) / span : 1.0;
      const rgb = [0, 0, 0];
      for (let channel = 0; channel < 3; channel += 1) {
        const value = a.rgb[channel] + (b.rgb[channel] - a.rgb[channel]) * fraction;
        rgb[channel] = clampByteFloat(value + 0.5);
      }
      return rgb;
    }
  }
  return stops[stops.length - 1].rgb;
}

// Returns RGBA8 bytes for entries 0..maxIterations (interior last).
export function buildColorMapRgba(settings, maxIterations) {
  const entries = maxIterations + 1;
  const output = new Uint8Array(entries * 4);
  const iterScale = f32(4.0);
  const minKelvin = f32(100.0);
  const maxKelvin = f32(6000.0);
  const customCycle = settings.cycle > 0
    ? Number(settings.cycle)
    : Math.max(1, maxIterations - 1);
  const cyclicCustom = settings.cycle > 0;
  const palette = settings.palette || 'blackbody';
  const stops = settings.stops || [];

  for (let iter = 0; iter < maxIterations; iter += 1) {
    let r = 0.0;
    let g = 0.0;
    let b = 0.0;
    if (palette === 'custom') {
      let t = iter / customCycle;
      if (cyclicCustom) {
        t -= Math.floor(t);
      } else {
        t = Math.min(1.0, Math.max(0.0, t));
      }
      const rgb = sampleStops(stops, t);
      r = rgb[0];
      g = rgb[1];
      b = rgb[2];
    } else if (palette === 'grayscale') {
      const t = f32(f32(iter) / f32(Math.max(1, maxIterations - 1)));
      const value = clampByteFloat(f32(f32(255.0) * f32(Math.sqrt(t))));
      r = value;
      g = value;
      b = value;
    } else if (palette === 'classic') {
      const classicCycleLength = 360;
      const cycle = iter % classicCycleLength;
      const hue = f32(f32(cycle) / f32(classicCycleLength));
      const scaled = f32(hue * f32(6.0));
      const sectorFloat = Math.floor(scaled);
      const sector = Math.trunc(sectorFloat) % 6;
      const fraction = f32(scaled - f32(sectorFloat));
      const saturation = f32(0.8);
      const brightness = f32(0.8);
      const value = f32(f32(255.0) * brightness);
      const p = f32(value * f32(1.0 - saturation));
      const q = f32(value * f32(1.0 - f32(saturation * fraction)));
      const u = f32(value * f32(1.0 - f32(saturation * f32(1.0 - fraction))));
      switch (sector) {
        case 0: r = value; g = u; b = p; break;
        case 1: r = q; g = value; b = p; break;
        case 2: r = p; g = value; b = u; break;
        case 3: r = p; g = q; b = value; break;
        case 4: r = u; g = p; b = value; break;
        default: r = value; g = p; b = q; break;
      }
    } else {
      const kelvin = Math.min(f32(minKelvin + f32(iterScale * f32(iter))), maxKelvin);
      b = f32(f32(f32(f32(f32(51 * iterScale) * kelvin) * f32(kelvin - f32(2000))) / f32(800)) / maxKelvin);
      g = f32(f32(f32(f32(f32(51 * iterScale) * kelvin) * f32(kelvin - f32(500))) / f32(1100)) / maxKelvin);
      r = f32(f32(f32(255 * iterScale) * kelvin) / maxKelvin);
    }
    const offset = iter * 4;
    output[offset] = clampByteFloat(r);
    output[offset + 1] = clampByteFloat(g);
    output[offset + 2] = clampByteFloat(b);
    output[offset + 3] = 255;
  }
  const interior = settings.interior || [0, 0, 0];
  const interiorOffset = maxIterations * 4;
  output[interiorOffset] = interior[0] & 0xff;
  output[interiorOffset + 1] = interior[1] & 0xff;
  output[interiorOffset + 2] = interior[2] & 0xff;
  output[interiorOffset + 3] = 255;
  return output;
}

let cachedSmoothTable = null;

// Float32 smooth correction table, matching mandelbrot::smooth_table().
export function smoothTable() {
  if (cachedSmoothTable) return cachedSmoothTable;
  const table = new Float32Array(SMOOTH_TABLE_SEGMENTS + 1);
  const step = (SMOOTH_TABLE_MAX_R2 - SMOOTH_TABLE_MIN_R2) / SMOOTH_TABLE_SEGMENTS;
  for (let index = 0; index <= SMOOTH_TABLE_SEGMENTS; index += 1) {
    const r2 = SMOOTH_TABLE_MIN_R2 + index * step;
    table[index] = f32(1.0 - Math.log2(0.5 * Math.log2(r2)));
  }
  cachedSmoothTable = table;
  return table;
}
