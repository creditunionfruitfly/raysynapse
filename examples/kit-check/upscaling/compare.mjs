// SPDX-License-Identifier: MIT
// CPU-only FSR recorded-v1 comparison. No package install, browser or GPU.
import { closeSync, existsSync, mkdirSync, openSync, readFileSync, readdirSync, writeFileSync, writeSync } from 'node:fs';
import { basename, isAbsolute, join, relative, resolve, sep } from 'node:path';
import { pathToFileURL } from 'node:url';
import { deflateSync } from 'node:zlib';

export const limits = Object.freeze({ rms: 0.5, codes: 2, share: 0.9999, cluster: 8, relative: 1e-5 });
// QualityMeasures in replay.test.cpp uses these same authored-fixture windows.
// These are measurement definitions, not absolute image-quality thresholds.
export const qualityContract = Object.freeze({ ratio: 1.02, inset: 8, warmFirstFrame: 8,
  window: 'frames8..last, or all frames when fewer than8; per-frame code parity is separate',
  brightness: 'absolute relative error of summed linear RGB; zero exact and actual sums gives0, otherwise a zero exact sum is undefined',
  rmse: 'linear RGB residual RMS; residuals rounded to float32 before double accumulation',
  temporal: 'RMS of consecutive float32 residual differences, including the cold predecessor of the first warm frame; no pair is not applicable',
  centroidScope: 'hairline-* and thick-* only; absolute mean/drift and unsigned range of warm centroid residuals, in output pixels',
  centroid: Object.freeze({ x0: 112, x1: 172, y0: 12, y1: 132, ground: Math.fround(.015) }) });
export const stages = Object.freeze({
  'prepare-inputs': ['dilated-depth', 'dilated-motion', 'current-luma', 'farthest-depth', 'reconstructed-depth'],
  'luma-pyramid': ['farthest-mip1', 'luma-summary', 'frame-info'],
  'shading-pyramid': ['shading-mip0', 'shading-mip1', 'shading-mip2'],
  'shading-change': ['shading-change'],
  'prepare-reactivity': ['dilated-reactive', 'accumulation', 'new-locks'],
  'luma-instability': ['instability', 'luma-history'],
  accumulate: ['color-history', 'result'],
});
function insist(condition, message) { if (!condition) throw new Error(message); }
export function half(bits) {
  const sign = bits & 0x8000 ? -1 : 1, e = (bits >>> 10) & 31, f = bits & 1023;
  return sign * (e === 31 ? f ? NaN : Infinity : e ? (1 + f / 1024) * 2 ** (e - 15) : f * 2 ** -24);
}
// Same shared display curve as reference/picture.mjs. Metrics use floating codes;
// only PNG storage rounds to bytes. It is not the FSR internal compressed range.
export function display(x) {
  const p = Math.max(0, x), y = p / (1 + p);
  return 255 * (y <= 0.0031308 ? 12.92 * y : 1.055 * y ** (1 / 2.4) - 0.055);
}
export function recorded(bytes, name = 'recorded input') {
  insist(bytes.length >= 92 && bytes.subarray(0, 8).equals(Buffer.from([82, 83, 85, 80, 73, 78, 0, 1])), `${name}: recorded v1 magic`);
  const [rw, rh, width, height, sw, sh] = Array.from({ length: 6 }, (_, i) => bytes.readUInt32LE(12 + i * 4));
  insist([rw, rh, width, height, sw, sh].every(x => x > 0 && x <= 16384) && rw <= width && rh <= height && rw <= sw && rh <= sh, `${name}: extents`);
  const expected = 92 + rw * rh * 8 + sw * sh * 14;
  insist(expected <= 1024 ** 3 && bytes.length === expected, `${name}: payload length`);
  insist((bytes.readUInt32LE(8) & ~3) === 0, `${name}: flags`);
  for (let i = 36; i < 88; i += 4) insist(Number.isFinite(bytes.readFloatLE(i)), `${name}: nonfinite constant at ${i}`);
  return { width, height, rw, rh, frame: bytes.readUInt32LE(88) };
}
function values(bytes, channels, bytesPerChannel, read, label) {
  insist(bytes.length % (channels * bytesPerChannel) === 0, `${label}: payload length`);
  const result = new Float64Array(bytes.length / bytesPerChannel);
  for (let i = 0; i < result.length; ++i) {
    result[i] = read(bytes, i * bytesPerChannel);
    insist(Number.isFinite(result[i]), `${label}: nonfinite value at ${i}`);
  }
  return result;
}
export function rgba16(bytes, width, height) {
  insist(bytes.length === width * height * 8, 'RGBA16F payload length');
  return values(bytes, 4, 2, (b, i) => half(b.readUInt16LE(i)), 'RGBA16F');
}
export function picture(rgba, width, height, control = '') {
  insist(['', 'shift', 'brighten'].includes(control), 'control must be shift or brighten');
  const result = new Float64Array(width * height * 3);
  for (let y = 0; y < height; ++y) for (let x = 0; x < width; ++x) {
    // One-pixel right translation, clamped edge; applied only to the left output.
    const source = (y * width + (control === 'shift' ? Math.max(0, x - 1) : x)) * 4;
    for (let c = 0; c < 3; ++c) result[(y * width + x) * 3 + c] = Math.min(255, display(rgba[source + c]) + (control === 'brighten' ? 3 : 0));
  }
  return result;
}
export function metrics(left, right, width, height) {
  const n = width * height;
  insist(left.length === n * 3 && right.length === n * 3, 'picture dimensions');
  let sum = 0, maximum = 0, outside = 0;
  const mask = new Uint8Array(n), queue = new Uint32Array(n);
  for (let p = 0; p < n; ++p) {
    let m = 0;
    for (let c = 0; c < 3; ++c) { const d = Math.abs(left[p * 3 + c] - right[p * 3 + c]); insist(Number.isFinite(d), 'nonfinite picture'); sum += d * d; m = Math.max(m, d); }
    maximum = Math.max(maximum, m);
    if (m > limits.codes) { mask[p] = 1; ++outside; }
  }
  // Eight-connected clusters. Report the largest bounding box, and enforce each
  // box independently; a long one-pixel line must not hide behind a compact blob.
  let largest = { pixels: 0, width: 0, height: 0, x: 0, y: 0 }, badCluster = false, clusters = 0;
  for (let start = 0; start < n; ++start) {
    if (!mask[start]) continue;
    let head = 0, tail = 1, x0 = start % width, x1 = x0, y0 = Math.floor(start / width), y1 = y0;
    mask[start] = 0; queue[0] = start;
    while (head < tail) {
      const p = queue[head++], x = p % width, y = Math.floor(p / width);
      x0 = Math.min(x0, x); x1 = Math.max(x1, x); y0 = Math.min(y0, y); y1 = Math.max(y1, y);
      for (let yy = Math.max(0, y - 1); yy <= Math.min(height - 1, y + 1); ++yy)
        for (let xx = Math.max(0, x - 1); xx <= Math.min(width - 1, x + 1); ++xx) {
          const q = yy * width + xx; if (mask[q]) { mask[q] = 0; queue[tail++] = q; }
        }
    }
    ++clusters;
    const box = { pixels: tail, width: x1 - x0 + 1, height: y1 - y0 + 1, x: x0, y: y0 };
    if (box.width > limits.cluster || box.height > limits.cluster) badCluster = true;
    if (box.width * box.height > largest.width * largest.height || box.width * box.height === largest.width * largest.height && box.pixels > largest.pixels) largest = box;
  }
  const rms = Math.sqrt(sum / (n * 3)), within = 1 - outside / n;
  return { rms, maximum, within, outside, clusters, largest, pass: rms <= limits.rms && within >= limits.share && !badCluster };
}
function brightness(rgba, exact) {
  let actual = 0, target = 0;
  for (let p = 0; p < exact.length / 3; ++p) for (let c = 0; c < 3; ++c) {
    const weight = [0.2126, 0.7152, 0.0722][c]; actual += rgba[p * 4 + c] * weight; target += exact[p * 3 + c] * weight;
  }
  return { mean: actual / (exact.length / 3), exact: target / (exact.length / 3), relative: target ? actual / target - 1 : actual === 0 ? 0 : null };
}
// Every sequence gets RGB brightness/RMSE and adjacent-frame error-delta RMS.
// Only the authored hairline/thick families have a defined line-centroid ROI.
// Preserve replay's float32 residual/centroid arithmetic and double accumulators.
export class QualityMeasures {
  constructor(line = false) {
    this.line = line; this.squared = 0; this.deltaSquared = 0; this.sum = 0; this.exactSum = 0;
    this.samples = 0; this.deltaSamples = 0; this.previous = null; this.residuals = []; this.warmFrames = 0;
  }
  add(rgba, exact, width, height, warm) {
    insist(rgba.length === width * height * 4 && exact.length === width * height * 3, 'quality picture dimensions');
    if (this.previous) insist(this.previous.width === width && this.previous.height === height, 'quality sequence dimensions changed');
    const errors = new Float32Array(exact.length), roi = qualityContract.centroid;
    let squared = 0, deltaSquared = 0, sum = 0, exactSum = 0, samples = 0;
    let weighted = 0, weight = 0, exactWeighted = 0, exactWeight = 0;
    const lineWeight = (r, g, b) => Math.max(0, Math.fround(Math.fround(Math.fround(Math.fround(r + g) + b) / 3) - roi.ground));
    for (let y = qualityContract.inset; y + qualityContract.inset < height; ++y)
      for (let x = qualityContract.inset; x + qualityContract.inset < width; ++x) {
        const p = y * width + x;
        for (let c = 0; c < 3; ++c) {
          const k = p * 3 + c, error = Math.fround(rgba[p * 4 + c] - exact[k]);
          insist(Number.isFinite(error), 'nonfinite quality residual');
          errors[k] = error; squared += error * error; sum += rgba[p * 4 + c]; exactSum += exact[k]; ++samples;
          if (this.previous) { const delta = error - this.previous.errors[k]; deltaSquared += delta * delta; }
        }
        if (this.line && x >= roi.x0 && x < roi.x1 && y >= roi.y0 && y < roi.y1) {
          const actual = lineWeight(rgba[p * 4], rgba[p * 4 + 1], rgba[p * 4 + 2]);
          const wanted = lineWeight(exact[p * 3], exact[p * 3 + 1], exact[p * 3 + 2]);
          weighted += (x + .5) * actual; weight += actual; exactWeighted += (x + .5) * wanted; exactWeight += wanted;
        }
      }
    const residual = weight > 0 && exactWeight > 0 ? weighted / weight - exactWeighted / exactWeight : null;
    const relative = samples ? exactSum !== 0 ? sum / exactSum - 1 : sum === 0 ? 0 : null : null;
    if (warm) {
      ++this.warmFrames; this.squared += squared; this.sum += sum; this.exactSum += exactSum; this.samples += samples;
      if (this.previous) { this.deltaSquared += deltaSquared; this.deltaSamples += samples; }
      if (this.line) this.residuals.push(residual);
    }
    const frame = { warm, samples, rmse: samples ? Math.sqrt(squared / samples) : null, brightness: relative,
      temporal: this.previous && samples ? Math.sqrt(deltaSquared / samples) : null, centroidResidual: residual };
    this.previous = { errors, width, height };
    return frame;
  }
  finish() {
    const defined = this.residuals.length > 0 && this.residuals.every(Number.isFinite);
    const mean = defined ? this.residuals.reduce((sum, value) => sum + value, 0) / this.residuals.length : null;
    return { warmFrames: this.warmFrames, samples: this.samples, deltaSamples: this.deltaSamples,
      brightness: this.samples ? this.exactSum !== 0 ? this.sum / this.exactSum - 1 : this.sum === 0 ? 0 : null : null,
      rmse: this.samples ? Math.sqrt(this.squared / this.samples) : null,
      temporal: this.deltaSamples ? Math.sqrt(this.deltaSquared / this.deltaSamples) : null,
      centroid: { applicable: this.line, samples: this.residuals.length, mean,
        range: defined ? Math.max(...this.residuals) - Math.min(...this.residuals) : null,
        drift: defined ? this.residuals.at(-1) - this.residuals[0] : null } };
  }
}
// No epsilon or absolute allowance: an AMD zero requires an exact port zero.
// Undefined AMD measurements cannot qualify quality; an undefined port metric
// against a defined AMD value fails. Non-applicable metrics never count as passes.
export function compareError(port, amd, { active = true, applicable = true, reason = '' } = {}) {
  insist([port, amd].every(value => value === null || Number.isFinite(value) && value >= 0), 'quality errors must be finite nonnegative numbers or null');
  const result = { port, amd, maximum: amd === null ? null : qualityContract.ratio * amd, pass: null };
  if (!applicable) return { ...result, status: 'not applicable', reason };
  if (!active) return { ...result, status: 'waiting for the reference', reason: 'signed AMD runtime results are required' };
  if (amd === null) return { ...result, status: 'waiting for the reference', reason: 'AMD metric is undefined for the measurement window' };
  if (port === null) return { ...result, status: 'fail', pass: false, reason: 'port metric is undefined while AMD is defined' };
  const pass = port <= result.maximum;
  return { ...result, status: pass ? 'pass' : 'fail', pass };
}
const absolute = value => value === null ? null : Math.abs(value);
export function compareQuality(port, amd, active) {
  const metrics = {
    brightness: compareError(absolute(port.brightness), absolute(amd.brightness), { active }),
    rmse: compareError(port.rmse, amd.rmse, { active }),
    temporal: compareError(port.temporal, amd.temporal, { active, applicable: port.deltaSamples > 0 || amd.deltaSamples > 0, reason: 'no adjacent frames in the measurement window' }),
    centroidMean: compareError(absolute(port.centroid.mean), absolute(amd.centroid.mean), { active, applicable: port.centroid.applicable, reason: 'not an authored line sequence' }),
    centroidRange: compareError(port.centroid.range, amd.centroid.range, { active, applicable: port.centroid.applicable, reason: 'not an authored line sequence' }),
    centroidDrift: compareError(absolute(port.centroid.drift), absolute(amd.centroid.drift), { active, applicable: port.centroid.applicable, reason: 'not an authored line sequence' }),
  };
  const rows = Object.values(metrics), failed = rows.some(row => row.pass === false), waiting = rows.some(row => row.status === 'waiting for the reference');
  return { status: failed ? 'fail' : waiting ? 'waiting for the reference' : 'pass', pass: failed ? false : waiting ? null : true,
    ratioLimit: qualityContract.ratio, port, amd, metrics };
}
function crc32(data) {
  let c = 0xffffffff;
  for (const byte of data) { c ^= byte; for (let i = 0; i < 8; ++i) c = (c >>> 1) ^ (c & 1 ? 0xedb88320 : 0); }
  return (c ^ 0xffffffff) >>> 0;
}
function chunk(type, data) {
  const tag = Buffer.from(type), out = Buffer.alloc(data.length + 12);
  out.writeUInt32BE(data.length); tag.copy(out, 4); data.copy(out, 8); out.writeUInt32BE(crc32(Buffer.concat([tag, data])), out.length - 4); return out;
}
export function png(width, height, panels) {
  insist(panels.length > 0 && panels.every(p => p.length === width * height * 3), 'PNG dimensions');
  const w = width * panels.length, row = w * 3 + 1, data = Buffer.alloc(row * height);
  for (let y = 0; y < height; ++y) for (let panel = 0; panel < panels.length; ++panel)
    for (let x = 0; x < width; ++x) for (let c = 0; c < 3; ++c)
      data[y * row + 1 + (panel * width + x) * 3 + c] = Math.round(Math.max(0, Math.min(255, panels[panel][(y * width + x) * 3 + c])));
  const header = Buffer.alloc(13); header.writeUInt32BE(w); header.writeUInt32BE(height, 4); header[8] = 8; header[9] = 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', header), chunk('IDAT', deflateSync(data)), chunk('IEND', Buffer.alloc(0))]);
}
function sequences(root) {
  return readdirSync(root, { withFileTypes: true }).filter(d => d.isDirectory() && readdirSync(join(root, d.name)).some(f => /^\d{4}\.rsup$/.test(f))).map(d => d.name).sort();
}
function frames(folder) {
  const files = readdirSync(folder).filter(f => /^\d{4}\.rsup$/.test(f)).sort();
  insist(files.length && files.every((name, i) => name === `${String(i + 1).padStart(4, '0')}.rsup`), `${folder}: noncontiguous frame files`);
  return files;
}
const formats = {
  r8unorm: [1, 1, 'unorm'], rg8unorm: [2, 1, 'unorm'], rgba8unorm: [4, 1, 'unorm'],
  r16float: [1, 2, 'half'], rg16float: [2, 2, 'half'], rgba16float: [4, 2, 'half'],
  r32float: [1, 4, 'float'], rgba32float: [4, 4, 'float'],
};
function passImages(folder) {
  const manifest = JSON.parse(readFileSync(join(folder, 'manifest.json'), 'utf8'));
  insist(manifest.version === 1 && Array.isArray(manifest.images), `${folder}: pass manifest version`);
  const result = new Map();
  for (const image of manifest.images) {
    const key = `${image.stage}/${image.resource}`, fmt = formats[String(image.format).toLowerCase()];
    insist(!result.has(key) && fmt && basename(image.file) === image.file && !['.', '..'].includes(image.file), `${folder}: duplicate or invalid image ${key}`);
    insist([image.width, image.height, image.channels].every(Number.isInteger) && image.width > 0 && image.height > 0 && image.width <= 16384 && image.height <= 16384 && image.channels > 0 && image.channels <= fmt[0], `${folder}: dimensions ${key}`);
    const data = readFileSync(join(folder, image.file));
    insist(data.length === image.width * image.height * fmt[0] * fmt[1], `${folder}: payload ${key}`);
    result.set(key, { ...image, fmt, data });
  }
  return result;
}
function passValue(image, pixel, channel) {
  const [stride, size, kind] = image.fmt, offset = (pixel * stride + channel) * size;
  return kind === 'unorm' ? image.data[offset] / 255 : kind === 'half' ? half(image.data.readUInt16LE(offset)) : image.data.readFloatLE(offset);
}
export function tolerance(a, b, kind) {
  if (!Number.isFinite(a) || !Number.isFinite(b)) return false;
  if (kind === 'float') return a === b || b !== 0 && Math.abs(a - b) <= Math.abs(b) * limits.relative;
  if (kind === 'unorm') return Math.abs(a - b) <= 1 / 255 + 1e-15;
  // Both operands came from binary16 storage. Compare adjacent representable
  // values, including the smaller step below an exact power of two and -0/+0.
  const rank = value => {
    const magnitude = Math.abs(value), e = Math.floor(Math.log2(magnitude));
    const bits = magnitude < 2 ** -14 ? Math.round(magnitude * 2 ** 24) : (e + 15) * 1024 + Math.round((magnitude / 2 ** e - 1) * 1024);
    return value < 0 ? 32768 - bits : 32768 + bits;
  };
  return Math.abs(rank(a) - rank(b)) <= 1;
}
function comparePasses(left, right, outlier, sequence, frame) {
  const a = passImages(left), b = passImages(right), records = [];
  for (const [stage, names] of Object.entries(stages)) for (const resource of names) {
    const key = `${stage}/${resource}`, l = a.get(key), r = b.get(key);
    insist(l && r, `${sequence}/${frame}: missing ${key}`);
    insist(l.width === r.width && l.height === r.height && l.channels === r.channels && l.fmt[2] === r.fmt[2], `${sequence}/${frame}: mismatched ${key}`);
    let outside = 0, maximum = 0;
    for (let p = 0; p < l.width * l.height; ++p) for (let c = 0; c < l.channels; ++c) {
      const lv = passValue(l, p, c), rv = passValue(r, p, c);
      maximum = Math.max(maximum, Math.abs(lv - rv));
      if (!tolerance(lv, rv, r.fmt[2])) {
        ++outside;
        writeSync(outlier, JSON.stringify({ sequence, frame, stage, resource, x: p % l.width, y: Math.floor(p / l.width), channel: c, left: Number.isFinite(lv) ? lv : String(lv), right: Number.isFinite(rv) ? rv : String(rv), reason: 'unexplained' }) + '\n');
      }
    }
    const within = 1 - outside / (l.width * l.height * l.channels);
    // A passing pixel share can hide a systematic error; retain every outlier
    // and require its cause to be explained before claiming pass-by-pass parity.
    records.push({ stage, resource, within, outside, maximum, sharePass: within >= limits.share, pass: outside === 0, needsExplanation: outside > 0 });
  }
  const known = new Set(Object.entries(stages).flatMap(([s, names]) => names.map(n => `${s}/${n}`)));
  return { images: records, extraLeft: [...a.keys()].filter(k => !known.has(k)), extraRight: [...b.keys()].filter(k => !known.has(k)) };
}
export function compare(leftRoot, rightRoot, options = {}) {
  leftRoot = resolve(leftRoot); rightRoot = resolve(rightRoot);
  const output = resolve(options.output ?? 'out/upscaling-1c/comparison');
  const inside = (parent, child) => { const r = relative(parent, child); return r === '' || !isAbsolute(r) && r !== '..' && !r.startsWith(`..${sep}`); };
  for (const input of [leftRoot, rightRoot]) insist(!inside(input, output) && !inside(output, input), 'comparison output must be separate from input folders');
  mkdirSync(output, { recursive: true });
  const selected = root => sequences(root).filter(name => !options.sequence || name === options.sequence);
  const names = selected(leftRoot), other = selected(rightRoot);
  insist(names.length > 0 && JSON.stringify(names) === JSON.stringify(other), 'sequence lists differ or are empty');
  const provenance = existsSync(join(rightRoot, 'reference.json')) ? JSON.parse(readFileSync(join(rightRoot, 'reference.json'), 'utf8')) : null;
  // The host creates this provenance only after verifying the signed AMD DLLs
  // and querying the selected provider. A folder compared with itself is never
  // an independent reference, even if it happens to contain runtime provenance.
  const amdReference = leftRoot !== rightRoot && provenance?.mode === 'runtime' && /^3\.1\.\d+$/.test(provenance.expectedVersion ?? '') && typeof provenance.provider?.name === 'string' && provenance.provider.name.length > 0;
  const report = { version: 2, left: leftRoot, right: rightRoot, limits, qualityContract, control: options.control ?? '', reference: provenance,
    signedRuntimeReference: !!amdReference, sequences: [], firstDivergence: null, codeParityPass: true, qualityPass: null, pass: null };
  let worst = null;
  const outliers = options.passes ? openSync(join(output, 'pass-outliers.jsonl'), 'w') : null;
  try {
    for (const sequence of names) {
      const left = join(leftRoot, sequence), right = join(rightRoot, sequence), files = frames(left);
      insist(JSON.stringify(files) === JSON.stringify(frames(right)), `${sequence}: frame lists differ`);
      const row = { sequence, frames: [], codeParityPass: true, pass: null };
      const line = /^(hairline|thick)-/.test(sequence), portQuality = new QualityMeasures(line), amdQuality = new QualityMeasures(line);
      let frameIndex = 0;
      let totalPixels = 0, squared = 0, outside = 0, maximum = 0, largest = { width: 0, height: 0, pixels: 0 }, leftMean = 0, rightMean = 0, exactMean = 0;
      for (const file of files) {
        const stem = file.slice(0, -5), input = readFileSync(join(left, file));
        insist(input.equals(readFileSync(join(right, file))), `${sequence}/${file}: input bytes differ`);
        const { width, height } = recorded(input, `${sequence}/${file}`), count = width * height;
        const exactBytes = readFileSync(join(left, `${stem}.reference.rgb32f`));
        insist(exactBytes.length === count * 12 && exactBytes.equals(readFileSync(join(right, `${stem}.reference.rgb32f`))), `${sequence}/${file}: exact picture missing/different`);
        const exact = values(exactBytes, 3, 4, (b, i) => b.readFloatLE(i), 'exact reference');
        const la = rgba16(readFileSync(join(left, `${stem}.rgba16f`)), width, height), ra = rgba16(readFileSync(join(right, `${stem}.rgba16f`)), width, height);
        const lp = picture(la, width, height, options.control), rp = picture(ra, width, height), score = metrics(lp, rp, width, height);
        const lb = brightness(la, exact), rb = brightness(ra, exact);
        ++frameIndex;
        const warm = files.length < qualityContract.warmFirstFrame || frameIndex >= qualityContract.warmFirstFrame;
        const frame = { frame: stem, ...score, codeParityPass: score.pass, fullFrameLuminance: { left: lb, right: rb },
          qualityMetrics: { port: portQuality.add(la, exact, width, height, warm), amd: amdQuality.add(ra, exact, width, height, warm) } };
        // Frame `pass` means code parity only; whole quality is judged on replay's
        // warm aggregate window below. Keep its explicit name in report version2.
        delete frame.pass;
        if (options.passes) {
          frame.passes = comparePasses(join(left, 'passes', stem), join(right, 'passes', stem), outliers, sequence, stem);
          const first = frame.passes.images.find(image => image.outside > 0);
          if (first && !report.firstDivergence) report.firstDivergence = { sequence, frame: stem, ...first };
          if (first) frame.codeParityPass = false;
        }
        row.frames.push(frame); row.codeParityPass &&= frame.codeParityPass;
        totalPixels += count; squared += score.rms ** 2 * count; outside += score.outside; maximum = Math.max(maximum, score.maximum);
        leftMean += lb.mean * count; rightMean += rb.mean * count; exactMean += lb.exact * count;
        if (score.largest.width * score.largest.height > largest.width * largest.height) largest = score.largest;
        if (!worst || score.rms > worst.rms) worst = { sequence, frame: stem, rms: score.rms, width, height, panels: [lp, rp, Float64Array.from(exact, display)] };
        if (!options.quiet) console.log(`${sequence}/${stem} RMS=${score.rms.toFixed(5)} max=${score.maximum.toFixed(5)} within2=${(score.within * 100).toFixed(6)}% cluster=${score.largest.width}x${score.largest.height} fullFrameLuminance=${lb.relative === null ? 'undefined' : (100 * lb.relative).toFixed(4)}%/${rb.relative === null ? 'undefined' : (100 * rb.relative).toFixed(4)}% parity=${frame.codeParityPass ? 'match' : 'different'} quality=${amdReference ? 'measured below' : 'waiting for the reference'}`);
      }
      row.aggregate = { rms: Math.sqrt(squared / totalPixels), maximum, within: 1 - outside / totalPixels, largest, fullFrameLuminance: { left: exactMean ? leftMean / exactMean - 1 : null, right: exactMean ? rightMean / exactMean - 1 : null } };
      row.quality = compareQuality(portQuality.finish(), amdQuality.finish(), !!amdReference);
      row.pass = !row.codeParityPass || row.quality.pass === false ? false : row.quality.pass;
      row.status = row.pass === false ? 'fail' : row.pass === null ? 'waiting for the reference' : 'pass';
      report.sequences.push(row); report.codeParityPass &&= row.codeParityPass;
      if (!options.quiet) console.log(`${sequence}: ${files.length} frames RMS=${row.aggregate.rms.toFixed(5)} max=${maximum.toFixed(5)} within2=${(row.aggregate.within * 100).toFixed(6)}% cluster=${largest.width}x${largest.height} parity=${row.codeParityPass ? 'match' : 'different'} quality=${row.quality.status} metrics=${JSON.stringify(row.quality.metrics)}`);
    }
  } finally { if (outliers !== null) closeSync(outliers); }
  writeFileSync(join(output, 'worst.png'), png(worst.width, worst.height, worst.panels));
  report.worst = { sequence: worst.sequence, frame: worst.frame, rms: worst.rms, png: 'worst.png', panels: ['left (with control if requested)', 'right', 'exact'] };
  report.qualityPass = report.sequences.some(row => row.quality.pass === false) ? false : report.sequences.some(row => row.quality.pass === null) ? null : true;
  // Controls exercise the numerical parity gates; their flag alone never fails
  // a result. Quality measurements still describe the unmodified recorded files.
  report.pass = !report.codeParityPass || report.qualityPass === false ? false : report.qualityPass;
  report.status = report.pass === false ? 'fail' : report.pass === null ? 'waiting for the reference' : 'pass';
  report.exitCode = report.pass === false ? 1 : report.pass === null ? 3 : 0;
  writeFileSync(join(output, 'report.json'), JSON.stringify(report, null, 2) + '\n');
  if (!options.quiet) console.log(JSON.stringify({ status: report.status, pass: report.pass, codeParityPass: report.codeParityPass, qualityPass: report.qualityPass, firstDivergence: report.firstDivergence, worst: report.worst, output }));
  return report;
}
function main(args) {
  const positional = [], options = {};
  for (let i = 0; i < args.length; ++i) {
    if (args[i] === '--passes') options.passes = true;
    else if (['--out', '--control', '--sequence'].includes(args[i])) { insist(i + 1 < args.length, `${args[i]} needs a value`); options[args[i] === '--out' ? 'output' : args[i].slice(2)] = args[++i]; }
    else if (args[i].startsWith('-')) throw new Error(`Unknown option ${args[i]}`);
    else positional.push(args[i]);
  }
  insist(positional.length === 2, 'Usage: node compare.mjs LEFT RIGHT --out OUT [--passes] [--sequence NAME] [--control shift|brighten]');
  insist(!options.control || ['shift', 'brighten'].includes(options.control), 'Unknown control');
  process.exitCode = compare(...positional, options).exitCode;
}
if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
  try { main(process.argv.slice(2)); } catch (error) { console.error(error.message); process.exitCode = 2; }
}
