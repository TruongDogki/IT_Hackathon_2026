// V4 uses V3's conservative 2 mm bands and final polygon checker.
// Each motif stores the envelope of its members, not just a bounding box.
function createV4(d,types,api,stats,deadline){
  const {shape,orientations,diagonal,fill,major,rows,pitch,gap}=api
  const expired=()=>performance.now()>=deadline
  const tried=new Set()
  const library=new Map(), singles=new Map()
  const ordered=types.slice().sort((a,b)=>b.area-a.area)
  const ids=new Map(ordered.map((t,i)=>[t,i]))
  const log=stats.v4={trials:0,motifs:0,mixed:0,triples:0,repeats:0,shifted:0,completed:0}

  function unit(t){
    if(singles.has(t))return singles.get(t)
    const seen=new Set(),list=[]
    for(const v of [...orientations(t),...diagonal(t)]){
      const key=Math.round(v.angle*1e6)
      if(seen.has(key)||v.h>d.W||v.w>d.L)continue
      seen.add(key)
      const {left,right}=shape(t,v)
      list.push(rate({w:v.w,h:v.h,left,right,parts:[{t,v,x:0,row:0}],area:t.area}))
    }
    singles.set(t,list)
    return list
  }

  function rate(m){
    // Horizontal translation at which every occupied slice clears the last copy.
    let step=0
    for(let j=0;j<m.left.length;j++)step=Math.max(step,m.right[j]-m.left[j]+gap)
    m.step=step
    m.cost=(step*.8+m.w*.2)*(m.h+pitch)/m.area
    return m
  }

  function join(a,b,dy,limit,best){
    const ar=Math.max(0,-dy),br=Math.max(0,dy)
    const h=Math.max(ar*pitch+a.h,br*pitch+b.h)
    if(h>d.W)return
    const end=Math.min(a.left.length+ar,b.left.length+br)
    let x=0,cross=-Infinity
    for(let j=Math.max(ar,br);j<end;j++){
      x=Math.max(x,a.right[j-ar]+gap-b.left[j-br])
      if(stats.plus)cross=Math.max(cross,b.right[j-br]-a.left[j-ar])
    }
    const w=Math.max(a.w,b.w+x),area=a.area+b.area
    if(w>d.L||w*h>limit*area)return
    // On overlapping rows A lies to the left of B. The union's maximum
    // row span comes from one child or from B.right + x - A.left.
    // Reject dominated candidates before allocating their envelope arrays.
    if(stats.plus){
      const score=(Math.max(a.step,b.step,cross+x+gap)*.8+w*.2)*(h+pitch)/area
      if(score>(best.get(Math.round(h/10))?.cost??Infinity)+1e-10)return
    }
    const length=Math.max(a.left.length+ar,b.left.length+br)
    const left=new Float64Array(length),right=new Float64Array(length)
    for(let j=0;j<length;j++){
      left[j]=Math.min(a.left[j-ar]??Infinity,(b.left[j-br]??Infinity)+x)
      right[j]=Math.max(a.right[j-ar]??-Infinity,(b.right[j-br]??-Infinity)+x)
    }
    const parts=a.parts.map(p=>({...p,row:p.row+ar}))
    parts.push({...b.parts[0],x,row:br})
    return rate({parts,left,right,h,w,area})
  }

  // Keep multiple height classes so a slightly looser motif can fit a short lane.
  function patterns(a,b,c){
    const key=[a,b,c].map(t=>ids.get(t)).join('/')
    if(library.has(key))return library.get(key)
    const bases=c?patterns(a,b):unit(a), additions=unit(c||b)
    const best=new Map()
    for(const u of bases){
      if(expired())return []
      for(const v of additions){
        if(Math.min(u.h,v.h)<.56*Math.max(u.h,v.h))continue
        const delta=Math.round((u.h-v.h)/pitch)
        const shift=Math.max(1,Math.round(Math.min(u.h,v.h)*.08/pitch))
        for(const dy of new Set([0,delta,Math.round(delta/2),shift,-shift])){
          const m=join(u,v,dy,2.1,best)
          if(!m)continue
          const bin=Math.round(m.h/10)
          if(!best.has(bin)||best.get(bin).cost>m.cost)best.set(bin,m)
        }
      }
    }
    const list=[...best.values()].sort((x,y)=>x.cost-y.cost).slice(0,8)
    log.motifs+=list.length
    library.set(key,list)
    return list
  }

  // Leftward difference constraints from adjacent occupied intervals in every band.
  // Preserve their order. Relaxing the entire graph propagates slack through chains.
  function compact(placed){
    const grid=Array.from({length:rows},()=>[])
    const constraints=placed.map(()=>new Map())
    for(const [i,a] of placed.entries()){
      const {bands}=shape(a.t,a.v)
      for(let j=0;j<bands.length;j++){
        for(let z=0;z<bands[j].length;z+=2)
          grid[a.row+j].push({i,l:bands[j][z],r:bands[j][z+1]})
      }
    }
    for(const line of grid){
      line.sort((a,b)=>placed[a.i].x+a.l-placed[b.i].x-b.l)
      for(let j=1;j<line.length;j++){
        const a=line[j-1],b=line[j]
        if(a.i===b.i)continue
        const deps=constraints[b.i]
        deps.set(a.i,Math.max(deps.get(a.i)??-Infinity,a.r+gap-b.l))
      }
    }
    const order=placed.map((_,i)=>i).sort((i,j)=>placed[i].x-placed[j].x)
    const old=placed.map(a=>a.x)
    for(let pass=0;pass<6&&!expired();pass++){
      let moved=false
      for(const i of order){
        let x=0
        for(const [j,w] of constraints[i])x=Math.max(x,placed[j].x+w)
        if(x<placed[i].x-1e-7){placed[i].x=x;moved=true}
      }
      if(!moved)break
    }
    placed.forEach((a,i)=>{if(old[i]-a.x>.001)log.shifted++})
  }

  function frame(k,iteration,rank=0){
    // A fixed target and phase generate exactly the same layout. Skip duplicate work.
    const signature=k+'/'+(iteration%12)+'/'+rank
    if(tried.has(signature))return null
    tried.add(signature)
    log.trials++
    const placed=[],missing=[],edge=new Float64Array(rows).fill(-gap)
    const count=new Map(ordered.map(t=>[t,k*t.quantity]))
    const heavy=ordered.filter(t=>major.has(t)&&t.area>=ordered[0].area*.12)
    if(rank===1)heavy.sort((a,b)=>b.area*b.quantity-a.area*a.quantity)
    if(rank===2)heavy.sort((a,b)=>Math.max(b.variants[0].h,b.variants[0].w)-Math.max(a.variants[0].h,a.variants[0].w))
    if(rank===3&&heavy.length>1)heavy.push(heavy.shift())
    if(!rank&&iteration%3===2)heavy.reverse()
    const cap=[5,3,8,2][iteration%4]
    let serial=0
    for(const a of heavy){
      const partners=heavy.filter(b=>b!==a&&count.get(b)>0).slice(0,3)
      const pool=[...unit(a),...patterns(a,a)]
      for(const b of partners){
        pool.push(...patterns(a,b),...patterns(b,a))
        if(iteration%3!==2)pool.push(...patterns(a,b,a),...patterns(b,a,b))
      }
      for(const m of pool){
        m.need=new Map()
        for(const p of m.parts)m.need.set(p.t,1+(m.need.get(p.t)||0))
      }
      while(count.get(a)>0&&!expired()){
        let win=null
        const breaks=[]
        for(let r=1;r<rows;r++)if(Math.abs(edge[r]-edge[r-1])>10)breaks.push(r)
        for(const m of pool){
          if(expired())return null
          let max=cap
          for(const [t,n] of m.need)max=Math.min(max,Math.floor(count.get(t)/n))
          if(!max)continue
          const last=Math.floor((d.W-m.h)/pitch)
          const starts=new Set([0,last])
          for(const r of breaks){
            if(r<=last)starts.add(r)
            const below=r-m.left.length
            if(below>=0&&below<=last)starts.add(below)
          }
          for(const row of starts){
            let x=0,previous=0
            for(let j=0;j<m.left.length;j++){
              const e=edge[row+j]
              x=Math.max(x,e+gap-m.left[j]);previous+=e
            }
            const repeats=Math.min(max,1+Math.floor((d.L-x-m.w)/m.step))
            if(repeats<1)continue
            const dx=x+(repeats-1)*m.step
            let rise=0
            for(const v of m.right)rise+=dx+v
            const cost=(rise-previous)*pitch/(m.area*repeats)
              +[.24,.48,.12,.35][iteration%4]*(dx+m.w)/d.L
              +.035/(m.parts.length*repeats)
            if(!win||cost<win.cost)win={m,x,row,repeats,cost}
          }
        }
        if(!win)break
        const {m,x,row,repeats}=win
        for(let r=0;r<repeats;r++){
          const pair=m.parts.length>1?++serial:0
          if(m.need.size>1)log.mixed++
          if(m.parts.length===3)log.triples++
          if(r)log.repeats++
          for(const p of m.parts){
            const copy=k*p.t.quantity-count.get(p.t)
            count.set(p.t,count.get(p.t)-1)
            placed.push({t:p.t,copy,v:p.v,x:x+r*m.step+p.x,row:row+p.row,y:(row+p.row)*pitch,pair})
          }
        }
        for(let j=0;j<m.right.length;j++)edge[row+j]=x+(repeats-1)*m.step+m.right[j]
      }
    }
    if(expired())return null
    for(const t of ordered)for(let i=count.get(t);i>0;i--)missing.push({t,copy:k*t.quantity-i})
    compact(placed)
    return {placed,missing}
  }
  function search(k,iteration){
    const state=frame(k,iteration)
    if(!state)return null
    const result=fill(state,1,false)
    if(!result)return null
    log.completed++
    if(result.missing.length)return null
    return result.placed
  }
  function repairPair(a,b,grid,until){
    // Reuse only cached shapes so an ALNS burst cannot start a full pair search.
    const options=[]
    for(const [u,v] of [[a,b],[b,a]]){
      const key=[u,v,undefined].map(t=>ids.get(t)).join('/')
      for(const m of (library.get(key)||[]).slice(0,3)){
        if(!m.slices){
          const bands=Array.from(m.left,(l,j)=>[l,m.right[j]])
          m.slices={bands,order:bands.map((_,i)=>i).sort((i,j)=>m.right[j]-m.left[j]-m.right[i]+m.left[i])}
        }
        options.push(m)
      }
    }
    if(!options.length)return null
    const move=api.probe(grid,{t:a},2,false,d.L,until,options)
    if(!move)return null
    return move.v.parts.map(p=>({...p,x:move.x+p.x,row:move.row+p.row,y:(move.row+p.row)*pitch}))
  }
  return {search,frame,compact,repairPair}
}
if(typeof module!=='undefined')module.exports=createV4
