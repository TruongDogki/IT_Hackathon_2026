// HFPR v3.6 (Hierarchical Frontier-Eviction, Progressive Rollback & Rearrange)
// Upgraded with:
//   - Strategy 0: Block Strategy (Interlocking 1/2-set Macro-Tile Tiling + Hexagonal Honeycomb Circle Lattice)
//   - Full 4-Quadrant Diagonal Tilts (0/90/180/270 ±3°, ±6°, ±9°) & Top-6 Tightest Interlocking Pairs
//   - Automatic Strip Deferral (aspect >= 7:1 placed right after major panels with min-x horizontal fill)
//   - Width-4 Skyline Beam HFPR on major paired layers + immediate +1 climb & near-solution memory
//   - Exact Continuous Vector Compaction + Multi-Direction Gravity Shake (Left -> Down -> Left -> Up -> Left)
function createHFPR(d, types, api, deadline, initialSeed = 1) {
  const { orientations, variants, output, check } = api
  const pitch = 2, pad = 0.501, gap = 1.001, exactGap = 1.0015, edgePad = 0.05
  const rows = Math.ceil(d.W / pitch) + 4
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
    blockN: 0,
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
    contGainMm: 0,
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
    const noTiltExt = ext.slice(0, Math.min(8, ext.length))
    extViewsByType.set(t, noTiltExt)
    // Fine set: ext (±2°) + ±0.5° (extras 0..7) + ±6° (extras 24..31)
    fineViewsByType.set(t, ext.concat(extras.slice(0, 8), extras.slice(24, 32)))
    // Full 4-Quadrant Diagonal set: ALL 4 cardinals (0, 90, 180, 270) + ±3°, ±6°, ±9° (extras 16..39)
    diagViewsByType.set(t, t.variants.concat(extras.slice(16, 40)))
  }

  function slotOf(t, v) {
    const list = allViewsByType.get(t)
    const idx = list.indexOf(v)
    return idx >= 0 ? idx : 0
  }

  // Piece roles: Major Pareto panels (~92% set area) & Long narrow strips (aspect >= 7:1)
  const majorSet = new Set()
  const longStripSet = new Set()
  for (const t of types) {
    if (!t.radius) {
      const mn = Math.min(t.variants[0].w, t.variants[0].h)
      const mx = Math.max(t.variants[0].w, t.variants[0].h)
      if (mn > 0.1 && mx / mn >= 7.0) longStripSet.add(t)
    }
  }
  let cov = 0
  const byWeighted = types.slice().sort((a, b) => b.quantity * b.area - a.quantity * a.area)
  for (const t of byWeighted) {
    if (cov < 0.92 * setArea || Math.max(t.variants[0].w, t.variants[0].h) > 0.55 * d.W) majorSet.add(t)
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

  // Lazy cache of TOP-6 tightest interlocking same-type pairs strictly by bbox area (w * h)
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
          // Opposite (180°) or identical (0°) tilt within ±4° -> catches (87,264), (90,267) & keeps top-6 tight!
          const ad = Math.abs(va.angle - vb.angle) % Math.PI
          if (ad > 0.07 && Math.PI - ad > 0.07) continue
        }
        const B = shape(t, vb)
        let best = null
        const maxShift = Math.floor(Math.min(va.h, vb.h) / pitch * 0.65)
        const step = Math.max(1, Math.floor(maxShift / 14))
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
    const maxKeep = useDiag ? 6 : 5
    const out = []
    for (const p of cands) {
      if (out.length >= maxKeep) break
      if (out.some(e => e.va === p.va && e.vb === p.vb)) continue
      if (!useDiag && out.some(e => Math.abs(e.w - p.w) < 4 && Math.abs(e.h - p.h) < 4)) continue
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

  // ======================== Exact Euclidean Geometry Helpers (for Continuous Compaction) ========================

  function buildWorldShape(t, v, x, y) {
    const tx = x - v.minx, ty = y - v.miny
    if (t.radius) {
      const r = t.radius
      return { isCircle: true, cx: tx, cy: ty, r, minX: tx - r, maxX: tx + r, minY: ty - r, maxY: ty + r }
    }
    const c = Math.cos(v.angle), s = Math.sin(v.angle)
    const pts = t.vertices.map(([px, py]) => [c * px - s * py + tx, s * px + c * py + ty])
    let minX = Infinity, maxX = -Infinity, minY = Infinity, maxY = -Infinity
    const edges = []
    for (let i = 0; i < pts.length; i++) {
      const a = pts[i], b = pts[(i + 1) % pts.length]
      if (a[0] < minX) minX = a[0]
      if (a[0] > maxX) maxX = a[0]
      if (a[1] < minY) minY = a[1]
      if (a[1] > maxY) maxY = a[1]
      edges.push([a[0], a[1], b[0], b[1], Math.min(a[0], b[0]), Math.max(a[0], b[0]), Math.min(a[1], b[1]), Math.max(a[1], b[1])])
    }
    return { isCircle: false, pts, edges, minX, maxX, minY, maxY }
  }

  function ptSegDist2(px, py, ax, ay, bx, by) {
    const dx = bx - ax, dy = by - ay
    const len2 = dx * dx + dy * dy
    let t = len2 > 1e-18 ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0
    if (t < 0) t = 0
    else if (t > 1) t = 1
    const qx = ax + t * dx - px, qy = ay + t * dy - py
    return qx * qx + qy * qy
  }

  function ptInPoly(px, py, edges) {
    let hit = false
    for (let i = 0; i < edges.length; i++) {
      const e = edges[i]
      if ((e[1] > py) !== (e[3] > py) && px < e[0] + (py - e[1]) * (e[2] - e[0]) / (e[3] - e[1])) hit = !hit
    }
    return hit
  }

  function shapesConflict(a, b, minGap) {
    if (a.maxX + minGap < b.minX || b.maxX + minGap < a.minX ||
        a.maxY + minGap < b.minY || b.maxY + minGap < a.minY) return false
    if (a.isCircle && b.isCircle) {
      const dx = a.cx - b.cx, dy = a.cy - b.cy, g = a.r + b.r + minGap
      return dx * dx + dy * dy < g * g
    }
    if (b.isCircle) return shapesConflict(b, a, minGap)
    if (a.isCircle) {
      if (ptInPoly(a.cx, a.cy, b.edges)) return true
      const g = a.r + minGap, g2 = g * g
      for (let i = 0; i < b.edges.length; i++) {
        const e = b.edges[i]
        if (a.cx < e[4] - g || a.cx > e[5] + g || a.cy < e[6] - g || a.cy > e[7] + g) continue
        if (ptSegDist2(a.cx, a.cy, e[0], e[1], e[2], e[3]) < g2) return true
      }
      return false
    }
    if (ptInPoly(a.pts[0][0], a.pts[0][1], b.edges) || ptInPoly(b.pts[0][0], b.pts[0][1], a.edges)) return true
    const g2 = minGap * minGap
    const ae = a.edges, be = b.edges
    for (let i = 0; i < ae.length; i++) {
      const e1 = ae[i]
      for (let j = 0; j < be.length; j++) {
        const e2 = be[j]
        if (e1[4] > e2[5] + minGap || e2[4] > e1[5] + minGap ||
            e1[6] > e2[7] + minGap || e2[6] > e1[7] + minGap) continue
        const c1 = (e1[2] - e1[0]) * (e2[1] - e1[1]) - (e1[3] - e1[1]) * (e2[0] - e1[0])
        const c2 = (e1[2] - e1[0]) * (e2[3] - e1[1]) - (e1[3] - e1[1]) * (e2[2] - e1[0])
        if (c1 * c2 < 0) {
          const c3 = (e2[2] - e2[0]) * (e1[1] - e2[1]) - (e2[3] - e2[1]) * (e1[0] - e2[0])
          const c4 = (e2[2] - e2[0]) * (e1[3] - e2[1]) - (e2[3] - e2[1]) * (e1[2] - e2[0])
          if (c3 * c4 < 0) return true
        }
        if (ptSegDist2(e1[0], e1[1], e2[0], e2[1], e2[2], e2[3]) < g2 ||
            ptSegDist2(e1[2], e1[3], e2[0], e2[1], e2[2], e2[3]) < g2 ||
            ptSegDist2(e2[0], e2[1], e1[0], e1[1], e1[2], e1[3]) < g2 ||
            ptSegDist2(e2[2], e2[3], e1[0], e1[1], e1[2], e1[3]) < g2) return true
      }
    }
    return false
  }

  // ======================== Dynamic Live Fabric State (with Merged Row Spans) ========================

  function createState(fabL = d.L, fabW = d.W) {
    const nRows = Math.ceil(fabW / pitch) + 4
    const grid = Array.from({ length: nRows }, () => [])
    const merged = Array.from({ length: nRows }, () => []) // Strictly disjoint sorted [lo, hi] pairs!
    const widths = new Float64Array(nRows).fill(fabL)
    const items = []
    const counts = new Map(types.map(t => [t, 0]))
    let nextUid = 1
    let activeMaxX = 0

    function recomputeRow(r) {
      const line = grid[r], m = merged[r]
      m.length = 0
      if (!line.length) { widths[r] = fabL; return }
      let curLo = line[0].lo, curHi = line[0].hi
      for (let i = 1; i < line.length; i++) {
        if (line[i].lo <= curHi + 1e-9) {
          if (line[i].hi > curHi) curHi = line[i].hi
        } else {
          m.push(curLo, curHi)
          curLo = line[i].lo; curHi = line[i].hi
        }
      }
      m.push(curLo, curHi)
      let free = m[0] - gap
      for (let i = 2; i < m.length; i += 2) {
        const g = m[i] - m[i - 1] - 2 * gap
        if (g > free) free = g
      }
      const tail = fabL - m[m.length - 1] - gap
      if (tail > free) free = tail
      widths[r] = free > 0 ? free : 0
    }

    function clearGrid() {
      for (let r = 0; r < nRows; r++) {
        grid[r].length = 0
        merged[r].length = 0
        widths[r] = fabL
      }
      activeMaxX = 0
    }

    function add(t, v, x, row, meta = {}) {
      const uid = nextUid++
      const sl = shape(t, v)
      const bands = sl.bands
      for (let j = 0; j < bands.length; j++) {
        const band = bands[j]
        if (!band.length) continue
        const r = row + j
        if (r < 0 || r >= nRows) continue
        const line = grid[r]
        for (let z = 0; z < band.length; z += 2) {
          const lo = band[z] + x, hi = band[z + 1] + x
          let pos = line.length
          while (pos && line[pos - 1].lo > lo) pos--
          line.splice(pos, 0, { lo, hi, uid })
        }
        recomputeRow(r)
      }
      const item = {
        uid, t, v, x, row, y: row * pitch,
        rMin: Math.max(0, row),
        rMax: Math.min(nRows - 1, row + bands.length - 1),
        continuous: false,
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

    // Project any continuously-placed world shape onto grid rows r covering [(r-1)*pitch - pad, r*pitch + pad]
    function projectWorldShape(uid, ws) {
      const rMin = Math.max(0, Math.floor((ws.minY - pad) / pitch))
      const rMax = Math.min(nRows - 1, Math.ceil((ws.maxY + pad) / pitch) + 1)
      for (let r = rMin; r <= rMax; r++) {
        const loY = (r - 1) * pitch - pad, hiY = r * pitch + pad, midY = (loY + hiY) * 0.5
        if (ws.maxY < loY || ws.minY > hiY) continue
        const spans = [], cross = []
        if (ws.isCircle) {
          const dy = Math.max(0, loY - ws.cy, ws.cy - hiY)
          if (dy <= ws.r + 1e-12) {
            const dx = Math.sqrt(Math.max(0, ws.r * ws.r - dy * dy))
            spans.push([ws.cx - dx, ws.cx + dx])
          }
        } else {
          const edges = ws.edges
          for (let i = 0; i < edges.length; i++) {
            const e = edges[i]
            let x1 = e[0], y1 = e[1], x2 = e[2], y2 = e[3]
            if (y1 > y2) { const tx = x1; x1 = x2; x2 = tx; const ty = y1; y1 = y2; y2 = ty }
            if (y1 > hiY || y2 < loY) continue
            const at = h => x1 + (x2 - x1) * (h - y1) / (y2 - y1)
            if (y1 <= midY && y2 > midY) cross.push(at(midY))
            const xa = y1 === y2 ? x1 : at(Math.max(y1, loY))
            const xb = y1 === y2 ? x2 : at(Math.min(y2, hiY))
            spans.push([Math.min(xa, xb), Math.max(xa, xb)])
          }
          cross.sort((a, b) => a - b)
          for (let i = 1; i < cross.length; i += 2) spans.push([cross[i - 1], cross[i]])
        }
        if (!spans.length) continue
        spans.sort((a, b) => a[0] - b[0])
        const line = grid[r]
        let curLo = spans[0][0], curHi = spans[0][1]
        for (let k = 1; k <= spans.length; k++) {
          if (k < spans.length && spans[k][0] <= curHi + 1e-8) {
            if (spans[k][1] > curHi) curHi = spans[k][1]
          } else {
            let pos = line.length
            while (pos && line[pos - 1].lo > curLo) pos--
            line.splice(pos, 0, { lo: curLo, hi: curHi, uid })
            if (k < spans.length) { curLo = spans[k][0]; curHi = spans[k][1] }
          }
        }
        recomputeRow(r)
      }
      return { rMin, rMax }
    }

    function addContinuous(t, v, x, y, meta = {}) {
      const uid = nextUid++
      const ws = buildWorldShape(t, v, x, y)
      const { rMin, rMax } = projectWorldShape(uid, ws)
      const row = Math.max(0, Math.round(y / pitch))
      const item = {
        uid, t, v, x, row, y, rMin, rMax,
        continuous: true,
        hole: !!meta.hole,
        pair: meta.pair || 0,
        choices: meta.choices || [],
        regret: meta.regret || 0
      }
      items.push(item)
      counts.set(t, (counts.get(t) || 0) + 1)
      if (ws.maxX > activeMaxX) activeMaxX = ws.maxX
      stats.insertions++
      return item
    }

    function removeAt(idx) {
      const it = items[idx]
      for (let r = it.rMin; r <= it.rMax; r++) {
        const line = grid[r]
        let w = 0
        for (let i = 0; i < line.length; i++) {
          if (line[i].uid !== it.uid) line[w++] = line[i]
        }
        if (w !== line.length) {
          line.length = w
          recomputeRow(r)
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
      const st = createState(fabL, fabW)
      for (const it of items) {
        const meta = { hole: it.hole, pair: it.pair, choices: it.choices, regret: it.regret }
        if (it.continuous) st.addContinuous(it.t, it.v, it.x, it.y, meta)
        else st.add(it.t, it.v, it.x, it.row, meta)
      }
      st.recomputeMaxX()
      return st
    }

    function findMinXAtRow(sl, row, startX, maxAllowedX) {
      if (row + sl.widest >= nRows) return { x: Infinity, nextX: startX }
      if (widths[row + sl.widest] < sl.maxBandW - 1e-8) return { x: Infinity, nextX: startX }
      let x = startX, j = 0
      const order = sl.order, bands = sl.bands, mLen = order.length
      while (x <= maxAllowedX && j < mLen) {
        const s = order[j], m = merged[row + s]
        if (!m.length) { j++; continue }
        const band = bands[s], nSpans = m.length >> 1
        let jump = x
        for (let z = 0; z < band.length; z += 2) {
          const left = band[z], right = band[z + 1]
          let lo = 0, hi = nSpans
          while (lo < hi) {
            const mid = (lo + hi) >> 1
            if (m[mid * 2 + 1] + gap <= x + left + 1e-8) lo = mid + 1
            else hi = mid
          }
          if (lo < nSpans && m[lo * 2] < x + right + gap - 1e-8) {
            const cand = m[lo * 2 + 1] + gap - left
            if (cand > jump) jump = cand
          }
        }
        if (jump > x + 1e-9) { x = jump; j = 0 }
        else j++
      }
      return { x: (j === mLen && x <= maxAllowedX) ? x : Infinity, nextX: x }
    }

    function probe(t, varList, stride, capX, costMode = 0, hintsMap = null) {
      let best = null, secondCost = Infinity
      const choices = []
      const fullList = allViewsByType.get(t)
      for (const v of varList) {
        if (v.w > capX || v.h > fabW) continue
        const sl = shape(t, v)
        let hints = hintsMap ? hintsMap.get(v) : null
        if (hintsMap && !hints) { hints = new Float64Array(nRows); hintsMap.set(v, hints) }
        const maxRow = Math.floor((fabW - v.h) / pitch)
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
      if (best) best.regret = Number.isFinite(secondCost) ? (secondCost - best.cost) : fabL
      return best
    }

    function getSkyline() {
      const edge = new Float64Array(nRows).fill(-gap)
      for (let r = 0; r < nRows; r++) {
        const m = merged[r]
        if (m.length) edge[r] = m[m.length - 1]
      }
      return edge
    }

    return {
      grid, merged, widths, items, counts, nRows,
      get activeMaxX() { return activeMaxX },
      set activeMaxX(v) { activeMaxX = v },
      clearGrid, add, addContinuous, projectWorldShape, removeAt, removeByUid, recomputeMaxX, clone, probe, getSkyline
    }
  }

  // ======================== STRATEGY 0: BLOCK STRATEGY ========================
  // Sub-mode A: Interlocking 1-set & 2-set macro-tile tiling across candidate heights + border fill
  // Sub-mode B: Hexagonal Honeycomb Circle Lattice (90.69% Thue density) + Homogeneous Polygon Zones
  function runBlockStrategy(blockDeadline) {
    const bExp = () => expired() || performance.now() >= blockDeadline
    let maxPieceMinDim = 0
    for (const t of types) {
      let bestH = Infinity
      for (const v of baseViewsByType.get(t)) if (v.h < bestH) bestH = v.h
      if (bestH > maxPieceMinDim) maxPieceMinDim = bestH
    }

    const candHeights = []
    for (const div of [1, 2, 3, 4, 5, 6, 8, 10, 12, 16, 20]) {
      const h = Math.floor((d.W - (div - 1) * gap) / div)
      if (h >= Math.ceil(maxPieceMinDim + 2) && h <= d.W) {
        if (!candHeights.length || Math.abs(candHeights[candHeights.length - 1] - h) >= 8) candHeights.push(h)
      }
    }
    if (!candHeights.length) candHeights.push(d.W)

    const blockOrder = types.slice().sort((a, b) => b.area - a.area)
    let bestN = 0, bestTile = null

    for (const kBlock of [1, 2]) {
      if (kBlock > upper || (kBlock === 2 && upper < 8)) continue
      for (const hTry of candHeights) {
        if (bExp()) break
        if (hTry * d.L < kBlock * setEffArea * 0.98) continue
        const mini = createState(d.L, hTry)
        let ok = true
        for (const t of blockOrder) {
          const copies = kBlock * t.quantity
          const stride = hTry <= 350 ? 1 : 2
          for (let c = 0; c < copies; c++) {
            if (bExp()) { ok = false; break }
            let cand = mini.probe(t, baseViewsByType.get(t), stride, d.L, 0)
            if (!cand) cand = mini.probe(t, extViewsByType.get(t), 1, d.L, 0)
            if (!cand) { ok = false; break }
            mini.add(t, cand.v, cand.x, cand.row)
          }
          if (!ok) break
        }
        if (!ok || !mini.items.length) continue

        let minX = Infinity, maxX = -Infinity, maxY = -Infinity
        for (const it of mini.items) {
          if (it.x < minX) minX = it.x
          if (it.x + it.v.w > maxX) maxX = it.x + it.v.w
          if (it.row * pitch + it.v.h > maxY) maxY = it.row * pitch + it.v.h
        }
        const blockW = maxX - minX, blockH = maxY
        if (blockW > d.L || blockH > d.W) continue

        let dxRep = 1
        for (let r = 0; r < mini.nRows; r++) {
          const m = mini.merged[r]
          if (!m.length) continue
          dxRep = Math.max(dxRep, m[m.length - 1] + gap - m[0])
        }
        const dyRowRep = Math.max(1, Math.ceil((blockH + gap + 0.05) / pitch))
        const dyMm = dyRowRep * pitch
        const cols = 1 + Math.floor((d.L - blockW) / dxRep)
        const rowsCnt = 1 + Math.floor((d.W - blockH) / dyMm)
        const nSets = Math.min(upper, cols * rowsCnt * kBlock)
        if (nSets > bestN) {
          bestN = nSets
          bestTile = { kBlock, cols, rowsCnt, dxRep, dyRowRep, items: mini.items.map(it => ({ t: it.t, v: it.v, x: it.x, row: it.row })) }
        }
      }
    }

    let bestSt = null
    if (bestTile && bestN > 0) {
      const st = createState()
      let placedSets = 0
      for (let rc = 0; rc < bestTile.rowsCnt && placedSets + bestTile.kBlock <= upper; rc++) {
        const rowOff = rc * bestTile.dyRowRep
        for (let cc = 0; cc < bestTile.cols && placedSets + bestTile.kBlock <= upper; cc++) {
          const xOff = cc * bestTile.dxRep
          for (const it of bestTile.items) st.add(it.t, it.v, it.x + xOff, it.row + rowOff, { hole: false })
          placedSets += bestTile.kBlock
        }
      }
      st.recomputeMaxX()
      while (placedSets < upper && !bExp()) {
        const trial = st.clone()
        let fit = true
        for (const t of blockOrder) {
          for (let c = 0; c < t.quantity; c++) {
            if (bExp()) { fit = false; break }
            let cand = trial.probe(t, baseViewsByType.get(t), 2, d.L, 0)
            if (!cand) cand = trial.probe(t, extViewsByType.get(t), 1, d.L, 0)
            if (!cand) { fit = false; break }
            trial.add(t, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
          }
          if (!fit) break
        }
        if (!fit) break
        st.clearGrid()
        bestSt = trial
        placedSets++
        // Update st reference
        break // keep trial; loop below
      }
      if (!bestSt) bestSt = st
      else {
        while (placedSets < upper && !bExp()) {
          const trial = bestSt.clone()
          let fit = true
          for (const t of blockOrder) {
            for (let c = 0; c < t.quantity; c++) {
              if (bExp()) { fit = false; break }
              let cand = trial.probe(t, baseViewsByType.get(t), 2, d.L, 0)
              if (!cand) cand = trial.probe(t, extViewsByType.get(t), 1, d.L, 0)
              if (!cand) { fit = false; break }
              trial.add(t, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
            }
            if (!fit) break
          }
          if (!fit) break
          bestSt = trial
          placedSets++
        }
      }
      bestN = placedSets
    }

    // Sub-mode B: Hexagonal Honeycomb Circle Lattice + Homogeneous Polygon Zones (when problem has circles!)
    if (types.some(t => t.radius) && !bExp()) {
      function tryHexZoneN(N) {
        const zSt = createState()
        let curLeftX = edgePad
        for (const t of types) {
          if (!t.radius) continue
          const need = N * t.quantity, r = t.radius
          const sp = 2 * r + exactGap, dy = sp * 0.8660254037844386
          const hexRows = (2 * r + 2 * edgePad <= d.W) ? (1 + Math.floor((d.W - 2 * edgePad - 2 * r) / dy)) : 0
          if (hexRows <= 0) return null
          let placed = 0, maxRight = curLeftX
          for (let col = 0; placed < need; col++) {
            for (let hr = 0; hr < hexRows && placed < need; hr++) {
              const xMin = curLeftX + col * sp + ((hr & 1) ? 0.5 * sp : 0)
              const yMin = edgePad + hr * dy
              if (xMin + 2 * r > d.L - edgePad) return null
              if (yMin + 2 * r > d.W - edgePad) continue
              zSt.addContinuous(t, t.variants[0], xMin, yMin, { hole: false })
              if (xMin + 2 * r > maxRight) maxRight = xMin + 2 * r
              placed++
            }
          }
          curLeftX = maxRight + exactGap
        }
        for (const t of blockOrder) {
          if (t.radius) continue
          const need = N * t.quantity
          const remW = d.L - edgePad - curLeftX
          if (remW <= 0) return null
          let bestV = null, bestW = Infinity, bestPerCol = 0
          for (const v of baseViewsByType.get(t)) {
            if (v.h + 2 * edgePad > d.W || v.w > remW) continue
            const perCol = 1 + Math.floor((d.W - 2 * edgePad - v.h) / (v.h + exactGap))
            if (perCol <= 0) continue
            const cols = Math.ceil(need / perCol)
            const wUsed = v.w + (cols - 1) * (v.w + exactGap)
            if (wUsed <= remW && wUsed < bestW) { bestW = wUsed; bestV = v; bestPerCol = perCol }
          }
          const bboxFill = t.area / Math.max(1, t.variants[0].w * t.variants[0].h)
          if (bestV && bboxFill > 0.90) {
            let placed = 0, maxRight = curLeftX
            for (let col = 0; placed < need; col++) {
              const xMin = curLeftX + col * (bestV.w + exactGap)
              for (let rr = 0; rr < bestPerCol && placed < need; rr++) {
                const yMin = edgePad + rr * (bestV.h + exactGap)
                zSt.addContinuous(t, bestV, xMin, yMin, { hole: false })
                if (xMin + bestV.w > maxRight) maxRight = xMin + bestV.w
                placed++
              }
            }
            curLeftX = maxRight + exactGap
          } else {
            const hints = new Map()
            for (let c = 0; c < need; c++) {
              if (bExp()) return null
              let cand = zSt.probe(t, baseViewsByType.get(t), 1, d.L, 0, hints)
              if (!cand) cand = zSt.probe(t, extViewsByType.get(t), 1, d.L, 0)
              if (!cand) return null
              zSt.add(t, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
            }
          }
        }
        zSt.recomputeMaxX()
        return zSt
      }

      let lo = Math.max(1, bestN + 1), hi = upper, hexBestN = 0, hexBestSt = null
      while (lo <= hi && !bExp()) {
        const mid = (lo + hi) >> 1
        const cand = tryHexZoneN(mid)
        if (cand) { hexBestN = mid; hexBestSt = cand; lo = mid + 1 }
        else hi = mid - 1
      }
      if (hexBestN > bestN && hexBestSt) {
        bestN = hexBestN
        bestSt = hexBestSt
      }
    }

    return { n: bestN, st: bestSt }
  }

  // ======================== STRATEGY 0C: BLOCK STRATEGY — PERIODIC LANE MOTIF TILING ========================
  // Builds 1-, 2-, and 3-piece motifs (A, AA, AB, BA, ABA, BAB) across ALL orientations (longest-edge + ±2°/±3°/±6°/±9°),
  // scores motifs by exact periodic horizontal repeat pitch (m.step), tiles runs along skyline breakpoints,
  // runs Leftward Difference-Constraint Graph Compaction, then fills deferred strips & small pieces!
  const motifSingles = new Map(), motifLib = new Map(), periodicTried = new Set()
  const orderedByArea = types.slice().sort((a, b) => b.area - a.area)
  const typeIdMap = new Map(orderedByArea.map((t, i) => [t, i]))

  function rateMotif(m) {
    let step = 0
    for (let j = 0; j < m.left.length; j++) {
      if (m.nonEmpty && !m.nonEmpty[j]) continue
      step = Math.max(step, m.right[j] - m.left[j] + gap)
    }
    m.step = Math.max(step, 1)
    m.cost = (0.8 * m.step + 0.2 * m.w) * (m.h + pitch) / Math.max(1, m.area)
    const need = new Map()
    for (const p of m.parts) need.set(p.t, 1 + (need.get(p.t) || 0))
    m.need = need
    return m
  }

  function unitMotifs(t) {
    if (motifSingles.has(t)) return motifSingles.get(t)
    const seen = new Set(), list = []
    const src = t.radius ? t.variants : orientations(t).concat(diagViewsByType.get(t))
    for (const v of src) {
      const key = Math.round(v.angle * 1e6)
      if (seen.has(key) || v.h > d.W || v.w > d.L) continue
      seen.add(key)
      const sl = shape(t, v)
      const nonEmpty = new Uint8Array(sl.bands.length)
      for (let j = 0; j < sl.bands.length; j++) if (sl.bands[j].length) nonEmpty[j] = 1
      list.push(rateMotif({ w: v.w, h: v.h, left: sl.left, right: sl.right, nonEmpty, parts: [{ t, v, x: 0, row: 0 }], area: t.area }))
    }
    motifSingles.set(t, list)
    return list
  }

  function joinMotifs(a, b, dy, limit) {
    const ar = Math.max(0, -dy), br = Math.max(0, dy)
    const h = Math.max(ar * pitch + a.h, br * pitch + b.h)
    if (h > d.W) return null
    const end = Math.min(a.left.length + ar, b.left.length + br)
    let x = 0
    for (let j = Math.max(ar, br); j < end; j++) {
      const ja = j - ar, jb = j - br
      if ((!a.nonEmpty || a.nonEmpty[ja]) && (!b.nonEmpty || b.nonEmpty[jb])) {
        x = Math.max(x, a.right[ja] + gap - b.left[jb])
      }
    }
    const w = Math.max(a.w, b.w + x), area = a.area + b.area
    if (w > d.L || w * h > limit * area) return null
    const len = Math.max(a.left.length + ar, b.left.length + br)
    const left = new Float64Array(len).fill(Infinity), right = new Float64Array(len).fill(-Infinity)
    const nonEmpty = new Uint8Array(len)
    for (let j = 0; j < len; j++) {
      const ja = j - ar, jb = j - br
      if (ja >= 0 && ja < a.left.length && (!a.nonEmpty || a.nonEmpty[ja])) {
        left[j] = Math.min(left[j], a.left[ja])
        right[j] = Math.max(right[j], a.right[ja])
        nonEmpty[j] = 1
      }
      if (jb >= 0 && jb < b.left.length && (!b.nonEmpty || b.nonEmpty[jb])) {
        left[j] = Math.min(left[j], b.left[jb] + x)
        right[j] = Math.max(right[j], b.right[jb] + x)
        nonEmpty[j] = 1
      }
    }
    const parts = a.parts.map(p => ({ ...p, row: p.row + ar }))
    for (const p of b.parts) parts.push({ ...p, x: p.x + x, row: p.row + br })
    return rateMotif({ parts, left, right, nonEmpty, h, w, area })
  }

  function motifPatterns(a, b, c, dl) {
    const key = typeIdMap.get(a) + '/' + typeIdMap.get(b) + (c ? '/' + typeIdMap.get(c) : '')
    if (motifLib.has(key)) return motifLib.get(key)
    const bases = c ? motifPatterns(a, b, null, dl) : unitMotifs(a)
    const adds = unitMotifs(c || b)
    const best = new Map()
    for (const u of bases) {
      if (expired() || performance.now() >= dl) return []
      for (const v of adds) {
        if (Math.min(u.h, v.h) < 0.56 * Math.max(u.h, v.h)) continue
        const delta = Math.round((u.h - v.h) / pitch)
        const shift = Math.max(1, Math.round(Math.min(u.h, v.h) * 0.08 / pitch))
        for (const dy of new Set([0, delta, Math.round(delta / 2), shift, -shift])) {
          const m = joinMotifs(u, v, dy, 2.1)
          if (!m) continue
          const bin = Math.round(m.h / 10)
          if (!best.has(bin) || best.get(bin).cost > m.cost) best.set(bin, m)
        }
      }
    }
    const list = [...best.values()].sort((x, y) => x.cost - y.cost).slice(0, 8)
    stats.pairs += list.length
    motifLib.set(key, list)
    return list
  }

  function compactLeftConstraints(st, dl) {
    const M = st.items.length
    if (!M) return
    const rowSegs = Array.from({ length: rows }, () => [])
    for (let i = 0; i < M; i++) {
      const it = st.items[i], bands = shape(it.t, it.v).bands
      for (let j = 0; j < bands.length; j++) {
        const r = it.row + j
        if (r < 0 || r >= rows) continue
        const band = bands[j]
        for (let z = 0; z < band.length; z += 2) rowSegs[r].push({ i, l: band[z], r: band[z + 1] })
      }
    }
    const deps = Array.from({ length: M }, () => new Map())
    for (const line of rowSegs) {
      if (line.length < 2) continue
      line.sort((a, b) => (st.items[a.i].x + a.l) - (st.items[b.i].x + b.l))
      for (let j = 1; j < line.length; j++) {
        const a = line[j - 1], b = line[j]
        if (a.i === b.i) continue
        const w = a.r + gap - b.l
        const prev = deps[b.i].get(a.i)
        if (prev === undefined || w > prev) deps[b.i].set(a.i, w)
      }
    }
    const ord = Array.from({ length: M }, (_, i) => i).sort((a, b) => st.items[a].x - st.items[b].x)
    let anyMoved = false
    for (let pass = 0; pass < 6 && !expired() && performance.now() < dl; pass++) {
      let moved = false
      for (const i of ord) {
        let nx = 0
        for (const [j, w] of deps[i]) nx = Math.max(nx, st.items[j].x + w)
        if (nx < st.items[i].x - 1e-6) { st.items[i].x = nx; moved = true; anyMoved = true; stats.compacted++ }
      }
      if (!moved) break
    }
    if (anyMoved) {
      const saved = st.items.slice()
      const fresh = createState()
      for (const it of saved) fresh.add(it.t, it.v, it.x, it.row, { hole: it.hole, pair: it.pair, choices: it.choices })
      fresh.recomputeMaxX()
      return fresh
    }
    return st
  }

  function runPeriodicMotifTrial(targetN, iteration, dl) {
    const pExp = () => expired() || performance.now() >= dl
    const sig = targetN + '/' + (iteration % 12)
    if (periodicTried.has(sig)) return null
    periodicTried.add(sig)

    const heavy = []
    const selfNesters = new Set()
    for (const t of orderedByArea) {
      if (t.radius) continue
      if (majorSet.has(t) && t.area >= orderedByArea[0].area * 0.12) {
        heavy.push(t)
      } else if (t.area * t.quantity >= 0.02 * setArea) {
        let bestRatio = 1
        for (const um of unitMotifs(t)) if (um.w > 1) bestRatio = Math.min(bestRatio, um.step / um.w)
        if (bestRatio < 0.65) { heavy.push(t); selfNesters.add(t) }
      }
    }
    if (!heavy.length) return null
    if (iteration % 3 === 2) heavy.reverse()

    const cap = [5, 3, 8, 2][iteration % 4]
    const endW = [0.24, 0.48, 0.12, 0.35][iteration % 4]
    const count = new Map(orderedByArea.map(t => [t, targetN * t.quantity]))
    const edge = new Float64Array(rows).fill(-gap)
    let st = createState()

    for (const a of heavy) {
      if (pExp()) return null
      if ((count.get(a) || 0) <= 0) continue
      const partners = selfNesters.has(a) ? [] : heavy.filter(b => b !== a && !selfNesters.has(b) && (count.get(b) || 0) > 0).slice(0, 3)
      const pool = [...unitMotifs(a), ...motifPatterns(a, a, null, dl)]
      for (const b of partners) {
        if (pExp()) return null
        pool.push(...motifPatterns(a, b, null, dl), ...motifPatterns(b, a, null, dl))
        if (iteration % 3 !== 2) pool.push(...motifPatterns(a, b, a, dl), ...motifPatterns(b, a, b, dl))
      }

      while ((count.get(a) || 0) > 0 && !pExp()) {
        const breaks = []
        for (let r = 1; r < rows; r++) if (Math.abs(edge[r] - edge[r - 1]) > 10) breaks.push(r)
        let win = null
        for (const m of pool) {
          if (pExp()) return null
          const effCap = m.step < 0.65 * m.w ? Math.max(cap, Math.floor(400 / Math.max(1, m.step))) : cap
          let maxRep = effCap
          for (const [t, n] of m.need) maxRep = Math.min(maxRep, Math.floor((count.get(t) || 0) / n))
          if (maxRep <= 0) continue
          const ns = m.left.length
          const last = Math.min(rows - ns, Math.floor((d.W - m.h) / pitch))
          if (last < 0) continue
          const starts = new Set([0, last])
          for (const r of breaks) {
            if (r <= last) starts.add(r)
            const below = r - ns
            if (below >= 0 && below <= last) starts.add(below)
          }
          for (const row of starts) {
            let x = 0, prevSum = 0
            for (let s = 0; s < ns; s++) {
              if (!m.nonEmpty[s]) continue
              const e = edge[row + s]
              const req = e + gap - m.left[s]
              if (req > x) x = req
              prevSum += e
            }
            if (x + m.w > d.L) continue
            const reps = Math.min(maxRep, 1 + Math.floor((d.L - x - m.w) / m.step))
            if (reps < 1) continue
            const dxLast = x + (reps - 1) * m.step
            let rise = 0
            for (let s = 0; s < ns; s++) if (m.nonEmpty[s]) rise += dxLast + m.right[s]
            const cost = (rise - prevSum) * pitch / (m.area * reps) + endW * (dxLast + m.w) / d.L + 0.035 / (m.parts.length * reps)
            if (!win || cost < win.cost) win = { m, x, row, reps, cost }
          }
        }
        if (!win) break
        const { m, x, row, reps } = win
        for (let r = 0; r < reps; r++) {
          const pid = m.parts.length > 1 ? nextPairId++ : 0
          for (const p of m.parts) {
            count.set(p.t, count.get(p.t) - 1)
            st.add(p.t, p.v, x + r * m.step + p.x, row + p.row, { hole: false, pair: pid })
            if (pid) stats.pairUses++
          }
        }
        for (let s = 0; s < m.right.length; s++) {
          if (m.nonEmpty[s]) edge[row + s] = x + (reps - 1) * m.step + m.right[s]
        }
      }
    }
    if (pExp()) return null

    st = compactLeftConstraints(st, dl)
    let missing = []
    for (const t of orderedByArea) {
      if (pExp()) return null
      const need = count.get(t) || 0
      if (need <= 0) continue
      const cm = longStripSet.has(t) ? 1 : 0
      const hints = new Map()
      for (let c = 0; c < need && !pExp(); c++) {
        let cand = st.probe(t, baseViewsByType.get(t), 1, d.L, cm, hints)
        if (!cand && !pExp()) cand = st.probe(t, extViewsByType.get(t), 1, d.L, cm)
        if (cand) st.add(t, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
        else {
          for (let r = c; r < need; r++) missing.push(t)
          break
        }
      }
    }
    if (missing.length && missing.length <= 16 && !pExp()) {
      const g = exactContinuousCompact(st, Math.min(dl, performance.now() + 80), true)
      if (g > 0.5) stats.contGainMm += g
      const still = [], failedT = new Set()
      for (const t of missing) {
        if (failedT.has(t) || pExp()) { still.push(t); continue }
        const cm = longStripSet.has(t) ? 1 : 0
        const cand = st.probe(t, extViewsByType.get(t), 1, d.L, cm)
        if (cand) st.add(t, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
        else { failedT.add(t); still.push(t) }
      }
      missing = still
      if (missing.length && !pExp()) {
        const res = tryGlobalExpand(st, missing, Math.min(dl, performance.now() + 260))
        if (res.ok) { st = res.st; missing = [] }
      }
    }
    if (missing.length) return null
    for (const t of orderedByArea) if ((st.counts.get(t) || 0) < targetN * t.quantity) return null
    return st
  }

  // ======================== UPGRADE #2 & #4: Exact Continuous Vector Compaction + Shake ========================
  // Slides all pieces Left -> Down -> Left -> Up -> Left in continuous Euclidean space (exactGap = 1.0015 mm)
  function exactContinuousCompact(st, compDeadline, allowInterior = false) {
    const M = st.items.length
    if (!M) return 0
    const shapes = new Array(M)
    let origMaxX = 0, totalShift = 0
    for (let i = 0; i < M; i++) {
      const it = st.items[i]
      shapes[i] = buildWorldShape(it.t, it.v, it.x, it.y)
      if (shapes[i].maxX > origMaxX) origMaxX = shapes[i].maxX
    }

    const BUCKET = 250
    const bnx = Math.floor(d.L / BUCKET) + 2, bny = Math.floor(d.W / BUCKET) + 2
    const buckets = Array.from({ length: bnx * bny }, () => [])
    const stamp = new Int32Array(M)
    let curStamp = 0

    function addB(idx) {
      const s = shapes[idx]
      const x0 = Math.max(0, Math.floor((s.minX - 2) / BUCKET)), x1 = Math.min(bnx - 1, Math.floor((s.maxX + 2) / BUCKET))
      const y0 = Math.max(0, Math.floor((s.minY - 2) / BUCKET)), y1 = Math.min(bny - 1, Math.floor((s.maxY + 2) / BUCKET))
      for (let y = y0; y <= y1; y++) for (let x = x0; x <= x1; x++) buckets[y * bnx + x].push(idx)
    }
    function remB(idx) {
      const s = shapes[idx]
      const x0 = Math.max(0, Math.floor((s.minX - 2) / BUCKET)), x1 = Math.min(bnx - 1, Math.floor((s.maxX + 2) / BUCKET))
      const y0 = Math.max(0, Math.floor((s.minY - 2) / BUCKET)), y1 = Math.min(bny - 1, Math.floor((s.maxY + 2) / BUCKET))
      for (let y = y0; y <= y1; y++) for (let x = x0; x <= x1; x++) {
        const b = buckets[y * bnx + x]
        const p = b.indexOf(idx)
        if (p >= 0) { b[p] = b[b.length - 1]; b.pop() }
      }
    }
    for (let i = 0; i < M; i++) addB(i)

    function isFree(idx, dx, dy) {
      const s = shapes[idx]
      const nMinX = s.minX + dx, nMaxX = s.maxX + dx, nMinY = s.minY + dy, nMaxY = s.maxY + dy
      if (nMinX < edgePad || nMaxX > d.L - edgePad || nMinY < edgePad || nMaxY > d.W - edgePad) return false
      const shifted = s.isCircle
        ? { isCircle: true, cx: s.cx + dx, cy: s.cy + dy, r: s.r, minX: nMinX, maxX: nMaxX, minY: nMinY, maxY: nMaxY }
        : {
            isCircle: false, minX: nMinX, maxX: nMaxX, minY: nMinY, maxY: nMaxY,
            pts: s.pts.map(p => [p[0] + dx, p[1] + dy]),
            edges: s.edges.map(e => [e[0] + dx, e[1] + dy, e[2] + dx, e[3] + dy, e[4] + dx, e[5] + dx, e[6] + dy, e[7] + dy])
          }
      const x0 = Math.max(0, Math.floor((nMinX - exactGap) / BUCKET)), x1 = Math.min(bnx - 1, Math.floor((nMaxX + exactGap) / BUCKET))
      const y0 = Math.max(0, Math.floor((nMinY - exactGap) / BUCKET)), y1 = Math.min(bny - 1, Math.floor((nMaxY + exactGap) / BUCKET))
      curStamp++
      for (let y = y0; y <= y1; y++) {
        for (let x = x0; x <= x1; x++) {
          const b = buckets[y * bnx + x]
          for (let k = 0; k < b.length; k++) {
            const nb = b[k]
            if (nb === idx || stamp[nb] === curStamp) continue
            stamp[nb] = curStamp
            if (shapesConflict(shifted, shapes[nb], exactGap)) return false
          }
        }
      }
      return true
    }

    function applyShift(idx, dx, dy) {
      remB(idx)
      const it = st.items[idx]
      it.x += dx; it.y += dy; it.continuous = true
      const s = shapes[idx]
      s.minX += dx; s.maxX += dx; s.minY += dy; s.maxY += dy
      if (s.isCircle) { s.cx += dx; s.cy += dy }
      else {
        for (const p of s.pts) { p[0] += dx; p[1] += dy }
        for (const e of s.edges) { e[0] += dx; e[1] += dy; e[2] += dx; e[3] += dy; e[4] += dx; e[5] += dx; e[6] += dy; e[7] += dy }
      }
      addB(idx)
      totalShift += Math.abs(dx) + Math.abs(dy)
      stats.compacted++
    }

    function slideDir(idx, ux, uy) {
      const s = shapes[idx]
      const maxStep = ux < 0 ? (s.minX - edgePad) : ux > 0 ? (d.L - edgePad - s.maxX) : uy < 0 ? (s.minY - edgePad) : (d.W - edgePad - s.maxY)
      if (maxStep <= 0.05) return
      let lo = 0, hi = Math.min(maxStep, 4)
      while (isFree(idx, ux * hi, uy * hi)) {
        lo = hi
        if (hi >= maxStep - 1e-6) break
        hi = Math.min(maxStep, hi * 2.5)
      }
      if (lo < maxStep - 1e-6) {
        for (let it = 0; it < 6; it++) {
          const mid = 0.5 * (lo + hi)
          if (isFree(idx, ux * mid, uy * mid)) lo = mid
          else hi = mid
        }
      }
      if (lo > 0.04) applyShift(idx, ux * lo, uy * lo)
    }

    const dirs = [[-1, 0], [0, -1], [-1, 0], [0, 1], [-1, 0]]
    const ord = Array.from({ length: M }, (_, i) => i)
    for (const [ux, uy] of dirs) {
      if (expired() || performance.now() >= compDeadline) break
      ord.sort((a, b) => ux < 0 ? shapes[a].minX - shapes[b].minX : uy < 0 ? shapes[a].minY - shapes[b].minY : shapes[b].maxY - shapes[a].maxY)
      for (let k = 0; k < M; k++) {
        if ((k & 15) === 0 && (expired() || performance.now() >= compDeadline)) break
        slideDir(ord[k], ux, uy)
      }
    }

    let newMaxX = 0
    for (let i = 0; i < M; i++) if (shapes[i].maxX > newMaxX) newMaxX = shapes[i].maxX
    if (newMaxX >= origMaxX - 0.5 && !(allowInterior && totalShift > 1)) return 0

    st.clearGrid()
    for (let i = 0; i < M; i++) {
      const it = st.items[i]
      const { rMin, rMax } = st.projectWorldShape(it.uid, shapes[i])
      it.row = Math.max(0, Math.round(it.y / pitch))
      it.rMin = rMin; it.rMax = rMax
    }
    st.recomputeMaxX()
    return Math.max(0, origMaxX - newMaxX)
  }

  // ======================== Skyline Beam HFPR (Width-4 Beam on Major Paired Layers) ========================
  let nextPairId = 1
  function runBeamHFPR(hierarchy, initN, useDiag, deferStrips, stride, skyBias, currentBestN) {
    const majorLayers = [], fillLayers = []
    for (const t of hierarchy) {
      if (majorSet.has(t) && !(deferStrips && longStripSet.has(t)) && !t.radius) majorLayers.push(t)
      else fillLayers.push(t)
    }
    if (!majorLayers.length) return { n: 0, st: null }
    // Sort fillLayers descending by unit area so deferred long strips claim unbroken corridors BEFORE tiny fillers!
    fillLayers.sort((a, b) => b.area - a.area)

    const groups = []
    for (const t of majorLayers) {
      const cnt = initN * t.quantity
      const plist = getPairs(t, useDiag)
      const canPair = plist.length > 0
      for (let i = 0; i < cnt; i++) {
        if (canPair && i + 1 < cnt) { groups.push({ t, paired: true }); i++ }
        else groups.push({ t, paired: false })
      }
    }
    if (groups.length > 180) return { n: 0, st: null }

    let beam = [{ edge: new Float64Array(rows).fill(-gap), placed: [], missed: 0, area: 0, end: 0, loss: 0 }]
    for (let gi = 0; gi < groups.length; gi++) {
      if (expired()) return { n: 0, st: null }
      const grp = groups[gi]
      const width = (gi < 18 || gi % 14 === 0) ? 4 : 1
      const next = []
      const plist = getPairs(grp.t, useDiag)
      const vlist = useDiag ? diagViewsByType.get(grp.t) : baseViewsByType.get(grp.t)

      for (const parent of beam) {
        const moves = []
        function evalCand(left, right, nonEmpty, w, h, isPair, payload) {
          if (w > d.L || h > d.W) return
          const maxRow = Math.floor((d.W - h) / pitch), ns = left.length
          const rcands = []
          for (let row = 0; row <= maxRow; row += stride) {
            if (row + ns > rows) break
            let x = 0, sumE = 0, cnt = 0
            for (let s = 0; s < ns; s++) {
              if (nonEmpty && !nonEmpty[s]) continue
              const e = parent.edge[row + s]
              const req = e + gap - left[s]
              if (req > x) x = req
              sumE += e
              cnt++
            }
            if (x + w > d.L) continue
            const rough = x + w + skyBias * (x - (cnt ? sumE / cnt : 0))
            const last = rcands.length ? rcands[rcands.length - 1] : null
            if (last && row - last.row < Math.max(2, ns >> 2)) {
              if (rough < last.rough) rcands[rcands.length - 1] = { x, row, rough }
            } else rcands.push({ x, row, rough })
          }
          rcands.sort((a, b) => a.rough - b.rough)
          const take = Math.min(rcands.length, 3)
          for (let k = 0; k < take; k++) {
            const { x, row, rough } = rcands[k]
            let waste = 0, contact = 0, frags = 0, prevGap = false, rise = 0, cnt = 0
            for (let s = 0; s < ns; s++) {
              if (nonEmpty && !nonEmpty[s]) continue
              const e = parent.edge[row + s]
              const sp = x + left[s] - e - gap
              if (sp < 3) contact++
              if (sp > 3 && !prevGap) frags++
              prevGap = sp > 3
              if (sp > 0) waste += sp * (sp < 20 ? 1.5 : 1)
              rise += x + right[s] - e
              cnt++
            }
            const bot = row > 0 ? Math.abs(x + right[0] - parent.edge[row - 1]) : 0
            const top = row + ns < rows ? Math.abs(x + right[ns - 1] - parent.edge[row + ns]) : 0
            const cost = rough + (cnt ? (1.2 * waste - 14 * contact) / cnt : 0) + 0.07 * (bot + top) + 4 * frags
            moves.push({ isPair, payload, x, row, cost, rise, w })
          }
        }

        if (grp.paired) {
          for (const p of plist) evalCand(p.left, p.right, p.nonEmpty, p.w, p.h, true, p)
        } else {
          for (const v of vlist) {
            const sl = shape(grp.t, v)
            evalCand(sl.left, sl.right, null, v.w, v.h, false, v)
          }
        }
        moves.sort((a, b) => a.cost - b.cost)

        const sigs = new Set()
        const maxKeep = Math.min(3, width)
        for (const mv of moves) {
          const sig = ((mv.row / 12) | 0) * 1000 + Math.round(mv.w / 10)
          if (sigs.has(sig)) continue
          sigs.add(sig)
          const edge = parent.edge.slice()
          const placed = parent.placed.slice()
          if (mv.isPair) {
            const p = mv.payload
            for (let s = 0; s < p.right.length; s++) if (p.nonEmpty[s]) edge[mv.row + s] = mv.x + p.right[s]
            const pid = nextPairId++
            placed.push({ t: grp.t, v: p.va, x: mv.x, row: mv.row + p.offRowA, pair: pid })
            placed.push({ t: grp.t, v: p.vb, x: mv.x + p.dx, row: mv.row + p.offRowB, pair: pid })
          } else {
            const v = mv.payload, sl = shape(grp.t, v)
            for (let s = 0; s < sl.right.length; s++) if (sl.bands[s].length) edge[mv.row + s] = mv.x + sl.right[s]
            placed.push({ t: grp.t, v, x: mv.x, row: mv.row, pair: 0 })
          }
          const end = Math.max(parent.end, mv.x + mv.w)
          const area = parent.area + mv.rise * pitch
          const loss = area / d.W + end * 0.2 + mv.cost * 0.045 + parent.missed * d.L
          next.push({ edge, placed, missed: parent.missed, area, end, loss })
          stats.beam++
          if (sigs.size >= maxKeep) break
        }
        if (!sigs.size) {
          next.push({ ...parent, missed: parent.missed + (grp.paired ? 2 : 1), loss: parent.loss + d.L })
        }
      }
      next.sort((a, b) => a.loss - b.loss)
      beam = next.slice(0, width)
    }

    if (!beam.length) return { n: 0, st: null }
    const top = beam[0]
    let st = createState()
    for (const pr of top.placed) {
      st.add(pr.t, pr.v, pr.x, pr.row, { hole: false, pair: pr.pair })
      if (pr.pair) stats.pairUses++
    }
    st.recomputeMaxX()

    let curN = initN
    for (const t of majorLayers) curN = Math.min(curN, Math.floor((st.counts.get(t) || 0) / t.quantity))
    stats.seeded = curN
    if (curN <= 0 || (currentBestN > 0 && curN <= currentBestN)) return { n: 0, st: null }

    const beamHierarchy = majorLayers.concat(fillLayers)
    evictFrontier(st, beamHierarchy, majorLayers.length - 1, curN)

    if (currentBestN > 0 && curN === currentBestN + 1) {
      // Pre-fill continuous squeeze on major panels (removes 2mm slab slack in ~15ms!)
      if (top.missed === 0 && !expired()) {
        const gain = exactContinuousCompact(st, Math.min(deadline, performance.now() + 120), true)
        if (gain > 0.5) stats.contGainMm += gain
      }
      let missingFill = []
      for (const tk of fillLayers) {
        if (expired()) return { n: 0, st: null }
        const fillCostMode = longStripSet.has(tk) ? 1 : 0
        const hintsK = new Map()
        const need = curN * tk.quantity
        for (let c = 0; c < need && !expired(); c++) {
          let cand = st.probe(tk, baseViewsByType.get(tk), 1, d.L, fillCostMode, hintsK)
          if (!cand && !expired()) cand = st.probe(tk, extViewsByType.get(tk), 1, d.L, fillCostMode)
          if (!cand && useDiag && !expired()) cand = st.probe(tk, diagViewsByType.get(tk), 2, d.L, fillCostMode)
          if (cand) st.add(tk, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
          else {
            for (let r = c; r < need; r++) missingFill.push(tk)
            break
          }
        }
      }
      if (missingFill.length) {
        if (missingFill.length <= 24 && !expired()) {
          const postGain = exactContinuousCompact(st, Math.min(deadline, performance.now() + 120), true)
          if (postGain > 0.5) stats.contGainMm += postGain
          const still = [], failedT = new Set()
          for (const tk of missingFill) {
            if (failedT.has(tk) || expired()) { still.push(tk); continue }
            const cm = longStripSet.has(tk) ? 1 : 0
            let cand = st.probe(tk, extViewsByType.get(tk), 1, d.L, cm)
            if (!cand && useDiag && !expired()) cand = st.probe(tk, diagViewsByType.get(tk), 2, d.L, cm)
            if (cand) st.add(tk, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
            else { failedT.add(tk); still.push(tk) }
          }
          missingFill = still
        }
        if (missingFill.length && missingFill.length <= 24 && !expired()) {
          const res = tryGlobalExpand(st, missingFill, Math.min(deadline, performance.now() + 600))
          if (res.ok) { st = res.st; missingFill = [] }
          else return { n: 0, st: null, near: { st: res.st, missing: res.missing, energy: res.energy } }
        }
        if (missingFill.length) return { n: 0, st: null }
      }
    } else {
      for (let h = majorLayers.length; h < beamHierarchy.length; h++) {
        if (expired() || curN <= 0) return { n: 0, st: null }
        const tk = beamHierarchy[h], qk = tk.quantity
        const fillCostMode = longStripSet.has(tk) ? 1 : 0
        const hintsK = new Map()
        while ((st.counts.get(tk) || 0) < curN * qk && !expired()) {
          let cand = st.probe(tk, baseViewsByType.get(tk), 1, d.L, fillCostMode, hintsK)
          if (!cand && !expired()) cand = st.probe(tk, extViewsByType.get(tk), 1, d.L, fillCostMode)
          if (cand) { st.add(tk, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices }); continue }
          const placedSets = Math.floor((st.counts.get(tk) || 0) / qk)
          const gapSets = curN - placedSets
          const drop = gapSets >= 6 ? Math.max(1, Math.floor(gapSets / 3)) : 1
          curN -= drop
          if (curN <= 0 || (currentBestN > 0 && curN <= currentBestN)) return { n: 0, st: null }
          const minEvictX = evictFrontier(st, beamHierarchy, h, curN)
          for (const [v, arr] of hintsK.entries()) {
            const clamp = Math.max(0, minEvictX - v.w - gap - 2)
            for (let r = 0; r < arr.length; r++) if (arr[r] > clamp) arr[r] = clamp
          }
        }
        if ((st.counts.get(tk) || 0) < curN * qk) return { n: 0, st: null }
      }
    }

    for (const t of beamHierarchy) if ((st.counts.get(t) || 0) < curN * t.quantity) return { n: 0, st: null }
    return { n: curN, st }
  }

  // ======================== Skyline & Core 4-Phase HFPR ========================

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
        const meta = { hole: orig.hole, pair: orig.pair, choices: orig.choices }
        if (orig.continuous) st.addContinuous(orig.t, orig.v, orig.x, orig.y, meta)
        else st.add(orig.t, orig.v, orig.x, orig.row, meta)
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
        for (const it of saved) {
          const meta = { hole: it.hole, pair: it.pair, choices: it.choices }
          if (it.continuous) st.addContinuous(it.t, it.v, it.x, it.y, meta)
          else st.add(it.t, it.v, it.x, it.row, meta)
        }
        st.activeMaxX = beforeMaxX
      }
    }
  }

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
      const cm = longStripSet.has(t) ? 1 : costMode
      for (let c = 0; c < t.quantity; c++) {
        if (expired()) return null
        let cand = trial.probe(t, extViewsByType.get(t), 2, d.L, cm)
        if (!cand) cand = trial.probe(t, fineViewsByType.get(t), 1, d.L, cm)
        if (!cand) return null
        trial.add(t, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
      }
    }
    trial.recomputeMaxX()
    stats.upwardGains++
    return trial
  }

  function buildHierarchy(rankMode, deferStrips, jitter) {
    if (rankMode === 4) {
      // Ascending-Major order (non-strip majors ascending by unit area, then strips & small fillers descending)
      const majors = [], rest = []
      for (const t of types) {
        if (majorSet.has(t) && !(deferStrips && longStripSet.has(t))) majors.push(t)
        else rest.push(t)
      }
      majors.sort((a, b) => a.area - b.area)
      rest.sort((a, b) => b.area - a.area)
      return majors.concat(rest)
    }
    const score = new Map()
    let minMajorScore = Infinity
    for (const t of types) {
      let base = t.area * t.quantity
      if (rankMode === 1) base = t.area
      else if (rankMode === 2) base = t.area * t.quantity * (1 + 0.35 * Math.max(t.variants[0].w, t.variants[0].h) / d.W)
      const sc = jitter ? base * (0.84 + rand() * 0.32) : base
      score.set(t, sc)
      if (majorSet.has(t) && !longStripSet.has(t) && sc < minMajorScore) minMajorScore = sc
    }
    if (deferStrips && Number.isFinite(minMajorScore)) {
      let idx = 0
      for (const t of types) {
        if (longStripSet.has(t) && score.get(t) >= minMajorScore) {
          score.set(t, minMajorScore * 0.99 - 1e-3 * (++idx))
        }
      }
    }
    return types.slice().sort((a, b) => score.get(b) - score.get(a))
  }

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
          const cm = longStripSet.has(t) ? 1 : 0
          const cand = work.probe(t, useFine ? fineViewsByType.get(t) : extViewsByType.get(t), stride, d.L, cm, hintsMap)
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
    for (let iter = 0; iter < 18 && workMiss.length && !burstExpired(); iter++) {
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
      const removeN = Math.min(trial.items.length, iter < 6 ? 3 + Math.floor(rand() * 5) : 7 + Math.floor(rand() * 7))
      const trialMiss = workMiss.slice()
      for (let r = 0; r < removeN; r++) {
        trialMiss.push(ranked[r].it.t)
        trial.removeByUid(ranked[r].it.uid)
      }
      const afterMiss = fillMissing(trial, trialMiss, iter % 2 ? 1 : 2, iter >= 6)
      if (!afterMiss) break

      const nextE = energy(afterMiss), temp = 0.15 * Math.pow(0.02, iter / 17)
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
      emit(makeSnapshot((bestN === 1 && methodName === 'hfpr_anchor') || attempt === 0 ? 'base' : 'gain'))
      return true
    }

    function maybePing() {
      const e = elapsed()
      if (e - lastPing > 0.25) {
        lastPing = e
        emit({ phase: 'search', stats: structuredClone(stats), attempt, n: bestN, elapsed: e })
      }
    }

    // ---- STRATEGY 0: Block Strategy ----
    // Sub-mode A: Interlocking Macro-Tile + Sub-mode B: Hexagonal Honeycomb Circle Lattice
    if (!expired() && upper > 0) {
      const blk = runBlockStrategy(Math.min(deadline, performance.now() + 300))
      stats.blockN = blk.n
      if (blk.n > bestN && blk.st) tryCommit(blk.st, blk.n, 'hfpr_block')
    }

    // Sub-mode C: Block Strategy — Periodic Lane Motif Tiling (AA/AB/BA/ABA/BAB + Concave Spoon-Nesting!)
    const hasCircles = types.some(t => t.radius)
    let periodicTrial = 0
    if (!hasCircles && upper <= 120 && !expired() && bestN < upper) {
      const totalMs = Math.max(500, deadline - startTime)
      const pBudgetMs = Math.min(6000, Math.floor(totalMs * 0.38))
      const pDeadline = Math.min(deadline, performance.now() + pBudgetMs)
      const jumpTarget = Math.max(bestN + 1, Math.min(upper, Math.floor(0.77 * upper)))
      let failsAtTarget = 0, jumped = false
      while (failsAtTarget < 6 && !expired() && performance.now() < pDeadline && bestN < upper) {
        const targetN = !jumped ? jumpTarget : (bestN + 1)
        jumped = true
        if (targetN > upper) break
        const cfgId = periodicTrial % 12
        periodicTrial++
        const pSt = runPeriodicMotifTrial(targetN, cfgId, pDeadline)
        if (pSt && tryCommit(pSt, targetN, 'hfpr_block')) {
          stats.blockN = Math.max(stats.blockN, targetN)
          failsAtTarget = 0
          while (bestN < upper && !expired() && performance.now() < pDeadline) {
            const climbSt = runPeriodicMotifTrial(bestN + 1, cfgId, pDeadline)
            if (climbSt && tryCommit(climbSt, bestN + 1, 'hfpr_block')) {
              stats.blockN = Math.max(stats.blockN, bestN)
              continue
            }
            break
          }
          maybePing()
          continue
        }
        failsAtTarget++
        maybePing()
      }
    }

    const configs = [
      { rankMode: 0, costMode: 0, seedMode: 0, usePairs: true,  useDiag: false, deferStrips: false, stride: 2, skyBias: 0.55, tag: 'hfpr' },
      { rankMode: 4, costMode: 0, seedMode: 2, usePairs: true,  useDiag: true,  deferStrips: true,  stride: 1, skyBias: 2.00, tag: 'hfpr_diag' },
      { rankMode: 1, costMode: 0, seedMode: 0, usePairs: true,  useDiag: false, deferStrips: false, stride: 2, skyBias: 0.35, tag: 'hfpr' },
      { rankMode: 0, costMode: 0, seedMode: 1, usePairs: false, useDiag: false, deferStrips: false, stride: 2, skyBias: 0.80, tag: 'hfpr' },
      { rankMode: 0, costMode: 0, seedMode: 2, usePairs: true,  useDiag: true,  deferStrips: true,  stride: 2, skyBias: 1.25, tag: 'hfpr_diag' },
      { rankMode: 0, costMode: 0, seedMode: 0, usePairs: true,  useDiag: false, deferStrips: true,  stride: 2, skyBias: 0.50, tag: 'hfpr' },
      { rankMode: 1, costMode: 0, seedMode: 2, usePairs: true,  useDiag: false, deferStrips: true,  stride: 2, skyBias: 0.75, tag: 'hfpr' },
      { rankMode: 0, costMode: 1, seedMode: 1, usePairs: false, useDiag: false, deferStrips: false, stride: 2, skyBias: 0.50, tag: 'hfpr' },
      { rankMode: 2, costMode: 0, seedMode: 0, usePairs: true,  useDiag: false, deferStrips: false, stride: 1, skyBias: 0.75, tag: 'hfpr' },
      { rankMode: 3, costMode: 0, seedMode: 2, usePairs: true,  useDiag: true,  deferStrips: true,  stride: 2, skyBias: 1.50, tag: 'hfpr_diag' },
      { rankMode: 3, costMode: 0, seedMode: 0, usePairs: true,  useDiag: false, deferStrips: false, stride: 2, skyBias: 0.65, tag: 'hfpr' },
    ]

    let nearMem = [], nearTarget = 0, lastCompactedN = -1
    for (let pass = 0; !expired() && bestN < upper; pass++) {
      const cfg = configs[pass % configs.length]
      const jitter = pass >= configs.length || cfg.rankMode === 3
      attempt++; stats.restarts++
      const hierarchy = buildHierarchy(cfg.rankMode, cfg.deferStrips, jitter)
      const K = hierarchy.length
      let initN = (cfg.seedMode === 2 && bestN > 0)
        ? Math.min(upper, bestN + 1)
        : ((pass === 0 || bestN < Math.floor(0.65 * effUpper))
            ? effUpper
            : Math.min(upper, bestN + 3))
      initN = Math.min(upper, Math.max(initN, bestN + 1))

      if (cfg.seedMode === 2) {
        const res = runBeamHFPR(hierarchy, initN, cfg.useDiag, cfg.deferStrips, cfg.stride, cfg.skyBias, bestN)
        if (res.n > bestN && res.st && tryCommit(res.st, res.n, cfg.tag)) {
          nearMem = []; nearTarget = bestN + 1
          while (bestN < upper && !expired()) {
            const nxt = runBeamHFPR(hierarchy, bestN + 1, cfg.useDiag, cfg.deferStrips, cfg.stride, cfg.skyBias, bestN)
            if (nxt.n > bestN && nxt.st && tryCommit(nxt.st, nxt.n, cfg.tag)) {
              nearMem = []; nearTarget = bestN + 1
              continue
            }
            if (nxt.near && nxt.near.missing.length && nxt.near.energy < 0.85) {
              nearMem.push(nxt.near)
              nearMem.sort((a, b) => a.energy - b.energy)
              if (nearMem.length > 3) nearMem.length = 3
            }
            break
          }
        } else if (res.near && res.near.missing.length && res.near.energy < 0.85 && initN === bestN + 1) {
          if (nearTarget !== initN) { nearMem = []; nearTarget = initN }
          nearMem.push(res.near)
          nearMem.sort((a, b) => a.energy - b.energy)
          if (nearMem.length > 3) nearMem.length = 3
        }
      } else {
        // ---- Classic 4-Phase HFPR ----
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

        // Phase 1B: First-Set Anchor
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

        // Phase 2 & 3: Stage-by-Stage Balancing + Frontier Eviction + Rearrange
        let completedAll = curN > 0
        for (let h = 1; h < K && completedAll; h++) {
          if (expired() || curN <= 0) { completedAll = false; break }
          const tk = hierarchy[h], qk = tk.quantity
          const vlist = fastVars(tk)
          const stageCostMode = (cfg.deferStrips && longStripSet.has(tk)) ? 1 : cfg.costMode
          let trySky = cfg.seedMode === 0 && majorSet.has(tk) && !(cfg.deferStrips && longStripSet.has(tk))
                       && cfg.usePairs && getPairs(tk, cfg.useDiag).length > 0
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
              let cand = st.probe(tk, vlist, cfg.stride, d.L, stageCostMode, hintsK)
              if (!cand) cand = st.probe(tk, extViewsByType.get(tk), 2, d.L, stageCostMode)
              if (cand) {
                st.add(tk, cand.v, cand.x, cand.row, { hole: true, choices: cand.choices })
                ok = true
              }
            }
            if (ok) continue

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

          if ((majorSet.has(tk) || h === K - 1) && !expired()) {
            let beforeX = st.activeMaxX
            rearrange(st, h === K - 1 ? 8 : 5, h === K - 1 ? 2 : 1)
            const maxProbes = h === K - 1 ? 2 : 1
            for (let pr = 0; pr < maxProbes && curN < upper && !expired(); pr++) {
              if (pr > 0 && st.activeMaxX >= beforeX - 0.5) break
              const up = tryUpwardProbe(st, hierarchy, h, cfg.costMode)
              if (up) { st = up; curN++; beforeX = st.activeMaxX }
              else break
            }
          }
          maybePing()
        }

        if (completedAll && curN > bestN) {
          tryCommit(st, curN, cfg.tag)
        }
      }
      maybePing()

      // Also probe remaining Periodic Lane Motif configs (iter 6..11) on bestN + 1!
      if (!hasCircles && upper <= 120 && pass >= 2 && (pass % 2 === 0) && periodicTrial < 12 && bestN < upper && !expired()) {
        const pSt = runPeriodicMotifTrial(bestN + 1, periodicTrial++, Math.min(deadline, performance.now() + 450))
        if (pSt && tryCommit(pSt, bestN + 1, 'hfpr_block')) {
          stats.blockN = Math.max(stats.blockN, bestN)
          nearMem = []; nearTarget = bestN + 1
        }
      }

      // ---- UPGRADE #2 + #4: Exact Continuous Vector Compaction + Immediate +1 Probe ----
      if (bestState && bestN !== lastCompactedN && bestN < upper && !expired()) {
        lastCompactedN = bestN
        const compacted = bestState.clone()
        const savedMm = exactContinuousCompact(compacted, Math.min(deadline, performance.now() + 280), false)
        if (savedMm > 1.0 && !expired()) {
          const checkExp = exportFromState(compacted, bestN)
          if (checkExp) {
            bestState = compacted
            bestPlacements = checkExp.placements
            bestTrace = checkExp.trace
            stats.contGainMm += savedMm
            const expMiss = hierarchy.flatMap(t => Array(t.quantity).fill(t))
            const expRes = tryGlobalExpand(bestState, expMiss, Math.min(deadline, performance.now() + 300))
            if (expRes.ok && tryCommit(expRes.st, bestN + 1, 'hfpr_expand')) {
              nearMem = []; nearTarget = bestN + 1
            }
          }
        }
      }

      // ---- PHASE 4: Global ALNS-Rearrange + Upward Expansion (n_best -> n_best + 1) ----
      if (bestState && !expired() && bestN < upper) {
        const targetN = bestN + 1
        if (nearTarget !== targetN) { nearMem = []; nearTarget = targetN }
        const burstMs = pass < 2 ? 250 : 350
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
