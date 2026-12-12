// Factory scoped to a single test. All offsets are in mm except integer strip rows.
function createV3(d,types,api,stats,deadline,seed,plus=false){
  let tilt=false, tiltedTrials=0
  const {orientations,variants}=api
  const pitch=2, pad=.501, gap=1.001, rows=Math.ceil(d.W/pitch)+3
  const expired=()=>performance.now()>=deadline
  let random=seed>>>0
  const rand=()=>((random=(Math.imul(1664525,random)+1013904223)>>>0)/4294967296)
  const area=types.reduce((sum,t)=>sum+t.area*t.quantity,0)
  const qty=types.reduce((sum,t)=>sum+t.quantity,0)
  const pairs=new Map(),memory=[]
  Object.assign(stats,{beam:0,pairs:0,pairUses:0,uphill:0,compacted:0,missing:{},restarts:0})
  stats.arms.push({name:'Vật cản',count:0,reward:0})
  const major=new Set()
  let covered=0
  for(const t of types.slice().sort((a,b)=>b.quantity*b.area-a.quantity*a.area)){
    if(covered<.92*area||Math.max(t.variants[0].w,t.variants[0].h)>.65*d.W)major.add(t)
    covered+=t.quantity*t.area
  }

  // Project all edges crossing a padded slab, plus the interior at its midpoint.
  // Merging retains holes between disjoint arms of a concave shape.
  function shape(t,v){
    if(v.slices){stats.hits++;return v.slices}
    stats.misses++
    const c=Math.cos(v.angle),s=Math.sin(v.angle)
    const points=t.vertices?.map(([x,y])=>[c*x-s*y-v.minx,s*x+c*y-v.miny])
    const bands=[],left=[],right=[]
    for(let j=-1;j*pitch<v.h+pad;j++){
      const lo=j*pitch-pad,hi=(j+1)*pitch+pad,mid=(lo+hi)/2
      const spans=[],cross=[]
      if(t.radius){
        const r=t.radius,dy=Math.max(0,lo-r,r-hi)
        const dx=Math.sqrt(Math.max(0,r*r-dy*dy))
        spans.push([r-dx,r+dx])
      }else{
        for(let i=0;i<points.length;i++){
          let [x,y]=points[i],[u,w]=points[(i+1)%points.length]
          if(y>w){[x,u]=[u,x];[y,w]=[w,y]}
          if(y>hi||w<lo)continue
          const at=h=>x+(u-x)*(h-y)/(w-y)
          if(y<=mid&&w>mid)cross.push(at(mid))
          const a=y===w?x:at(Math.max(y,lo)),b=y===w?u:at(Math.min(w,hi))
          spans.push([Math.min(a,b),Math.max(a,b)])
        }
        cross.sort((a,b)=>a-b)
        for(let i=1;i<cross.length;i+=2)spans.push([cross[i-1],cross[i]])
      }
      spans.sort((a,b)=>a[0]-b[0])
      const band=[]
      for(const [a,b] of spans){
        if(!band.length||a>band.at(-1)+1e-8)band.push(a,b)
        else band[band.length-1]=Math.max(band.at(-1),b)
      }
      bands.push(band);left.push(band[0]);right.push(band.at(-1))
    }
    // Probe widest rows first to reject infeasible x positions cheaply.
    const order=bands.map((_,j)=>j).sort((a,b)=>right[b]-left[b]-right[a]+left[a])
    return v.slices={bands,left:Float64Array.from(left),right:Float64Array.from(right),order}
  }
  function angles(t,fine){
    if(!fine||t.radius)return t.variants
    if(!t.fine)t.fine=orientations(t).concat(variants(t,[-.5,.5,-.1,.1].flatMap(delta=>
      t.variants.map(v=>v.angle+delta*Math.PI/180))))
    return t.fine
  }
  function diagonal(t){
    if(t.radius)return t.variants
    return t.diagonal??=t.variants.concat(variants(t,[-3,3,-6,6,-9,9].flatMap(delta=>
      t.variants.map(v=>v.angle+delta*Math.PI/180))))
  }
  function pairVariants(a,b){
    const key=JSON.stringify([a.id,b.id,tilt])
    if(pairs.has(key))return pairs.get(key)
    const candidates=[]
    for(const va of tilt?diagonal(a):a.variants)for(const vb of tilt?diagonal(b):b.variants){
      if(expired()||va.h>d.W||vb.h>d.W||va.w>d.L||vb.w>d.L)continue
      const A=shape(a,va),B=shape(b,vb)
      let best=null
      const range=Math.floor(Math.min(va.h,vb.h)/pitch*.65)
      const stride=Math.max(1,Math.floor(range/14))
      for(let dy=-range;dy<=range;dy+=stride){
        let dx=0
        for(let i=Math.max(0,dy);i<Math.min(A.left.length,B.left.length+dy);i++)
          dx=Math.max(dx,A.right[i]+gap-B.left[i-dy])
        const h=Math.max(va.h,vb.h+dy*pitch)-Math.min(0,dy*pitch),w=Math.max(va.w,dx+vb.w)
        if(h>d.W||w>d.L)continue
        const loss=w*h
        if(!best||loss<best.loss)best={va,vb,dx,dy,w,h,loss}
      }
      if(best)candidates.push(best)
    }
    const result=candidates.sort((a,b)=>a.loss-b.loss).slice(0,6).map(p=>{
      const offsets=[[p.va,0,Math.max(0,-p.dy)],[p.vb,p.dx,Math.max(0,p.dy)]]
      const size=Math.max(...offsets.map(([v,x,r])=>r+v.slices.left.length))
      const left=new Float64Array(size).fill(Infinity),right=new Float64Array(size).fill(-Infinity)
      for(const [v,x,r] of offsets)for(let j=0;j<v.slices.left.length;j++){
        left[r+j]=Math.min(left[r+j],x+v.slices.left[j])
        right[r+j]=Math.max(right[r+j],x+v.slices.right[j])
      }
      return {...p,offsets,left,right}
    })
    stats.pairs+=result.length
    pairs.set(key,result)
    return result
  }

  // Score only local minima from the skyline sweep. Penalize dead space, rough
  // edges and disconnected gaps; reward contact with existing neighbours.
  function options(edge,item,mate,stride,weight){
    const result=[]
    const shapes=mate?pairVariants(item.t,mate.t):item.t.variants.filter(v=>v.w<=d.L&&v.h<=d.W)
      .map(v=>({v,w:v.w,h:v.h,...shape(item.t,v)}))
    for(const p of shapes){
      const {left,right,h,w}=p
      const candidates=[]
      for(let row=0;row*pitch+h<=d.W;row+=stride){
        let x=0,sum=0
        for(let j=0;j<left.length;j++){
          const e=edge[row+j]
          x=Math.max(x,e+gap-left[j]);sum+=e
        }
        if(x+w>d.L)continue
        const rough=x+w+weight*(x-sum/left.length)
        const last=candidates.at(-1)
        if(last&&row-last.row<Math.max(2,left.length/4)){
          if(rough<last.rough)candidates[candidates.length-1]={x,row,rough}
        }else candidates.push({x,row,rough})
      }
      candidates.sort((a,b)=>a.rough-b.rough)
      for(const {x,row,rough} of candidates.slice(0,3)){
        let waste=0,contact=0,fragments=0,prev=false,rise=0
        for(let j=0;j<left.length;j++){
          const e=edge[row+j],space=x+left[j]-e-gap
          if(space<3)contact++
          if(space>3&&!prev)fragments++
          prev=space>3
          waste+=Math.max(0,space)*(space<20?1.5:1)
          rise+=x+right[j]-e
        }
        const bottom=row?Math.abs(x+right[0]-edge[row-1]):0
        const top=row+right.length<rows?Math.abs(x+right.at(-1)-edge[row+right.length]):0
        const cost=rough+(waste*1.2-contact*14)/left.length+.07*(bottom+top)+4*fragments
        result.push({p,x,row,cost,rise})
      }
    }
    return result.sort((a,b)=>a.cost-b.cost)
  }

  function build(k,iteration){
    const groups=[],small=[]
    const sorted=types.slice().sort((a,b)=>b.area-a.area)
    const pairRound=tilt||iteration%3!==0
    const weight=tilt?2:[.45,1.25,.75,2][iteration%4]
    const stride=tilt?1:iteration%2?2:1
    for(const t of sorted){
      const {w,h}=t.variants[0]
      const heavy=major.has(t)&&(!tilt||Math.max(w,h)<8*Math.min(w,h)),count=k*t.quantity
      for(let i=0;i<count;i++){
        const item={t,copy:i}
        if(!heavy){small.push(item);continue}
        const mate=pairRound&&i+1<count&&!t.radius?{t,copy:++i}:null
        groups.push({item,mate,rank:t.area*(1+rand()*(iteration%4)*.18)})
      }
    }
    groups.sort((a,b)=>tilt?a.item.t.area-b.item.t.area:b.rank-a.rank)
    // Some restarts try pairs of different types instead of identical copies.
    if(tilt&&tiltedTrials%2===0){
      // Exchange partners only when the mixed footprint improves on both original pairs combined.
      const used=new Set()
      for(const a of groups){
        if(!a.mate||used.has(a)||expired())continue
        const x=a.item.t
        let win=null,gain=0
        for(const y of sorted.slice(0,5)){
          if(x===y||expired())continue
          const b=groups.find(g=>g.item.t===y&&g.mate&&!used.has(g))
          if(!b)continue
          const box=(u,v)=>pairVariants(u,v)[0]?.loss??Infinity
          const delta=box(x,x)+box(y,y)-box(x,y)-box(y,x)
          if(delta>gain){win=b;gain=delta}
        }
        if(win){
          const temp=a.mate;a.mate=win.mate;win.mate=temp
          used.add(a);used.add(win)
        }
      }
    }else if(!tilt&&iteration%4===3){
      for(let i=0;i<groups.length;i+=2){
        const a=groups[i],b=groups[i+1]
        if(a?.mate&&b?.mate&&a.item.t!==b.item.t)[a.mate,b.mate]=[b.mate,a.mate]
      }
    }
    let beam=[{edge:new Float64Array(rows).fill(-gap),placed:[],missing:[],loss:0,area:0,end:0}]
    for(let i=0;i<groups.length;i++){
      if(expired())return null
      const {item,mate}=groups[i]
      const width=i<18||i%16===0?4:1
      const next=[]
      for(const parent of beam){
        const moves=options(parent.edge,item,mate,stride,weight)
        const signatures=new Set()
        for(const move of moves){
          const {p,x,row,rise,cost}=move
          const sig=Math.floor(row/12)+'/'+Math.round(p.w/10)
          if(signatures.has(sig))continue
          signatures.add(sig)
          const edge=parent.edge.slice()
          for(let j=0;j<p.right.length;j++)edge[row+j]=x+p.right[j]
          const placed=parent.placed.slice()
          if(mate){
            stats.pairUses++
            p.offsets.forEach(([v,dx,dy],j)=>placed.push({...(j?mate:item),v,x:x+dx,row:row+dy,y:(row+dy)*pitch,pair:i+1}))
          }else placed.push({...item,v:p.v,x,row,y:row*pitch})
          const end=Math.max(parent.end,x+p.w),area=parent.area+rise*pitch
          const loss=area/d.W+end*.2+cost*.045+parent.missing.length*d.L
          next.push({edge,placed,missing:parent.missing,loss,area,end})
          stats.beam++
          if(signatures.size>=Math.min(3,width))break
        }
        if(!moves.length)next.push({...parent,missing:parent.missing.concat(mate?[item,mate]:[item]),loss:parent.loss+d.L})
      }
      beam=next.sort((a,b)=>a.loss-b.loss).slice(0,width)
    }
    const top=beam[0]
    return {placed:top.placed,missing:top.missing.concat(small)}
  }

  // Sorted horizontal occupancy lists. Empty slots for a moving interval [l,r]
  // satisfy x+r+gap <= next.left and x+l >= previous.right+gap.
  function index(placed){
    const grid=Array.from({length:rows},()=>[])
    function add(a){
      const bands=shape(a.t,a.v).bands
      for(let j=0;j<bands.length;j++){
        const line=grid[a.row+j],band=bands[j]
        for(let z=0;z<band.length;z+=2){
          const lo=band[z]+a.x,hi=band[z+1]+a.x
          let i=line.length
          while(i&&line[i-1].lo>lo)i--
          line.splice(i,0,{lo,hi,a})
        }
      }
    }
    for(const a of placed)add(a)
    return {grid,add,starts:new Map(),widths:grid.map(line=>{
      let free=0,x=-gap
      for(const a of line){free=Math.max(free,a.lo-x-2*gap);x=a.hi}
      return Math.max(free,d.L-x-gap)
    })}
  }
  function probe(idx,item,stride,fine=false,cap=d.L,until=deadline,views=null){
    let best=null,second=null
    const choices=[]
    const list=views||angles(item.t,fine)
    for(let slot=0;slot<list.length;slot++){
      const v=list[slot]
      if(v.h>d.W||v.w>cap)continue
      const {bands,order}=shape(item.t,v)
      let starts=idx.starts.get(v)
      if(!starts){starts=new Float64Array(rows);idx.starts.set(v,starts)}
      const first=order[0],probeWidth=bands[first][1]-bands[first][0]
      let local=null
      for(let row=0;row*pitch+v.h<=d.W;row+=stride){
        if(row%32===0&&performance.now()>=until)return null
        if(idx.widths[row+first]<probeWidth-1e-8)continue
        let x=starts[row],j=0
        const bound=Math.min(cap-v.w,local?.x??Infinity)
        while(x<=bound&&j<order.length){
          const r=order[j],band=bands[r],line=idx.grid[row+r]
          let jump=x
          for(let z=0;z<band.length;z+=2){
            const left=band[z],right=band[z+1]
            let lo=0,hi=line.length
            while(lo<hi){
              const mid=(lo+hi)>>1
              if(line[mid].hi+gap<=x+left+1e-8)lo=mid+1
              else hi=mid
            }
            if(lo<line.length&&line[lo].lo<x+right+gap-1e-8)
              jump=Math.max(jump,line[lo].hi+gap-left)
          }
          if(jump>x+1e-9){x=jump;j=0}else j++
        }
        starts[row]=x
        if(j===order.length&&x<=bound){
          const cost=x+v.w
          const cand={t:item.t,copy:item.copy,v,x,y:row*pitch,row,cost,hole:true,choices}
          if(!best||cost<best.cost){
            if(best&&Math.abs(best.row-row)*pitch>v.h*.5)second=best
            best=cand
          }else if(Math.abs(row-best.row)*pitch>v.h*.5&&(!second||cost<second.cost))second=cand
          local={x,y:row*pitch,cost}
          if(x===0)break
        }
      }
      choices[slot]=local
    }
    if(best)best.regret=second?second.cost-best.cost:d.L
    return best
  }
  function fill(state,stride,fine){
    const placed=state.placed.slice(),idx=index(placed),missing=[]
    const todo=state.missing.slice().sort((a,b)=>b.t.area-a.t.area)
    const failed=new Set()
    while(todo.length){
      if(expired())return null
      let win=null,at=0,tried=new Set()
      for(let j=0;j<todo.length;j++){
        const item=todo[j]
        if(failed.has(item.t)||tried.has(item.t))continue
        tried.add(item.t)
        const cand=probe(idx,item,stride,fine)
        if(!cand)failed.add(item.t)
        else if(!win||cand.regret>win.regret){win=cand;at=j}
        if(tried.size>=(todo.length<=6?3:1))break
      }
      if(!win){
        if(!tried.size){missing.push(...todo);break}
        continue
      }
      todo.splice(at,1);idx.add(win);placed.push(win);stats.insertions++
    }
    return {placed,missing}
  }

  function energy(w){
    return .65*w.missing.reduce((s,i)=>s+i.t.area,0)/area+.35*w.missing.length/qty
  }
  function compact(state){
    let placed=state.placed.slice()
    const tail=placed.slice().sort((a,b)=>b.x+b.v.w-a.x-a.v.w).slice(0,4)
    for(const a of tail){
      if(expired())break
      const rest=placed.filter(b=>a!==b)
      const b=probe(index(rest),a,2,true,a.x+a.v.w-.01)
      if(b){placed=rest.concat(b);stats.compacted++}
    }
    return {placed,missing:state.missing}
  }
  function repair(state){
    let work=state,champ=state
    for(let i=0;i<12&&work.missing.length&&work.placed.length&&!expired();i++){
      const ucb=a=>a.count?a.reward/a.count+Math.sqrt(2*Math.log(stats.rounds+1)/a.count):Infinity
      const op=api.fixed?stats.arms[i%4]:stats.arms.reduce((a,b)=>ucb(a)>=ucb(b)?a:b)
      const kind=stats.arms.indexOf(op)
      const focus=work.missing[0].t.variants[0]
      const pivot=work.placed[Math.floor(rand()*work.placed.length)]
      const tx=Math.max(0,d.L-focus.w-rand()*d.L*.35),ty=rand()*Math.max(0,d.W-focus.h)
      const ranked=work.placed.map(a=>{
        const dx=Math.max(0,tx-a.x-a.v.w,a.x-tx-focus.w)
        const dy=Math.max(0,ty-a.y-a.v.h,a.y-ty-focus.h)
        const key=[d.L-a.x-a.v.w+rand()*120,Math.hypot(a.x-pivot.x,a.y-pivot.y),
          a.t.area*(.1+rand()),Math.hypot(dx,dy)+rand()][kind]
        return {a,key}
      }).sort((a,b)=>a.key-b.key)
      const removed=ranked.slice(0,i<6?3+Math.floor(5*rand()):8+Math.floor(8*rand())).map(p=>p.a)
      const keep=work.placed.filter(a=>!removed.includes(a))
      const trial=fill({placed:keep,missing:work.missing.concat(removed)},i%2?2:1,true)
      if(!trial||expired())break
      const old=energy(work),next=energy(trial),temperature=.15*Math.pow(.02,i/11)
      op.count++;stats.rounds++;op.reward+=Math.max(0,1-next/old)
      if(next<=old||rand()<Math.exp((old-next)/temperature)){
        if(next>old)stats.uphill++
        stats.accepted++
        work=trial
        if(next<energy(champ))champ=trial
      }
    }
    return champ
  }
  let target=0
  function search(k,iteration,previous,angled=false){
    tilt=plus&&angled
    if(tilt)tiltedTrials++
    if(target!==k){memory.length=0;target=k}
    const resume=!tilt&&memory.length&&iteration%3===0
    let state=previous?{placed:previous,missing:types.flatMap(t=>Array.from({length:t.quantity},(_,i)=>({t,copy:(k-1)*t.quantity+i})))}:resume?compact(memory[Math.floor(rand()*memory.length)]):build(k,iteration)
    if(!state||expired())return null
    stats.restarts++
    state=fill(state,tilt||resume?1:3,false)
    if(!state||expired())return null
    if(state.missing.length){
      const snapshot=state
      stats.missing=Object.fromEntries(types.map(t=>[t.id,state.missing.filter(a=>a.t===t).length]).filter(([,n])=>n))
      if(!tilt&&energy(state)<.65&&state.missing.length<=24)state=repair(state)
      if(state.missing.length){
        api.remember?.(k,state)
        memory.push(snapshot)
        if(state!==snapshot)memory.push(state)
        memory.sort((a,b)=>energy(a)-energy(b))
        memory.length=Math.min(3,memory.length)
        return null
      }
    }
    stats.missing={}
    return state.placed
  }
  return {search,angles,tools:{shape,diagonal,fill,index,probe,major,rows,pitch,gap,orientations},slot(a){
    const list=angles(a.t,true),i=list.indexOf(a.v)
    return i>=0?i:list.length+diagonal(a.t).indexOf(a.v)-4
  }}
}
if(typeof module!=='undefined')module.exports=createV3



