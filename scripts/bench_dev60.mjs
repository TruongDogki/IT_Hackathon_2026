#!/usr/bin/env node
import fs from 'node:fs'
import path from 'node:path'
import { execFile } from 'node:child_process'
import { promisify } from 'node:util'

const execFileAsync = promisify(execFile)

// 30 uniformly stratified samples across 000000..000999 (unbiased)
const UNIFORM_30 = Array.from({ length: 30 }, (_, i) => i * 33)
// 15 hardest V4+-wins samples from 1000-sample benchmark
const V4_WINS_15 = [696, 131, 450, 829, 791, 854, 480, 185, 223, 548, 535, 360, 580, 393, 27]
// 15 hardest HFPR-wins / demo samples
const HFPR_WINS_15 = [479, 156, 147, 217, 313, 499, 40, 243, 48, 588, 9, 42, 3, 15, 28]

const ALL_IDS = [...new Set([...UNIFORM_30, ...V4_WINS_15, ...HFPR_WINS_15])]
const SAMPLES = [
  ...ALL_IDS.map(id => ({
    label: `set_${String(id).padStart(6, '0')}`,
    file: path.join('data', 'train', `set_${String(id).padStart(6, '0')}.json`),
    group: UNIFORM_30.includes(id) ? 'uniform' : (V4_WINS_15.includes(id) ? 'v4_hard' : 'hfpr_hard'),
    isUniform: UNIFORM_30.includes(id),
    isV4Hard: V4_WINS_15.includes(id),
    isHfprHard: HFPR_WINS_15.includes(id),
  })),
  {
    label: 'sample_circle',
    file: path.join('data', 'sample.json'),
    group: 'circle',
    isUniform: false, isV4Hard: false, isHfprHard: false,
  }
]

async function runOne(exe, sample, seconds, mode, seed) {
  const { stdout, stderr } = await execFileAsync(exe, ['solve', sample.file, '-', String(seconds), mode, String(seed)], {
    maxBuffer: 64 * 1024 * 1024,
    timeout: Math.max(15000, seconds * 1000 + 25000),
  })
  const lines = stderr.trim().split(/\r?\n/).filter(Boolean)
  const rep = JSON.parse(lines[lines.length - 1])
  // Verify output via independent C++ check
  const tmpFile = path.join(process.env.TEMP || '.', `dev60_${mode}_${sample.label}_${process.pid}.json`)
  fs.writeFileSync(tmpFile, stdout, 'utf8')
  let valid = false
  try {
    const chk = await execFileAsync(exe, ['check', sample.file, tmpFile], { maxBuffer: 16 * 1024 * 1024 })
    const cobj = JSON.parse(chk.stdout.trim())
    valid = (cobj.n === rep.n)
  } catch {
    valid = false
  } finally {
    try { fs.unlinkSync(tmpFile) } catch {}
  }
  return { ...sample, ...rep, valid }
}

async function runMode(exe, mode, seconds, threads, seed) {
  const results = new Array(SAMPLES.length)
  let next = 0
  async function worker() {
    while (true) {
      const i = next++
      if (i >= SAMPLES.length) break
      try {
        results[i] = await runOne(exe, SAMPLES[i], seconds, mode, seed)
      } catch (e) {
        results[i] = { ...SAMPLES[i], n: 0, wa: 9e6, utilization: 0, found: 0, seconds: 0, method: 'ERR:' + e.message, valid: false }
      }
    }
  }
  await Promise.all(Array.from({ length: Math.min(threads, SAMPLES.length) }, () => worker()))

  const summarize = (name, arr) => {
    const valid = arr.filter(x => x.valid).length
    const totalN = arr.reduce((s, x) => s + x.n, 0)
    const totalWA = arr.reduce((s, x) => s + x.wa, 0)
    const avgUtil = arr.reduce((s, x) => s + x.utilization, 0) / Math.max(1, arr.length) * 100
    const avgFound = arr.reduce((s, x) => s + x.found, 0) / Math.max(1, arr.length)
    const avgWall = arr.reduce((s, x) => s + x.seconds, 0) / Math.max(1, arr.length)
    return { name, count: arr.length, valid, totalN, totalWA, avgUtil, avgFound, avgWall }
  }

  const poly = results.filter(x => x.group !== 'circle')
  const unif = results.filter(x => x.isUniform)
  const v4h = results.filter(x => x.isV4Hard)
  const hfh = results.filter(x => x.isHfprHard)
  const circ = results.find(x => x.group === 'circle')

  console.log(`\n=== MODE: ${mode} (${seconds}s, seed=${seed}, threads=${threads}) ===`)
  for (const s of [summarize('ALL_60_POLY', poly), summarize('UNIFORM_30', unif), summarize('V4_HARD_15', v4h), summarize('HFPR_HARD_15', hfh)]) {
    console.log(
      `${s.name.padEnd(13)} | valid=${s.valid}/${s.count} | sets=${String(s.totalN).padStart(4)} | util=${s.avgUtil.toFixed(2)}% | WA=${Math.round(s.totalWA).toLocaleString('en-US').padStart(11)} | found=${s.avgFound.toFixed(2)}s | wall=${s.avgWall.toFixed(2)}s`
    )
  }
  if (circ) {
    console.log(`SAMPLE_CIRCLE | valid=${circ.valid} | sets=${circ.n} | util=${(circ.utilization * 100).toFixed(2)}% | method=${circ.method} | found=${circ.found.toFixed(2)}s`)
  }
  return results
}

async function main() {
  const modes = (process.argv[2] || 'v5,hfpr,v4plus').split(',')
  const seconds = Number(process.argv[3] || 5)
  const threads = Number(process.argv[4] || 8)
  const seed = Number(process.argv[5] || 1)
  const outJson = process.argv[6] || ''
  const exe = path.join('FabricLab-V4-Plus', 'fabric_lab.exe')

  const all = {}
  for (const m of modes) {
    all[m] = await runMode(exe, m, seconds, threads, seed)
  }
  if (modes.length >= 2) {
    const a = all[modes[0]], b = all[modes[1]]
    let wA = 0, t = 0, wB = 0
    const diffs = []
    for (let i = 0; i < SAMPLES.length; i++) {
      if (a[i].n > b[i].n) wA++
      else if (a[i].n < b[i].n) wB++
      else t++
      if (a[i].n !== b[i].n) diffs.push(`${SAMPLES[i].label}:${a[i].n}(${a[i].method}) vs ${b[i].n}(${b[i].method}) [${a[i].n - b[i].n > 0 ? '+' : ''}${a[i].n - b[i].n}]`)
    }
    console.log(`\nHEAD-TO-HEAD ${modes[0]} vs ${modes[1]}: ${wA}W / ${t}T / ${wB}L`)
    console.log('Diffs:', diffs.join(' | '))
  }
  if (outJson) {
    fs.mkdirSync(path.dirname(outJson), { recursive: true })
    fs.writeFileSync(outJson, JSON.stringify(all, null, 2), 'utf8')
  }
}

main().catch(e => { console.error(e); process.exitCode = 1 })
