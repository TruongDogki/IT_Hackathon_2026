// HFPR (Hierarchical Frontier-Eviction, Progressive Rollback & Rearrange)
// Directly implements the 4-phase algorithm from Proposal.md inside FabricLab-V3.
function createHFPR(d, types, api, deadline, initialSeed = 1) {
  const { orientations, variants, output, check } = api
  const pitch = 2, pad = 0.501, gap = 1.001
  const rows = Math.ceil(d.W / pitch) + 3
  const expired = () => performance.now() >= deadline
  let rngState = (initialSeed >>> 0) || 1
  const rand = () => ((rngState = (Math.imul(1664525, rngState) + 1013904223) >>> 0) / 4294967296)

  const setArea = types.reduce((s, t) => s + t.area * t.quantity, 0)
  const totalQty = types.reduce((s, t) => s + t.quantity, 0)
  const upper = Math.min(Math.floor(d.L * d.W / setArea), Math.floor(10000 / totalQty))

  // Effective area upper bound accounting for 1 mm cut-gap perimeter dilation
  function polyPerim(t) {
    if (t.radius) return 2 * Math.PI * t.radius
    let p = 0
    for (let i = 0; i < t.vertices.length; i++) {
      const a = t.vertices[i], b = t.vertices[(i + 1) % t.vertices.length]
      p += Math.hypot(b[0] - a[0], b[1] - a[1])
    }
    return p
  }
  const effAreaByType = types.map(t => t.area + 0.5 * polyPerim(t) + Math.PI * 0.25)
  const setEffArea = types.reduce((s, t, i) => s + effAreaByType[i] * t.quantity, 0)
  const effUpper = Math.min(upper, Math.max(1, Math.floor(d.L * d.W / setEffArea)))

  const stats = {
    hfpr: true,
    beam: 0,
    seeded: 0,
    evictions: 0,
    rearrange: 0,
    upwardProbes: 0,
    upwardGains: 0,
    pairs: 0,
    pairUses: 0,
    uphill: 0,
    compacted: 0,
    restarts: 0,
    hits: 0,
    misses: 0,
    insertions: 0,
    rounds: 0,
    accepted: 0,
    missing: {},
    arms: ['Mép phải', 'Cụm gần nhau', 'Mảnh nhỏ', 'Vật cản'].map(name => ({ name, count: 0, reward: 0 }))
  }

  // Match app.js views(t) slot indexing 1-to-1 so step-by-step playback & pair view work seamlessly!
  const allViewsByType = new Map()
  const baseViewsByType = new Map()
  const extViewsByType = new Map()
  const diagViewsByType = new Map()
  const fineViewsByType = new Map()

  for (const t of types) {
    if (t.radius) {
      allViewsByType.set(t, t.variants)
      baseViewsByType.set(t, t.variants)
      extViewsByType.set(t, t.variants)
      diagViewsByType.set(t, t.variants)
      fineViewsByType.set(t, t.variants)
      continue
    }
    const ext = orientations(t) // cardinals + longest-edge + ±2°
    const extras = variants(t, [-0.5, 0.5, -0.1, 0.1, -3, 3, -6, 6, -9, 9].flatMap(delta =>
      t.variants.map(v => v.angle + delta * Math.PI / 180)
    ))
    const full = ext.concat(extras)
    allViewsByType.set(t, full)
    baseViewsByType.set(t, t.variants)
    // Compact extended set (cardinals + longest-edge only, without ±2° unless needed)
    const noTiltExt = ext.slice(0, Math.min(8, ext.length))
    extViewsByType.set(t, noTiltExt)
    // Fine set (cardinals + longest-edge + ±2° + ±0.5°)
    fineViewsByType.set(t, ext.concat(extras.slice(0, 8)))
    // Diagonal set (cardinals + ±3°, ±6°, ±9° around 0° and 180°)
    const diagList = t.variants.slice()
    // In extras: indices 0..15 are ±0.5, ±0.1; indices 16..39 are ±3, ±6, ±9 (4 variants each)
    for (let g = 0; g < 6; g++) {
      const base = 16 + g * 4
      diagList.push(extras[base], extras[base + 2]) // 0°+delta and 180°+delta
    }
    diagViewsByType.set(t, diagList)
  }

  function slotOf(t, v) {
    const list = allViewsByType.get(t)
    const idx = list.indexOf(v)
    return idx >= 0 ? idx : 0
  }

  // Major types covering ~90% of set area (Pareto dominant panels)
  const majorSet = new Set()
  let cov = 0
  const byWeighted = types.slice().sort((a, b) => b.quantity * b.area - a.quantity * a.area)
  for (const t of byWeighted) {
    if (cov < 0.90 * setArea || Math.max(t.variants[0].w, t.variants[0].h) > 0.55 * d.W) majorSet.add(t)
    cov += t.quantity * t.area
  }
  if (byWeighted.length) majorSet.add(byWeighted[0])

  // Conservative multi-interval horizontal slabs (preserving concave bays!)
  function shape(t, v) {
    if (v.hfprSlices) { stats.hits++; return v.hfprSlices }
    stats.misses++
    const c = Math.cos(v.angle), s = Math.sin(v.angle)
    const points = t.vertices ? t.vertices.map(([x, y]) => [c * x - s * y - v.minx, s * x + c * y - v.miny]) : null
    const bands = [], left = [], right = []
    for (let j = -1; j * pitch < v.h + pad; j++) {
      const lo = j * pitch - pad, hi = (j + 1) * pitch + pad, mid = (lo + hi) * 0.5
      const spans = [], cross = []
      if (t.radius) {
        const r = t.radius, dy = Math.max(0, lo - r, r - hi)
        if (dy <= r + 1e-12) {
          const dx = Math.sqrt(Math.max(0, r * r - dy * dy))
          spans.push([r - dx, r + dx])
        }
      } else {
        for (let i = 0; i < points.length; i++) {
          let [x, y] = points[i], [u, w] = points[(i + 1) % points.length]
          if (y > w) { [x, u] = [u, x]; [y, w] = [w, y] }
          if (y > hi || w < lo) continue
          const at = h => x + (u - x) * (h - y) / (w - y)
          if (y <= mid && w > mid) cross.push(at(mid))
          const a = y === w ? x : at(Math.max(y, lo))
          const b = y === w ? u : at(Math.min(w, hi))
          spans.push([Math.min(a, b), Math.max(a, b)])
        }
        cross.sort((a, b) => a - b)
        for (let i = 1; i < cross.length; i += 2) spans.push([cross[i - 1], cross[i]])
      }
      if (!spans.length) {
        bands.push([]); left.push(Infinity); right.push(-Infinity)
        continue
      }
      spans.sort((a, b) => a[0] - b[0])
      const band = []
      for (const [a, b] of spans) {
        if (!band.length || a > band[band.length - 1] + 1e-8) band.push(a, b)
        else band[band.length - 1] = Math.max(band[band.length - 1], b)
      }
      bands.push(band); left.push(band[0]); right.push(band[band.length - 1])
    }
    const order = []
    for (let j = 0; j < bands.length; j++) if (bands[j].length) order.push(j)
    order.sort((a, b) => (right[b] - left[b]) - (right[a] - left[a]))
    const widest = order.length ? order[0] : 0
    let maxBandW = 0
    if (order.length) {
      const b0 = bands[widest]
      for (let z = 0; z < b0.length; z += 2) maxBandW = Math.max(maxBandW, b0[z + 1] - b0[z])
    }
    return v.hfprSlices = {
      bands,
      left: Float64Array.from(left),
      right: Float64Array.from(right),
      order,
      widest,
      maxBandW
    }
  }

  // Lazy cache of tight interlocking same-type pairs
  const pairCache = new Map()
  function getPairs(t, useDiag) {
    if (t.radius || !majorSet.has(t)) return []
    const key = t.id + (useDiag ? ':d' : ':b')
    if (pairCache.has(key)) return pairCache.get(key)
    const vars = useDiag ? diagViewsByType.get(t) : baseViewsByType.get(t)
    const cands = []
    for (const va of vars) {
      if (expired() || va.h > d.W || va.w > d.L) continue
      const A = shape(t, va)
      for (const vb of vars) {
        if (expired() || vb.h > d.W || vb.w > d.L) continue
        if (useDiag) {
          const ad = Math.abs(va.angle - vb.angle) % Math.PI
          if (ad > 0.065 && Math.PI - ad > 0.065) continue
        }
        const B = shape(t, vb)
        let best = null
        const maxShift = Math.floor(Math.min(va.h, vb.h) / pitch * 0.65)
        const step = Math.max(1, Math.floor(maxShift / 10))
        for (let dy = -maxShift; dy <= maxShift; dy += step) {
          let dx = 0
          const end = Math.min(A.left.length, B.left.length + dy)
          for (let i = Math.max(0, dy); i < end; i++) {
            if (A.bands[i].length && B.bands[i - dy].length) {
              dx = Math.max(dx, A.right[i] + gap - B.left[i - dy])
            }
          }
          const offRowA = Math.max(0, -dy), offRowB = Math.max(0, dy)
          const w = Math.max(va.w, dx + vb.w)
          const h = Math.max(offRowA * pitch + va.h, offRowB * pitch + vb.h)
          if (w > d.L || h > d.W) continue
          const loss = w * h
          if (!best || loss < best.loss) best = { va, vb, dx, offRowA, offRowB, w, h, loss }
        }
        if (best) cands.push(best)
      }
    }
    cands.sort((a, b) => a.loss - b.loss)
    const out = []
    for (const p of cands) {
      if (out.length >= 4) break
      if (out.some(e => Math.abs(e.w - p.w) < 6 && Math.abs(e.h - p.h) < 6)) continue
      const A = shape(t, p.va), B = shape(t, p.vb)
      const sz = Math.max(p.offRowA + A.left.length, p.offRowB + B.left.length)
      const left = new Float64Array(sz).fill(Infinity)
      const right = new Float64Array(sz).fill(-Infinity)
      const nonEmpty = new Uint8Array(sz)
      for (let j = 0; j < A.left.length; j++) {
        if (!A.bands[j].length) continue
        const r = p.offRowA + j
        left[r] = Math.min(left[r], A.left[j])
        right[r] = Math.max(right[r], A.right[j])
        nonEmpty[r] = 1
      }
      for (let j = 0; j < B.left.length; j++) {
        if (!B.bands[j].length) continue
        const r = p.offRowB + j
        left[r] = Math.min(left[r], p.dx + B.left[j])
        right[r] = Math.max(right[r], p.dx + B.right[j])
        nonEmpty[r] = 1
      }
      out.push({ ...p, left, right, nonEmpty })
    }
    stats.pairs += out.length
    pairCache.set(key, out)
    return out
  }

  // ======================== Dynamic Live Fabric State ========================

  function createState() {
    const grid = Array.from({ length: rows }, () => [])
    const widths = new Float64Array(rows).fill(d.L)
    const items = []
    const counts = new Map(types.map(t => [t, 0]))
    let nextUid = 1
    let activeMaxX = 0

    function recomputeWidth(r) {
      const line = grid[r]
      if (!line.length) { widths[r] = d.L; return }
      let free = line[0].lo - gap, cur = line[0].hi
      for (let i = 1; i < line.length; i++) {
        if (line[i].lo > cur) free = Math.max(free, line[i].lo - cur - 2 * gap)
        if (line[i].hi > cur) cur = line[i].hi
      }
      widths[r] = Math.max(0, free, d.L - cur - gap)
    }

    function add(t, v, x, row, meta = {}) {
      const uid = nextUid++
      const sl = shape(t, v)
      const bands = sl.bands
      for (let j = 0; j < bands.length; j++) {
        const band = bands[j]
        if (!band.length) continue
        const r = row + j
        if (r < 0 || r >= rows) continue
        const line = grid[r]
        for (let z = 0; z < band.length; z += 2) {
          const lo = band[z] + x, hi = band[z + 1] + x
          let pos = line.length
          while (pos && line[pos - 1].lo > lo) pos--
          line.splice(pos, 0, { lo, hi, uid })
        }
        recomputeWidth(r)
      }
      const item = {
        uid, t, v, x, row, y: row * pitch,
        hole: !!meta.hole,
        pair: meta.pair || 0,
        choices: meta.choices || [],
        regret: meta.regret || 0
      }
      items.push(item)
      counts.set(t, (counts.get(t) || 0) + 1)
      if (x + v.w > activeMaxX) activeMaxX = x + v.w
      stats.insertions++
      return item
    }

    function removeAt(idx) {
      const it = items[idx]
      const ns = shape(it.t, it.v).bands.length
      const r0 = Math.max(0, it.row), r1 = Math.min(rows - 1, it.row + ns - 1)
      for (let r = r0; r <= r1; r++) {
        const line = grid[r]
        let w = 0
        for (let i = 0; i < line.length; i++) {
          if (line[i].uid !== it.uid) line[w++] = line[i]
        }
        if (w !== line.length) {
          line.length = w
          recomputeWidth(r)
        }
      }
      counts.set(it.t, counts.get(it.t) - 1)
      items[idx] = items[items.length - 1]
      items.pop()
    }

    function removeByUid(uid) {
      for (let i = items.length - 1; i >= 0; i--) {
        if (items[i].uid === uid) { removeAt(i); return true }
      }
      return false
    }

    function recomputeMaxX() {
      let mx = 0
      for (let i = 0; i < items.length; i++) {
        const end = items[i].x + items[i].v.w
        if (end > mx) mx = end
      }
      activeMaxX = mx
      return mx
    }

    function clone() {
      const st = createState()
      for (const it of items) {
        st.add(it.t, it.v, it.x, it.row, { hole: it.hole, pair: it.pair, choices: it.choices, regret: it.regret })
      }
      st.recomputeMaxX()
      return st
    }

    function findMinXAtRow(sl, row, startX, maxAllowedX) {
      if (row + sl.widest >= rows) return { x: Infinity, nextX: startX }
      if (widths[row + sl.widest] < sl.maxBandW - 1e-8) return { x: Infinity, nextX: startX }
      let x = startX, j = 0
      const order = sl.order, bands = sl.bands, m = order.length
      while (x <= maxAllowedX && j < m) {
        const s = order[j], line = grid[row + s]
        if (!line.length) { j++; continue }
        const band = bands[s]
        let jump = x
        for (let z = 0; z < band.length; z += 2) {
          const left = band[z], right = band[z + 1]
          let lo = 0, hi = line.length
          while (lo < hi) {
            const mid = (lo + hi) >> 1
            if (line[mid].hi + gap <= x + left + 1e-8) lo = mid + 1
            else hi = mid
          }
          if (lo < line.length && line[lo].lo < x + right + gap - 1e-8) {
            const cand = line[lo].hi + gap - left
            if (cand > jump) jump = cand
          }
        }
        if (jump > x + 1e-9) { x = jump; j = 0 }
        else j++
      }
      return { x: (j === m && x <= maxAllowedX) ? x : Infinity, nextX: x }
    }

    function probe(t, varList, stride, capX, costMode = 0, hintsMap = null) {
      let best = null, secondCost = Infinity
      const choices = []
      const fullList = allViewsByType.get(t)
      for (const v of varList) {
        if (v.w > capX || v.h > d.W) continue
        const sl = shape(t, v)
        let hints = hintsMap ? hintsMap.get(v) : null
        if (hintsMap && !hints) { hints = new Float64Array(rows); hintsMap.set(v, hints) }
        const maxRow = Math.floor((d.W - v.h) / pitch)
        let localBestX = Infinity, localRec = null

        for (let row = 0; row <= maxRow; row += stride) {
          if ((row & 31) === 0 && expired()) return null
          let maxAllowed = Math.min(capX - v.w, localBestX)
          if (best && costMode === 0) maxAllowed = Math.min(maxAllowed, best.cost - v.w)
          else if (best && costMode === 1) maxAllowed = Math.min(maxAllowed, best.cost)
          if (maxAllowed < 0) continue

          const startX = hints ? hints[row] : 0
          if (startX > maxAllowed) continue

          const { x, nextX } = findMinXAtRow(sl, row, startX, maxAllowed)
          if (hints && nextX > hints[row]) hints[row] = nextX
          if (!Number.isFinite(x)) continue

          const y = row * pitch
          const cost = costMode === 1 ? (x + 1e-4 * y) : (x + v.w + 1e-4 * y)
          if (x < localBestX) localBestX = x
          localRec = { x, y, cost }

          if (!best || cost < best.cost) {
            if (best && Math.abs(best.row - row) * pitch > v.h * 0.4) secondCost = Math.min(secondCost, best.cost)
            best = { t, v, x, row, y, cost, choices }
          } else if (Math.abs(row - best.row) * pitch > v.h * 0.4) {
            secondCost = Math.min(secondCost, cost)
          }
          if (x === 0 && costMode === 1) break
        }
        const slot = fullList.indexOf(v)
        if (slot >= 0) choices[slot] = localRec
      }
      if (best) best.regret = Number.isFinite(secondCost) ? (secondCost - best.cost) : d.L
      return best
    }

    function getSkyline() {
      const edge = new Float64Array(rows).fill(-gap)
      for (let r = 0; r < rows; r++) {
        const line = grid[r]
        if (line.length) edge[r] = line[line.length - 1].hi
      }
      return edge
    }

    return {
      grid, widths, items, counts,
      get activeMaxX() { return activeMaxX },
      set activeMaxX(v) { activeMaxX = v },
      add, removeAt, removeByUid, recomputeMaxX, clone, probe, getSkyline
    }
  }

  // Skyline placement with smoothness/contact/waste scoring (for Phase 1 seeding & major paired layers)
  let nextPairId = 1
  function placeOnSkyline(st, edge, t, remCopies, varList, usePairs, useDiag, stride, skyBias) {
    function evalSky(left, right, nonEmpty, w, h) {
      if (w > d.L || h > d.W) return null
      const maxRow = Math.floor((d.W - h) / pitch), ns = left.length
      let best = null
      for (let row = 0; row <= maxRow; row += stride) {
        if (row + ns > rows) break
        let x = 0, sum = 0, cnt = 0
        for (let s = 0; s < ns; s++) {
          if (nonEmpty && !nonEmpty[s]) continue
          const e = edge[row + s]
          const req = e + gap - left[s]
          if (req > x) x = req
          if (e > 0) sum += e
          cnt++
        }
        if (x + w > d.L) continue
        const avg = cnt ? sum / cnt : 0
        const rough = x + w + skyBias * (x - avg)
        let waste = 0, contact = 0
        for (let s = 0; s < ns; s++) {
          if (nonEmpty && !nonEmpty[s]) continue
          const sp = x + left[s] - edge[row + s] - gap
          if (sp < 3) contact++
          if (sp > 0) waste += sp * (sp < 20 ? 1.4 : 1)
        }
        const cost = rough + (cnt ? (1.1 * waste - 12 * contact) / cnt : 0) + 1e-4 * row
        if (!best || cost < best.cost) best = { x, row, cost }
      }
      return best
    }

    if (usePairs && remCopies >= 2) {
      const plist = getPairs(t, useDiag)
      let bestP = null, bestMove = null
      for (const p of plist) {
        const mv = evalSky(p.left, p.right, p.nonEmpty, p.w, p.h)
        if (mv && (!bestMove || mv.cost < bestMove.cost)) { bestMove = mv; bestP = p }
      }
      if (bestP) {
        for (let s = 0; s < bestP.right.length; s++) {
          if (bestP.nonEmpty[s]) edge[bestMove.row + s] = Math.max(edge[bestMove.row + s], bestMove.x + bestP.right[s])
        }
        const pid = nextPairId++
        st.add(t, bestP.va, bestMove.x, bestMove.row + bestP.offRowA, { pair: pid })
        st.add(t, bestP.vb, bestMove.x + bestP.dx, bestMove.row + bestP.offRowB, { pair: pid })
        stats.pairUses++
        return true
      }
    }

    let bestV = null, bestMove = null
    for (const v of varList) {
      const sl = shape(t, v)
      const mv = evalSky(sl.left, sl.right, null, v.w, v.h)
      if (mv && (!bestMove || mv.cost < bestMove.cost)) { bestMove = mv; bestV = v }
    }
    if (!bestV) return false
    const sl = shape(t, bestV)
    for (let s = 0; s < sl.right.length; s++) {
      if (sl.bands[s].length) edge[bestMove.row + s] = Math.max(edge[bestMove.row + s], bestMove.x + sl.right[s])
    }
    st.add(t, bestV, bestMove.x, bestMove.row, { hole: false })
    return true
  }

  // Synchronized Frontier Eviction across hierarchy[0 .. stageIdx] down to newTargetN sets
  function evictFrontier(st, hierarchy, stageIdx, newTargetN) {
    stats.evictions++
    let minEvictedX = d.L
    for (let h = 0; h <= stageIdx; h++) {
      const t = hierarchy[h]
      const needRemove = (st.counts.get(t) || 0) - newTargetN * t.quantity
      if (needRemove <= 0) continue
      const cands = []
      for (const it of st.items) {
        if (it.t === t) cands.push({ right: it.x + it.v.w, x: it.x, uid: it.uid })
      }
      cands.sort((a, b) => b.right - a.right)
      for (let i = 0; i < needRemove && i < cands.length; i++) {
        if (cands[i].x < minEvictedX) minEvictedX = cands[i].x
        st.removeByUid(cands[i].uid)
      }
    }
    st.recomputeMaxX()
    return minEvictedX
  }

  // Phase 3 Rearrange: Frontier Compaction + Zero-copy Ruin-and-Recreate
  function rearrange(st, maxCompact, ruinPasses) {
    stats.rearrange++
    if (!st.items.length) return
    const tail = st.items.slice().sort((a, b) => (b.x + b.v.w) - (a.x + a.v.w)).slice(0, maxCompact).map(it => it.uid)
    for (const uid of tail) {
      if (expired()) break
      const orig = st.items.find(it => it.uid === uid)
      if (!orig) continue
      const origRight = orig.x + orig.v.w
      st.removeByUid(uid)
      const cand = st.probe(orig.t, extViewsByType.get(orig.t), 2, origRight - 0.05, 0)
      if (cand && cand.x + cand.v.w < origRight - 0.05) {
        st.add(orig.t, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices, regret: cand.regret })
        stats.compacted++
      } else {
        st.add(orig.t, orig.v, orig.x, orig.row, { hole: orig.hole, pair: orig.pair, choices: orig.choices })
      }
    }
    st.recomputeMaxX()

    for (let pass = 0; pass < ruinPasses && !expired(); pass++) {
      const beforeMaxX = st.activeMaxX
      const ruinN = Math.min(st.items.length, 4 + Math.floor(rand() * 5))
      const ranked = st.items.map(it => ({ it, k: it.x + it.v.w + rand() * 140 })).sort((a, b) => b.k - a.k)
      const saved = ranked.slice(0, ruinN).map(r => r.it)
      for (const it of saved) st.removeByUid(it.uid)
      const toPlace = saved.map(it => it.t).sort((a, b) => b.area - a.area)
      const addedUids = []
      let ok = true
      for (const t of toPlace) {
        if (expired()) { ok = false; break }
        const cand = st.probe(t, extViewsByType.get(t), 2, beforeMaxX, 0)
        if (!cand) { ok = false; break }
        const added = st.add(t, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
        addedUids.push(added.uid)
      }
      if (ok && st.recomputeMaxX() < beforeMaxX - 0.5) {
        stats.compacted += ruinN
      } else {
        for (const uid of addedUids) st.removeByUid(uid)
        for (const it of saved) st.add(it.t, it.v, it.x, it.row, { hole: it.hole, pair: it.pair, choices: it.choices })
        st.activeMaxX = beforeMaxX
      }
    }
  }

  // Phase 3 Upward Re-Insertion Probe (n -> n + 1 across hierarchy[0 .. stageIdx])
  function tryUpwardProbe(st, hierarchy, stageIdx, costMode) {
    stats.upwardProbes++
    let addEff = 0, curArea = 0
    for (let h = 0; h <= stageIdx; h++) {
      const t = hierarchy[h], idx = types.indexOf(t)
      addEff += effAreaByType[idx] * t.quantity
      curArea += t.area * (st.counts.get(t) || 0)
    }
    if (curArea + addEff > d.L * d.W * 1.01) return null
    const trial = st.clone()
    for (let h = 0; h <= stageIdx; h++) {
      const t = hierarchy[h]
      for (let c = 0; c < t.quantity; c++) {
        if (expired()) return null
        let cand = trial.probe(t, extViewsByType.get(t), 2, d.L, costMode)
        if (!cand) cand = trial.probe(t, fineViewsByType.get(t), 1, d.L, costMode)
        if (!cand) return null
        trial.add(t, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
      }
    }
    trial.recomputeMaxX()
    stats.upwardGains++
    return trial
  }

  function buildHierarchy(rankMode, jitter) {
    const score = new Map()
    for (const t of types) {
      let base = t.area * t.quantity
      if (rankMode === 1) base = t.area
      else if (rankMode === 2) base = t.area * t.quantity * (1 + 0.35 * Math.max(t.variants[0].w, t.variants[0].h) / d.W)
      score.set(t, jitter ? base * (0.82 + rand() * 0.36) : base)
    }
    return types.slice().sort((a, b) => score.get(b) - score.get(a))
  }

  // Export placements + trace compatible with FabricLab-V3 output(), verify(), and app.js playback!
  function exportFromState(st, n) {
    if (n <= 0) return null
    const chosen = []
    for (const t of types) {
      const list = st.items.filter(it => it.t === t).sort((a, b) => a.x - b.x)
      const need = n * t.quantity
      if (list.length < need) return null
      for (let i = 0; i < need; i++) {
        const it = list[i]
        chosen.push({
          t, copy: i, x: it.x, y: it.y, row: it.row, v: it.v,
          pair: it.pair, hole: it.hole, choices: it.choices
        })
      }
    }
    const placements = output(chosen)
    if (!check(d, placements, n)) return null
    const trace = chosen.map(a => ({
      angle: a.v.angle * 180 / Math.PI,
      slot: slotOf(a.t, a.v),
      pair: a.pair,
      hole: a.hole,
      choices: a.choices || [],
      row: a.row,
      x: a.x
    }))
    return { placements, trace }
  }

  // Phase 4: Global ALNS-Rearrange + Regret-Ordered Fill to push n_best -> n_best + 1
  function tryGlobalExpand(st, missingInit, burstDeadline) {
    const burstExpired = () => expired() || performance.now() >= burstDeadline
    const energy = miss => 0.65 * miss.reduce((s, t) => s + t.area, 0) / setArea + 0.35 * miss.length / totalQty

    function fillMissing(work, todo, stride, useFine) {
      const rem = todo.slice().sort((a, b) => b.area - a.area)
      const still = [], failed = new Set(), hintsMap = new Map()
      while (rem.length) {
        if (burstExpired()) return null
        const cap = rem.length <= 6 ? 3 : 1
        let win = null, winPos = -1
        const tried = new Set()
        for (let j = 0; j < rem.length && tried.size < cap; j++) {
          const t = rem[j]
          if (failed.has(t) || tried.has(t)) continue
          tried.add(t)
          const cand = work.probe(t, useFine ? fineViewsByType.get(t) : extViewsByType.get(t), stride, d.L, 0, hintsMap)
          if (!cand) failed.add(t)
          else if (!win || cand.regret > win.regret) { win = cand; winPos = j }
        }
        if (!win) {
          if (!tried.size) { still.push(...rem); break }
          continue
        }
        rem.splice(winPos, 1)
        work.add(win.t, win.v, win.x, win.row, { hole: true, choices: win.choices, regret: win.regret })
      }
      return still
    }

    let work = st.clone()
    let workMiss = fillMissing(work, missingInit, 2, false)
    if (!workMiss) return { ok: false, st, missing: missingInit, energy: energy(missingInit) }
    if (!workMiss.length) return { ok: true, st: work, missing: [], energy: 0 }

    let champ = work.clone(), champMiss = workMiss.slice(), workE = energy(workMiss), champE = workE
    for (let iter = 0; iter < 12 && workMiss.length && !burstExpired(); iter++) {
      const ucb = a => a.count ? a.reward / a.count + Math.sqrt(2 * Math.log(stats.rounds + 2) / a.count) : Infinity
      const op = stats.arms.reduce((a, b) => ucb(a) >= ucb(b) ? a : b)
      const kind = stats.arms.indexOf(op)
      if (!work.items.length) break

      const pivot = work.items[Math.floor(rand() * work.items.length)]
      const focus = workMiss[0].variants[0]
      const tx = Math.max(0, d.L - focus.w - rand() * d.L * 0.35), ty = rand() * Math.max(0, d.W - focus.h)

      const ranked = work.items.map(it => {
        const dx = Math.max(0, tx - it.x - it.v.w, it.x - tx - focus.w)
        const dy = Math.max(0, ty - it.y - it.v.h, it.y - ty - focus.h)
        const k = kind === 0 ? d.L - it.x - it.v.w + rand() * 120
          : kind === 1 ? Math.hypot(it.x - pivot.x, it.y - pivot.y)
          : kind === 2 ? it.t.area * (0.1 + rand())
          : Math.hypot(dx, dy) + rand() * 15
        return { it, k }
      }).sort((a, b) => a.k - b.k)

      const trial = work.clone()
      const removeN = Math.min(trial.items.length, iter < 5 ? 3 + Math.floor(rand() * 5) : 7 + Math.floor(rand() * 7))
      const trialMiss = workMiss.slice()
      for (let r = 0; r < removeN; r++) {
        trialMiss.push(ranked[r].it.t)
        trial.removeByUid(ranked[r].it.uid)
      }
      const afterMiss = fillMissing(trial, trialMiss, iter % 2 ? 1 : 2, iter >= 5)
      if (!afterMiss) break

      const nextE = energy(afterMiss), temp = 0.15 * Math.pow(0.02, iter / 11)
      op.count++; stats.rounds++
      if (workE > 1e-9) op.reward += Math.max(0, 1 - nextE / workE)

      if (!afterMiss.length) {
        stats.accepted++
        trial.recomputeMaxX()
        return { ok: true, st: trial, missing: [], energy: 0 }
      }
      if (nextE <= workE || rand() < Math.exp((workE - nextE) / temp)) {
        if (nextE > workE) stats.uphill++
        stats.accepted++
        work = trial; workMiss = afterMiss; workE = nextE
        if (workE < champE) { champ = work.clone(); champMiss = workMiss.slice(); champE = workE }
      }
    }
    stats.missing = Object.fromEntries(types.map(t => [t.id, champMiss.filter(x => x === t).length]).filter(([, n]) => n))
    return { ok: false, st: champ, missing: champMiss, energy: champE }
  }

  // ======================== Main HFPR Orchestrator ========================

  function run(emit, startTime) {
    const elapsed = () => (performance.now() - startTime) / 1000
    let bestN = 0, bestPlacements = [], bestTrace = [], bestMethod = 'hfpr', bestState = null
    let attempt = 0, lastPing = 0

    function makeSnapshot(phase) {
      return {
        phase, method: bestMethod, stats: structuredClone(stats), trace: bestTrace,
        n: bestN, attempt, upper, elapsed: elapsed(), placements: bestPlacements,
        validated: true, utilization: bestN * setArea / (d.L * d.W)
      }
    }

    function tryCommit(st, n, methodName) {
      if (n <= bestN) return false
      const exp = exportFromState(st, n)
      if (!exp) return false
      bestN = n; bestPlacements = exp.placements; bestTrace = exp.trace; bestMethod = methodName
      bestState = st.clone()
      stats.missing = {}
      emit(makeSnapshot(bestN === 1 && methodName === 'hfpr_anchor' ? 'base' : 'gain'))
      return true
    }

    function maybePing() {
      const e = elapsed()
      if (e - lastPing > 0.25) {
        lastPing = e
        emit({ phase: 'search', stats: structuredClone(stats), attempt, n: bestN, elapsed: e })
      }
    }

    const configs = [
      { rankMode: 0, costMode: 0, seedMode: 0, usePairs: true,  useDiag: false, stride: 2, skyBias: 0.55, tag: 'hfpr' },
      { rankMode: 1, costMode: 0, seedMode: 0, usePairs: true,  useDiag: false, stride: 2, skyBias: 0.35, tag: 'hfpr' },
      { rankMode: 0, costMode: 0, seedMode: 1, usePairs: false, useDiag: false, stride: 2, skyBias: 0.80, tag: 'hfpr' },
      { rankMode: 0, costMode: 1, seedMode: 1, usePairs: false, useDiag: false, stride: 2, skyBias: 0.50, tag: 'hfpr' },
      { rankMode: 0, costMode: 0, seedMode: 0, usePairs: true,  useDiag: true,  stride: 2, skyBias: 1.20, tag: 'hfpr_diag' },
      { rankMode: 2, costMode: 0, seedMode: 0, usePairs: true,  useDiag: false, stride: 1, skyBias: 0.75, tag: 'hfpr' },
      { rankMode: 1, costMode: 1, seedMode: 0, usePairs: true,  useDiag: true,  stride: 2, skyBias: 0.45, tag: 'hfpr_diag' },
      { rankMode: 3, costMode: 0, seedMode: 0, usePairs: true,  useDiag: false, stride: 2, skyBias: 0.90, tag: 'hfpr' },
    ]

    let nearMem = [], nearTarget = 0
    for (let pass = 0; !expired() && bestN < upper; pass++) {
      const cfg = configs[pass % configs.length]
      const jitter = pass >= configs.length || cfg.rankMode === 3
      attempt++; stats.restarts++
      const hierarchy = buildHierarchy(cfg.rankMode, jitter)
      const K = hierarchy.length
      let initN = (pass === 0 || bestN < Math.floor(0.65 * effUpper))
        ? effUpper
        : Math.min(upper, bestN + 3)
      initN = Math.min(upper, Math.max(initN, bestN + 1))

      // ---- PHASE 1: Seed largest piece type P_1 ----
      let st = createState()
      const t0 = hierarchy[0], q0 = t0.quantity, target0 = initN * q0
      const fastVars = t => cfg.useDiag ? diagViewsByType.get(t) : baseViewsByType.get(t)
      let skyEdge = new Float64Array(rows).fill(-gap)

      if (cfg.seedMode === 0) {
        while ((st.counts.get(t0) || 0) < target0 && !expired()) {
          const rem = target0 - (st.counts.get(t0) || 0)
          if (!placeOnSkyline(st, skyEdge, t0, rem, fastVars(t0), cfg.usePairs, cfg.useDiag, cfg.stride, cfg.skyBias)) {
            const cand = st.probe(t0, extViewsByType.get(t0), 2, d.L, cfg.costMode)
            if (!cand) break
            st.add(t0, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
          }
        }
      } else {
        const hints0 = new Map()
        while ((st.counts.get(t0) || 0) < target0 && !expired()) {
          let cand = st.probe(t0, fastVars(t0), cfg.stride, d.L, cfg.costMode, hints0)
          if (!cand) cand = st.probe(t0, extViewsByType.get(t0), 2, d.L, cfg.costMode)
          if (!cand) break
          st.add(t0, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
        }
      }

      let curN = Math.floor((st.counts.get(t0) || 0) / q0)
      if ((st.counts.get(t0) || 0) > curN * q0) evictFrontier(st, hierarchy, 0, curN)
      stats.seeded = curN

      // ---- PHASE 1B: First-Set Anchor (Anytime validity: guarantee >= 1 complete set right after P_1) ----
      if (bestN === 0 && curN >= 1 && K > 1) {
        while (curN >= 1 && !expired()) {
          const anchor = st.clone()
          let ok = true
          for (let h = 1; h < K && ok; h++) {
            const ti = hierarchy[h]
            for (let c = 0; c < ti.quantity; c++) {
              let cand = anchor.probe(ti, baseViewsByType.get(ti), 2, d.L, 0)
              if (!cand) cand = anchor.probe(ti, extViewsByType.get(ti), 2, d.L, 0)
              if (!cand) { ok = false; break }
              anchor.add(ti, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
            }
          }
          if (ok) {
            const oneSet = anchor.clone()
            evictFrontier(oneSet, hierarchy, 0, 1)
            tryCommit(oneSet, 1, 'hfpr_anchor')
            break
          }
          curN--
          if (curN > 0) evictFrontier(st, hierarchy, 0, curN)
        }
      }

      // ---- PHASE 2 & 3: Stage-by-Stage Balancing (k = 2 .. K), Frontier Eviction, Rearrange & Upward Probe ----
      let completedAll = curN > 0
      for (let h = 1; h < K && completedAll; h++) {
        if (expired() || curN <= 0) { completedAll = false; break }
        const tk = hierarchy[h], qk = tk.quantity
        const vlist = fastVars(tk)
        let trySky = cfg.seedMode === 0 && majorSet.has(tk) && cfg.usePairs && getPairs(tk, cfg.useDiag).length > 0
        if (trySky) skyEdge = st.getSkyline()
        const hintsK = new Map()
        let stageEvicts = 0

        while ((st.counts.get(tk) || 0) < curN * qk && !expired()) {
          const rem = curN * qk - (st.counts.get(tk) || 0)
          let ok = false
          if (trySky && rem >= 2 && stageEvicts === 0) {
            ok = placeOnSkyline(st, skyEdge, tk, rem, vlist, true, cfg.useDiag, cfg.stride, cfg.skyBias)
            if (!ok) trySky = false
          }
          if (!ok) {
            trySky = false
            let cand = st.probe(tk, vlist, cfg.stride, d.L, cfg.costMode, hintsK)
            if (!cand) cand = st.probe(tk, extViewsByType.get(tk), 2, d.L, cfg.costMode)
            if (cand) {
              st.add(tk, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
              ok = true
            }
          }
          if (ok) continue

          // Out of space -> Synchronized Frontier Eviction across P_1 .. P_{k-1}
          const placedSets = Math.floor((st.counts.get(tk) || 0) / qk)
          const gapSets = curN - placedSets
          const drop = gapSets >= 6 ? Math.max(1, Math.floor(gapSets / 3)) : 1
          curN -= drop
          if (curN <= 0 || (bestN > 0 && curN < bestN)) { completedAll = false; break }
          const minEvictX = evictFrontier(st, hierarchy, h, curN)
          stageEvicts += drop
          trySky = false
          for (const [v, arr] of hintsK.entries()) {
            const clamp = Math.max(0, minEvictX - v.w - gap - 2)
            for (let r = 0; r < arr.length; r++) if (arr[r] > clamp) arr[r] = clamp
          }
        }

        if (!completedAll || (st.counts.get(tk) || 0) < curN * qk) { completedAll = false; break }

        // Phase 3: Post-stage Rearrange & Bounded Upward Re-Insertion Probe
        if ((majorSet.has(tk) || h === K - 1) && !expired()) {
          let beforeX = st.activeMaxX
          rearrange(st, h === K - 1 ? 8 : 5, h === K - 1 ? 2 : 1)
          const maxProbes = h === K - 1 ? 2 : 1
          for (let pr = 0; pr < maxProbes && curN < upper && !expired(); pr++) {
            if (pr > 0 && st.activeMaxX >= beforeX - 0.5) break
            const up = tryUpwardProbe(st, hierarchy, h, cfg.costMode)
            if (up) {
              st = up; curN++; beforeX = st.activeMaxX
            } else break
          }
        }
        maybePing()
      }

      if (completedAll && curN > bestN) {
        tryCommit(st, curN, cfg.tag)
      }
      maybePing()

      // ---- PHASE 4: Global ALNS-Rearrange + Upward Expansion (n_best -> n_best + 1) ----
      if (bestState && !expired() && bestN < upper) {
        const targetN = bestN + 1
        if (nearTarget !== targetN) { nearMem = []; nearTarget = targetN }
        const burstMs = pass < 2 ? 250 : 400
        const burstDeadline = Math.min(deadline, performance.now() + burstMs)
        let workSt, workMiss
        if (nearMem.length && pass % 2 === 1) {
          const pick = nearMem[Math.floor(rand() * nearMem.length)]
          workSt = pick.st; workMiss = pick.missing
        } else {
          workSt = bestState
          workMiss = hierarchy.flatMap(t => Array(t.quantity).fill(t))
        }
        const res = tryGlobalExpand(workSt, workMiss, burstDeadline)
        if (res.ok) {
          if (tryCommit(res.st, targetN, 'hfpr_expand')) {
            nearMem = []; nearTarget = bestN + 1
          }
        } else if (res.missing.length && res.energy < 0.85) {
          nearMem.push({ st: res.st, missing: res.missing, energy: res.energy })
          nearMem.sort((a, b) => a.energy - b.energy)
          if (nearMem.length > 3) nearMem.length = 3
        }
      }
      maybePing()
    }

    return makeSnapshot('done')
  }

  return { run }
}
if (typeof module !== 'undefined') module.exports = createHFPR
