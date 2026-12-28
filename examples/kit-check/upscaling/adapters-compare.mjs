// SPDX-License-Identifier: MIT
// Replay adapter evidence only. Measurement definitions belong to compare.mjs.
import { existsSync, mkdirSync, readFileSync, readdirSync, realpathSync, statSync, writeFileSync } from 'node:fs';
import { dirname, isAbsolute, join, relative, resolve, sep } from 'node:path';
import { pathToFileURL } from 'node:url';
import { isMainThread, parentPort, Worker, workerData } from 'node:worker_threads';
import { display, picture, png, QualityMeasures, qualityContract, recorded, rgba16 } from './compare.mjs';

const MiB = 1024 ** 2;
export const reportLimits = Object.freeze({ seconds: 290, rssBytes: 960 * MiB, frameWorkingBytes: 640 * MiB, fileBytes: 128 * MiB });
const insist = (condition, message) => { if (!condition) throw new Error(message); };
const same = (left, right) => JSON.stringify(left) === JSON.stringify(right);
function read(path) {
  insist(statSync(path).size <= reportLimits.fileBytes, `${path}: report file limit`);
  return readFileSync(path);
}
function json(path) { return JSON.parse(read(path).toString('utf8')); }
function sequences(root) {
  return readdirSync(root, { withFileTypes: true }).filter(entry => entry.isDirectory() &&
    readdirSync(join(root, entry.name)).some(name => /^\d{4}\.rsup$/.test(name))).map(entry => entry.name).sort();
}
function frames(folder) {
  const files = readdirSync(folder).filter(name => /^\d{4}\.rsup$/.test(name)).sort();
  insist(files.length > 0 && files.length <= 240 && files.every((name, i) => name === `${String(i + 1).padStart(4, '0')}.rsup`), `${folder}: noncontiguous or oversized sequence`);
  return files;
}
function canonicalOutput(path) {
  if (existsSync(path)) return realpathSync(path);
  return join(canonicalOutput(dirname(path)), relative(dirname(path), path));
}
function separate(inputs, output) {
  const inside = (parent, child) => { const name = relative(parent, child); return name === '' || !isAbsolute(name) && name !== '..' && !name.startsWith(`..${sep}`); };
  for (const input of inputs) insist(!inside(input, output) && !inside(output, input), 'report output must be separate from input folders');
  insist(new Set(inputs).size === inputs.length, 'adapter and reference inputs must be independent folders');
}
function provenance(root, vendor) {
  const p = json(join(root, 'adapter.json'));
  insist(p.schema === 1 && p.mode === 'adapter' && p.backend === 'Direct3D12' && p.vendor === vendor &&
    typeof p.provider?.name === 'string' && p.provider.name.length > 0, `${vendor}: missing production-adapter provenance`);
  return p;
}
function runtimeLock(root) {
  const rows = read(join(root, 'runtime-lock.tsv')).toString('utf8').split(/\r?\n/).filter(line => line && !line.startsWith('#')).map(line => {
    const fields = line.split('\t');
    insist(fields.length === 4 && fields.every(Boolean), `${root}: malformed runtime lock`);
    const [name, signer, version, hash] = fields;
    insist(/^amd_fidelityfx_(loader|upscaler)_dx12\.dll$/.test(name) && /^\d+\.\d+\.\d+\.\d+$/.test(version) && /^[a-f0-9]{64}$/i.test(hash), `${root}: invalid AMD runtime lock identity`);
    return { name, signer, version, sha256: hash.toLowerCase() };
  }).sort((a, b) => a.name.localeCompare(b.name));
  insist(rows.length === 2 && rows[0].name !== rows[1].name, `${root}: exact AMD runtime lock pair required`);
  return rows;
}
function table(rows) {
  const number = value => value === null ? 'not applicable' : Number(value).toPrecision(7);
  const safe = value => String(value).replace(/[|\r\n]/g, ' ');
  return ['| Sequence | Output | Frames | RGB brightness error | RGB RMSE | Temporal RMS | Centroid mean / range / drift (px) |',
    '| --- | --- | ---: | ---: | ---: | ---: | --- |', ...rows.map(row => {
      const m = row.metrics, c = m.centroid;
      return `| ${safe(row.sequence)} | ${safe(row.label)} | ${row.frames.length} | ${number(m.brightness)} | ${number(m.rmse)} | ${number(m.temporal)} | ${[c.mean, c.range, c.drift].map(number).join(' / ')} |`;
    })].join('\n') + '\n';
}

export function compareAdapters(options) {
  const started = Date.now();
  const checkLimits = () => {
    insist(Date.now() - started < reportLimits.seconds * 1000, 'adapter report exceeded 290 seconds');
    insist(process.memoryUsage().rss < reportLimits.rssBytes, 'adapter report exceeded RSS limit');
  };
  const referenceRoot = realpathSync(resolve(options.amdReference));
  const amdRoot = realpathSync(resolve(options.amd));
  const dlssRoot = options.dlss ? realpathSync(resolve(options.dlss)) : null;
  const roots = [referenceRoot, amdRoot, ...(dlssRoot ? [dlssRoot] : [])];
  const output = canonicalOutput(resolve(options.output));
  separate(roots, output);
  const reference = json(join(referenceRoot, 'reference.json')), amd = provenance(amdRoot, 'amd');
  insist(reference.schema === 1 && reference.mode === 'runtime' && reference.backend === 'Direct3D12' &&
    /^3\.1\.\d+$/.test(reference.expectedVersion ?? '') && reference.provider?.name, 'signed AMD runtime provenance is required');
  insist(amd.expectedVersion === reference.expectedVersion && amd.provider.name === reference.provider.name,
    'AMD provider/version differs from the signed reference; comparison stopped');
  insist(amd.adapter === reference.adapter, 'AMD adapter GPU differs from the signed reference');
  const lockedFiles = runtimeLock(referenceRoot);
  insist(same(lockedFiles, runtimeLock(amdRoot)), 'AMD runtime file locks differ from the signed reference');
  const declared = (amd.runtimeFiles ?? []).map(file => ({ name: file.name, signer: file.signer, version: file.version, sha256: file.sha256?.toLowerCase() })).sort((a, b) => a.name.localeCompare(b.name));
  insist(same(lockedFiles, declared), 'AMD production provenance differs from its runtime file lock');
  const dlss = dlssRoot ? provenance(dlssRoot, 'dlss') : null;
  if (dlss) insist(dlss.adapter === reference.adapter, 'DLSS report must use the same GPU as the AMD reference');
  const selected = root => sequences(root).filter(name => !options.sequence || name === options.sequence);
  const names = selected(referenceRoot);
  insist(names.length > 0 && roots.every(root => same(names, selected(root))), 'sequence lists differ or are empty');
  const report = { schema: 1, purpose: 'AMD adapter identity and vendor measurements against the same fine reference',
    limits: reportLimits, qualityContract, reference, adapters: { amd, dlss }, amdIdentical: true,
    dlssQualification: 'measurement only; no DLSS reference or equivalence claim', sequences: [], rows: [] };
  let worst = null;
  for (const sequence of names) {
    const files = frames(join(referenceRoot, sequence));
    insist(roots.every(root => same(files, frames(join(root, sequence)))), `${sequence}: frame lists differ`);
    const labels = ['AMD signed reference', 'AMD production adapter', ...(dlssRoot ? ['DLSS production adapter'] : [])];
    const measures = labels.map(() => new QualityMeasures(/^(hairline|thick)-/.test(sequence)));
    const rows = labels.map(label => ({ sequence, label, frames: [], metrics: null }));
    const identities = [];
    for (let index = 0; index < files.length; ++index) {
      checkLimits();
      const file = files[index], stem = file.slice(0, -5), input = read(join(referenceRoot, sequence, file));
      for (const root of roots.slice(1)) insist(input.equals(read(join(root, sequence, file))), `${sequence}/${file}: input bytes differ`);
      const { width, height } = recorded(input, `${sequence}/${file}`), count = width * height;
      // Conservative live storage allowance: raw/decoded images, retained error
      // planes and final PNG encoder copies. The worst PNG is made only once,
      // after measurements, so prior compressed PNGs never accumulate in-loop.
      insist(count * 512 + input.length * 3 < reportLimits.frameWorkingBytes, `${sequence}/${file}: frame working-set limit`);
      const fine = read(join(referenceRoot, sequence, `${stem}.reference.rgb32f`));
      insist(fine.length === count * 12, `${sequence}/${stem}: fine-reference dimensions`);
      for (const root of roots.slice(1)) insist(fine.equals(read(join(root, sequence, `${stem}.reference.rgb32f`))), `${sequence}/${stem}: fine reference differs`);
      const exact = new Float32Array(count * 3);
      for (let i = 0; i < exact.length; ++i) { exact[i] = fine.readFloatLE(i * 4); insist(Number.isFinite(exact[i]), `${sequence}/${stem}: nonfinite fine reference`); }
      const raw = roots.map(root => read(join(root, sequence, `${stem}.rgba16f`)));
      const equal = raw[0].equals(raw[1]);
      let firstByte = null;
      if (!equal) { firstByte = 0; while (firstByte < Math.min(raw[0].length, raw[1].length) && raw[0][firstByte] === raw[1][firstByte]) ++firstByte; }
      identities.push({ frame: stem, identical: equal, firstDifferentByte: firstByte });
      report.amdIdentical &&= equal;
      const pixels = raw.map(bytes => rgba16(bytes, width, height));
      const warm = files.length < qualityContract.warmFirstFrame || index + 1 >= qualityContract.warmFirstFrame;
      for (let i = 0; i < rows.length; ++i) rows[i].frames.push({ frame: stem, ...measures[i].add(pixels[i], exact, width, height, warm) });
      const score = rows.at(-1).frames.at(-1).rmse;
      if (worst === null || (score ?? -1) > (worst.rmse ?? -1)) {
        worst = { sequence, frame: stem, rmse: score, width, height };
      }
      checkLimits();
    }
    rows.forEach((row, i) => { row.metrics = measures[i].finish(); });
    report.rows.push(...rows); report.sequences.push({ sequence, amdIdentity: identities });
  }
  checkLimits();
  report.exitCode = report.amdIdentical ? 0 : 1;
  report.worst = { sequence: worst.sequence, frame: worst.frame, rmse: worst.rmse, png: 'worst.png',
    panels: ['AMD signed reference', dlssRoot ? 'DLSS production adapter' : 'AMD production adapter', 'fine reference'] };
  mkdirSync(output, { recursive: true });
  const panels = [referenceRoot, dlssRoot ?? amdRoot].map(root => picture(rgba16(read(join(root, worst.sequence, `${worst.frame}.rgba16f`)), worst.width, worst.height), worst.width, worst.height));
  const fine = read(join(referenceRoot, worst.sequence, `${worst.frame}.reference.rgb32f`));
  panels.push(Float64Array.from({ length: fine.length / 4 }, (_, i) => display(fine.readFloatLE(i * 4))));
  writeFileSync(join(output, 'worst.png'), png(worst.width, worst.height, panels));
  checkLimits();
  const markdown = table(report.rows);
  writeFileSync(join(output, 'table.md'), markdown);
  report.elapsedSeconds = (Date.now() - started) / 1000;
  writeFileSync(join(output, 'report.json'), JSON.stringify(report, null, 2) + '\n');
  checkLimits();
  if (!options.quiet) console.log(markdown + `AMD byte identity: ${report.amdIdentical ? 'pass' : 'FAIL'}; DLSS: measurements only\n${output}`);
  return report;
}
function main(args) {
  const options = {};
  for (let i = 0; i < args.length; i += 2) {
    insist(['--amd-reference', '--amd', '--dlss', '--out', '--sequence'].includes(args[i]) && args[i + 1] && !args[i + 1].startsWith('--'), `unknown or incomplete argument: ${args[i]}`);
    const key = ({ '--amd-reference': 'amdReference', '--out': 'output' })[args[i]] ?? args[i].slice(2);
    insist(!(key in options), `duplicate option ${args[i]}`); options[key] = args[i + 1];
  }
  insist(options.amdReference && options.amd && options.output,
    'Usage: node adapters-compare.mjs --amd-reference ROOT --amd ROOT [--dlss ROOT] --out OUT [--sequence NAME]');
  console.log(`LIMITS seconds=${reportLimits.seconds} rss-MiB=${reportLimits.rssBytes / MiB} frame-working-MiB=${reportLimits.frameWorkingBytes / MiB}`);
  return compareAdapters(options).exitCode;
}
if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
  if (!isMainThread && workerData?.adapterReport) {
    try { parentPort.postMessage(main(workerData.args)); } catch (error) { console.error(error.message); parentPort.postMessage(2); }
  } else {
    // A worker keeps the watchdog independent of synchronous image encoding or
    // filesystem writes. The full CLI, including final artifacts, is bounded.
    const worker = new Worker(new URL(import.meta.url), { workerData: { adapterReport: true, args: process.argv.slice(2) } });
    const stop = message => { console.error(message); void worker.terminate(); process.exit(124); };
    const deadline = setTimeout(() => stop('adapter report exceeded 295-second process deadline'), 295000);
    const memory = setInterval(() => { if (process.memoryUsage().rss >= reportLimits.rssBytes) stop('adapter report exceeded RSS limit'); }, 50);
    worker.on('message', code => { process.exitCode = code; });
    worker.on('error', error => { console.error(error.message); process.exitCode = 2; });
    worker.on('exit', code => { clearTimeout(deadline); clearInterval(memory); if (code && !process.exitCode) process.exitCode = 2; });
  }
}
