import fs from 'node:fs';
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
const { inspect, read } = require('../FabricLab-V4-Plus/cli.cjs');

const SOLVER_BIN = path.join('bin', 'hfpr_solver.exe');
const SAMPLES_DIR = path.join('FabricLab-V4-Plus', 'samples');
const OUT_DIR = path.join('outputs', 'hfpr_bench');
fs.mkdirSync(OUT_DIR, { recursive: true });

const timeSec = Number(process.argv[2] || 5);
const ids = process.argv.slice(3);
const targetIds = ids.length ? ids : ['000009', '000003', '000000', '000015', '000042'];

// Load FabricLab-V4-Plus reference results (5s V4 and V4+) for side-by-side comparison
const refMap = new Map();
const refFile = path.resolve('FabricLab-V4-Plus/results/benchmark.csv');
if (fs.existsSync(refFile)) {
  const lines = fs.readFileSync(refFile, 'utf8').split(/\r?\n/).slice(1);
  for (const line of lines) {
    if (!line.trim()) continue;
    const [test, mode, , , sets, utilPct, waste] = line.split(',');
    const id = (test || '').replace(/^set_/, '').replace(/\.json$/, '');
    if (!refMap.has(id)) refMap.set(id, {});
    refMap.get(id)[mode] = { n: Number(sets), utilization: Number(utilPct) / 100, wa: Number(waste) };
  }
}

// 1. Edge-case tests (circles + polygons + tight fabric)
console.log('=== 1. Running Edge-Case & Circle Verification Tests ===');
const edgeCases = [
  {
    name: 'poly_plus_circle',
    data: { L: 30, W: 20, pieces: [
      { id: 's', quantity: 1, vertices: [[0,0],[10,0],[10,10],[0,10]] },
      { id: 'c', quantity: 1, radius: 2 }
    ]}
  },
  {
    name: 'circle_only',
    data: { L: 20, W: 20, pieces: [
      { id: 'circle', quantity: 2, radius: 3 }
    ]}
  },
  {
    name: 'impossible_oversized',
    data: { L: 10, W: 10, pieces: [
      { id: 'big', quantity: 1, vertices: [[0,0],[20,0],[20,20],[0,20]] }
    ]}
  }
];

for (const tc of edgeCases) {
  const inF = path.join(OUT_DIR, `edge_${tc.name}_in.json`);
  const outF = path.join(OUT_DIR, `edge_${tc.name}_out.json`);
  fs.writeFileSync(inF, JSON.stringify(tc.data));
  const raw = execFileSync(SOLVER_BIN, [inF, outF, '0.5'], { encoding: 'utf8' }).trim();
  const res = JSON.parse(raw);
  const sol = read(outF);
  const checked = inspect(tc.data, sol);
  if (checked.n !== res.n) throw new Error(`Mismatch on ${tc.name}: solver=${res.n}, checker=${checked.n}`);
  if (tc.name !== 'impossible_oversized' && checked.n < 1) throw new Error(`Expected n>=1 on ${tc.name}`);
  if (tc.name === 'impossible_oversized' && checked.n !== 0) throw new Error(`Expected n=0 on ${tc.name}`);
  console.log(`  PASS ${tc.name}: n=${checked.n}, util=${(checked.utilization*100).toFixed(2)}% (FabricLab-V4-Plus checker OK)`);
}

// 2. Benchmark on the 5 official sample sets
console.log(`\n=== 2. Benchmarking HFPR (${timeSec}s) vs FabricLab-V4-Plus (5s ref) ===`);
console.log('ID     | Upper | HFPR n (util%)    | V4 (5s)        | V4+ (5s)       | Time(s) | Checker');
console.log('-------|-------|-------------------|----------------|----------------|---------|--------');

let totalWA_hfpr = 0, totalWA_v4 = 0, totalWA_v4p = 0;

for (const id of targetIds) {
  const inF = path.join(SAMPLES_DIR, `set_${id}.json`);
  const outF = path.join(OUT_DIR, `sol_${id}.json`);
  const svgF = path.join(OUT_DIR, `sol_${id}.svg`);
  const input = read(inF);

  const t0 = performance.now();
  const raw = execFileSync(SOLVER_BIN, [inF, outF, String(timeSec), '--svg', svgF], { encoding: 'utf8' }).trim();
  const wallSec = (performance.now() - t0) / 1000;
  const res = JSON.parse(raw);
  const sol = read(outF);
  const checked = inspect(input, sol);

  if (checked.n !== res.n) {
    throw new Error(`Checker mismatch on ${id}: solver=${res.n}, checker=${checked.n}`);
  }
  totalWA_hfpr += checked.wa;

  const ref = refMap.get(id) || {};
  const v4n = ref.v4 ? `${ref.v4.n} (${(ref.v4.utilization*100).toFixed(1)}%)` : '-';
  const v4pn = ref.v4plus ? `${ref.v4plus.n} (${(ref.v4plus.utilization*100).toFixed(1)}%)` : '-';
  if (ref.v4) totalWA_v4 += ref.v4.wa;
  if (ref.v4plus) totalWA_v4p += ref.v4plus.wa;

  console.log(
    `${id} | ${String(res.upper).padStart(5)} | ` +
    `${String(checked.n).padStart(2)} (${(checked.utilization*100).toFixed(2).padStart(5)}%)      | ` +
    `${v4n.padEnd(14)} | ${v4pn.padEnd(14)} | ` +
    `${wallSec.toFixed(2).padStart(7)} | PASS`
  );
  console.log(`       -> stats: ${JSON.stringify(res.stats)}`);
}

console.log('--------------------------------------------------------------------------------------');
console.log(`Total WA (mm^2): HFPR = ${totalWA_hfpr.toFixed(1)} | V4(5s) = ${totalWA_v4.toFixed(1)} | V4+(5s) = ${totalWA_v4p.toFixed(1)}`);
