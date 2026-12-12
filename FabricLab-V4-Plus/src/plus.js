// V4+ shares a band index between V4 motifs and HFPR-style progressive rollback.
// No learned weights, bandit or model. All geometry uses mm and integer strip rows.
function createPlus(d,types,v4,tools,stats,deadline){
  const {index,probe,shape,gap,orientations,diagonal}=tools
  const log=stats.plus={frames:0,rollbacks:0,removed:0,split:0,repacked:0,
    remembered:0,resumes:0,probes:0,gains:0,rollbackWins:0}
  const area=types.reduce((s,t)=>s+t.area*t.quantity,0)
  const qty=types.reduce((s,t)=>s+t.quantity,0)
  const memory=[]
  let turn=0,serial=0

  // Widths computed by index() are safe upper bounds after insertion. A removal
  // can open a previously rejected position, so refresh rows and reset all hints.
  function live(placed){
    const grid=index(placed)
    const counts=new Map(types.map(t=>[t,0]))
    for(const p of placed)counts.set(p.t,counts.get(p.t)+1)
    function remove(items){
      if(!items.length)return
      const gone=new Set(items),touch=new Set(),groups=new Set()
      for(const a of items){
        if(a.pair)groups.add(a.pair)
        counts.set(a.t,counts.get(a.t)-1)
        const h=shape(a.t,a.v).bands.length
        for(let r=a.row;r<a.row+h;r++)touch.add(r)
      }
      grid.starts.clear()
      for(const r of touch){
        const line=grid.grid[r]
        let end=-gap,free=0,k=0
        for(const span of line)if(!gone.has(span.a)){
          line[k++]=span
          free=Math.max(free,span.lo-end-2*gap)
          end=Math.max(end,span.hi)
        }
        line.length=k
        grid.widths[r]=Math.max(free,d.L-end-gap)
      }
      let k=0
      for(const p of placed)if(!gone.has(p)){
        if(groups.has(p.pair))p.pair=0
        placed[k++]=p
      }
      placed.length=k
      log.split+=groups.size
      log.removed+=gone.size
    }
    function put(p){
      grid.add(p)
      placed.push(p)
      counts.set(p.t,counts.get(p.t)+1)
    }
    return {placed,grid,counts,remove,put}
  }

  function deficits(state,k){
    const need=[]
    for(const t of types)for(let i=state.counts.get(t);i<k*t.quantity;i++)need.push({t,copy:i})
    return need
  }

  function remember(k,state){
    if(!state.missing.length||state.missing.length>qty*2||!state.placed.length)return
    const energy=.65*state.missing.reduce((s,a)=>s+a.t.area,0)/area+.35*state.missing.length/qty
    if(memory.some(m=>m.k===k&&m.energy===energy&&m.placed.length===state.placed.length))return
    memory.push({k,energy,placed:state.placed.map(p=>({...p}))})
    memory.sort((a,b)=>a.energy-b.energy)
    memory.length=Math.min(3,memory.length)
    log.remembered++
  }

  function complete(s,k){
    // Reassign copy numbers after removals so every exported set is complete.
    const counts=new Map(types.map(t=>[t,0]))
    for(const p of s.placed){
      p.copy=counts.get(p.t)
      counts.set(p.t,p.copy+1)
    }
    if(types.some(t=>counts.get(t)!==k*t.quantity))return null
    return {n:k,placed:s.placed}
  }

  function rollback(s,k){
    // Only evict surplus copies. A partially evicted motif becomes individual pieces.
    const remove=[]
    for(const t of types){
      const surplus=s.counts.get(t)-k*t.quantity
      if(surplus>0)remove.push(...s.placed.filter(p=>p.t===t)
        .sort((a,b)=>b.x+b.v.w-a.x-a.v.w).slice(0,surplus))
    }
    s.remove(remove)
    log.rollbacks++
  }

  function insert(s,t,until,extra=false){
    if(performance.now()>=until)return false
    const item={t,copy:s.counts.get(t)}
    let p=probe(s.grid,item,1,false,d.L,until)
    if(!p&&extra&&performance.now()<until)
      p=probe(s.grid,item,1,false,d.L,until,[...orientations(t),...diagonal(t).slice(4)])
    if(!p)return false
    // Slot order for extra angles differs from the normal preview choices.
    p.choices=[]
    s.put(p)
    stats.insertions++
    return true
  }

  function balance(frame,k,min,until){
    const s=live(frame.placed)
    const order=types.slice().sort((a,b)=>b.area*b.quantity-a.area*a.quantity)
    for(const t of order){
      while(s.counts.get(t)<k*t.quantity){
        if(insert(s,t,until))continue
        if(performance.now()>=until)return null
        remember(k,{placed:s.placed,missing:deficits(s,k)})
        if(k<=min)return null
        const shortfall=k-Math.floor(s.counts.get(t)/t.quantity)
        k=Math.max(min,k-Math.max(1,Math.floor(shortfall/3)))
        rollback(s,k)
      }
    }
    return complete(s,k)
  }

  function build(n,limit,iteration){
    const target=Math.min(limit,Math.max(n+1,Math.floor(limit*.84)))
    const rank=iteration===0?0:1+(iteration-1)%3
    const frame=v4.frame(target,iteration,rank)
    if(!frame)return null
    log.frames++
    const result=balance(frame,target,Math.max(n+1,Math.floor(.72*limit)),deadline)
    if(result&&result.n<target)log.rollbackWins++
    if(result)stats.v4.completed++
    return result
  }

  function expand(n,incumbent){
    while(memory.some(m=>m.k<=n))memory.splice(memory.findIndex(m=>m.k<=n),1)
    const near=memory.filter(m=>m.k===n+1)
    const saved=near.length&&turn%3!==1?near[turn%near.length]:null
    const source=saved?saved.placed:incumbent
    if(!source?.length||source.some(p=>!Number.isInteger(p.row)||p.row*2!==p.y))return null
    if(saved)log.resumes++
    log.probes++
    const until=Math.min(deadline,performance.now()+240)
    const s=live(source.map(p=>({...p})))
    const pass=turn++
    if(pass%4!==0||saved){
      // Dismantle whole frontier clusters. Use different vertical regions on retries.
      const y=d.W*((pass*0.61803398875)%1)
      const score=p=>p.x+p.v.w-.45*Math.abs(y-p.y-p.v.h/2)
      const ranked=s.placed.slice().sort((a,b)=>score(b)-score(a))
      const tail=ranked.slice(0,2+pass%6)
      const groups=new Set(tail.map(p=>p.pair).filter(Boolean))
      s.remove(s.placed.filter(p=>tail.includes(p)||groups.has(p.pair)))
    }
    const missing=deficits(s,n+1).sort((a,b)=>b.t.area-a.t.area)
    // Rebuild a different pairing if two removed/missing pieces can share a pocket.
    if(pass%2&&missing.length>=2){
      const a=missing[0],j=missing.findIndex(b=>b.t!==a.t)
      if(j>0){
        const b=missing[j]
        const match=v4.repairPair(a.t,b.t,s.grid,until)
        if(match){
          const pair=100000+(++serial)
          for(const p of match)s.put({...p,pair,choices:[]})
          missing.splice(j,1);missing.shift()
          log.repacked++
        }
      }
    }
    if(pass%3===2)missing.sort((a,b)=>b.t.quantity*b.t.area-a.t.quantity*a.t.area)
    const blocked=new Set()
    for(const {t} of missing){
      if(performance.now()>=until)break
      if(!blocked.has(t)&&!insert(s,t,until,true))blocked.add(t)
    }
    const rest=deficits(s,n+1)
    if(rest.length){remember(n+1,{placed:s.placed,missing:rest});return null}
    return complete(s,n+1)
  }
  return {build,expand,remember}
}
if(typeof module!=='undefined')module.exports=createPlus
