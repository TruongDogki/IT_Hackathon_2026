(function(root){
function area(p){if(p.radius)return Math.PI*p.radius*p.radius;return Math.abs(p.vertices.reduce((s,a,i)=>{let b=p.vertices[(i+1)%p.vertices.length];return s+a[0]*b[1]-a[1]*b[0]},0))/2}
function variants(p,angles=p.radius?[0]:[0,Math.PI/2,Math.PI,3*Math.PI/2]){return angles.map(angle=>{let c=Math.cos(angle),s=Math.sin(angle),v=p.radius?[[-p.radius,-p.radius],[p.radius,p.radius]]:p.vertices.map(([x,y])=>[x*c-y*s,x*s+y*c]);let xs=v.map(a=>a[0]),ys=v.map(a=>a[1]),minx=Math.min(...xs),miny=Math.min(...ys);return {angle,minx,miny,w:Math.max(...xs)-minx,h:Math.max(...ys)-miny}})}
function prepare(d){
  if(d.pieces?.length>30||d.pieces?.some?.(t=>t.vertices?.length>256)||d.pieces?.reduce?.((a,t)=>a+t.quantity,0)>40)
    throw Error('Vượt giới hạn 30 loại, 40 mảnh hoặc 256 đỉnh')
  if(!(d.L>0&&d.W>0)||!Array.isArray(d.pieces)||!d.pieces.length)throw Error('JSON cần L, W và pieces.');let ids=new Set;return d.pieces.map(p=>{if(typeof p.id!=="string"||!p.id||ids.has(p.id)||!Number.isInteger(p.quantity)||p.quantity<1)throw Error('ID hoặc quantity không hợp lệ');ids.add(p.id);if(p.radius!==undefined?(!Number.isFinite(p.radius)||p.radius<=0||!!p.vertices):(!Array.isArray(p.vertices)||p.vertices.length<3||p.vertices.some(v=>v.length!==2||v.some(x=>!Number.isFinite(x)))))throw Error('Hình học không hợp lệ');let a=area(p);if(!(a>0))throw Error('Diện tích phải dương');return {id:p.id,quantity:p.quantity,vertices:p.vertices,radius:p.radius,area:a,variants:variants(p)}})}
function pack(d,types,k,seed){let gap=1.001,items=[];for(let t of types)for(let i=0;i<k*t.quantity;i++)items.push({t,copy:i});let rand=()=>{seed=(Math.imul(seed,1664525)+1013904223)>>>0;return seed/4294967296};items.forEach(a=>a.priority=Math.max(...a.t.variants.map(v=>v.w))* (0.75+rand()*0.5));items.sort((a,b)=>b.priority-a.priority);let shelves=[],placed=[],used=0;
for(let item of items){let best=null;for(let v of item.t.variants.slice(0,2)){if(v.h>d.W||v.w>d.L)continue;for(let j=0;j<shelves.length;j++){let sh=shelves[j];if(v.h<=sh.h&&sh.x+v.w<=d.L){let score=(sh.h-v.h)*d.L+(d.L-sh.x-v.w);if(!best||score<best.score)best={j,v,score}}}if(used+(shelves.length?gap:0)+v.h<=d.W){let score=d.L*d.W+v.h*d.L;if(!best||score<best.score)best={j:shelves.length,v,score}}}if(!best)return null;if(best.j===shelves.length){let y=used+(shelves.length?gap:0);shelves.push({y,h:best.v.h,x:0});used=y+best.v.h}let sh=shelves[best.j];placed.push({t:item.t,copy:item.copy,x:sh.x,y:sh.y,v:best.v});sh.x+=best.v.w+gap}return placed}
function output(placed){return placed.map(a=>{let p={set_id:Math.floor(a.copy/a.t.quantity)+1,piece_id:a.t.id};let tx=a.x-a.v.minx,ty=a.y-a.v.miny,c=Math.cos(a.v.angle),s=Math.sin(a.v.angle);if(a.t.radius)p.center=[tx,ty];else p.vertices=a.t.vertices.map(([x,y])=>[x*c-y*s+tx,x*s+y*c+ty]);return p})}

const check=typeof module!=='undefined'?require('./geometry.js'):verify
const step=2,gap=1.001
// Bound the full contour in each horizontal strip, expanding vertically for clearance.
function profile(t,v){
  const c=Math.cos(v.angle),s=Math.sin(v.angle)
  const points=t.vertices?.map(([x,y])=>[x*c-y*s-v.minx,x*s+y*c-v.miny])
  const rows=Math.ceil((v.h+gap)/step)+1
  const left=new Float64Array(rows).fill(Infinity),right=new Float64Array(rows).fill(-Infinity)
  if(t.radius){
    const r=t.radius
    for(let i=0;i<rows;i++){
      const dy=Math.max(0,(i-1)*step-gap-r,r-i*step-gap)
      const dx=Math.sqrt(Math.max(0,r*r-dy*dy))
      left[i]=r-dx;right[i]=r+dx
    }
    return {left,right}
  }
  for(let i=0;i<points.length;i++){
    let [x,y]=points[i],[X,Y]=points[(i+1)%points.length]
    if(y>Y){[x,X]=[X,x];[y,Y]=[Y,y]}
    for(let j=Math.floor((y-gap)/step);j<=Math.floor((Y+gap)/step)&&j+1<rows;j++){
      const a=Y===y?x:x+(X-x)*Math.max(0,(j*step-gap-y)/(Y-y))
      const b=Y===y?X:x+(X-x)*Math.min(1,((j+1)*step+gap-y)/(Y-y))
      left[j+1]=Math.min(left[j+1],a,b)
      right[j+1]=Math.max(right[j+1],a,b)
    }
  }
  return {left,right}
}
function contour(d,types,k,seed,deadline,hybrid){
  let state=seed,rand=()=>((state=(Math.imul(state,1664525)+1013904223)>>>0)/4294967296)
  const items=[],placed=[],missing=[],edge=new Float64Array(Math.ceil(d.W/step)+3).fill(-gap)
  for(const t of types)for(let copy=0;copy<k*t.quantity;copy++)
    items.push({t,copy,key:(seed%3?t.area:Math.max(t.variants[0].w,t.variants[0].h))*(1+rand()*(seed%5)*.18)})
  items.sort((a,b)=>b.key-a.key)
  const bias=seed%2?.35:.8
  for(const item of items){
    if(performance.now()>=deadline)return null
    let best=null,score=Infinity
    const choices=[]
    for(const v of item.t.variants){
      if(v.h>d.W||v.w>d.L)continue
      const {left,right}=v.profile??=profile(item.t,v)
      let local=null
      const last=Math.floor((d.W-v.h)/step)
      for(let row=0;row<=last;row+=seed%3===0?2:1){
        let x=0,sum=0
        for(let j=0;j<left.length;j++){
          const e=edge[row+j]
          x=Math.max(x,e+gap-left[j])
          sum+=e
        }
        const cost=x+v.w+bias*(x-sum/left.length)
        if(x+v.w<=d.L&&(!local||cost<local.cost))local={cost,x,y:row*step}
        if(x+v.w<=d.L&&cost<score){score=cost;best={...item,x,y:row*step,row,v}}
      }
      choices[Math.round(v.angle*2/Math.PI)]=local
    }
    if(!best){
      if(!hybrid)return {placed,missing:items.slice(placed.length)}
      missing.push(item)
      continue
    }
    best.choices=choices
    const right=best.v.profile.right
    for(let j=0;j<right.length;j++)edge[best.row+j]=Math.max(edge[best.row+j],best.x+right[j])
    placed.push(best)
  }
  return {placed,missing}
}

// Four additional orientations aligned with the longest edge.
function orientations(t){
  if(t.radius)return t.variants
  if(t.extended)return t.extended
  let max=0,theta=0
  t.vertices.forEach(([x,y],i)=>{
    const [u,v]=t.vertices[(i+1)%t.vertices.length]
    const size=(u-x)**2+(v-y)**2
    if(size>max){max=size;theta=Math.atan2(y-v,u-x)}
  })
  const a=(theta+Math.PI*2)%(Math.PI/2)
  t.extended=Math.min(a,Math.PI/2-a)<.001?t.variants:
    t.variants.concat(variants(t,t.variants.map(v=>v.angle+a)))
  for(const delta of [-2,2]){
    t.extended=t.extended.concat(variants(t,t.variants.map(v=>v.angle+delta*Math.PI/180)))
  }
  return t.extended
}

// Conservative horizontal slice of configuration space at a fixed vertical offset.
// Cache relative translations only. A new test starts with an empty cache.
function createRepair(d,deadline,fixed=false){
  const cache=new Map()
  const stats={hits:0,misses:0,insertions:0,rounds:0,accepted:0,
    arms:['Mép phải','Cụm gần nhau','Mảnh nhỏ'].map(name=>({name,count:0,reward:0}))}
  function forbidden(a,v,dy){
    const key=a.v.uid*1000+v.uid
    let rows=cache.get(key)
    if(!rows){
      if(cache.size>=512)cache.delete(cache.keys().next().value)
      rows=new Map()
      cache.set(key,rows)
    }
    const old=rows.get(dy)
    if(old){stats.hits++;return old}
    stats.misses++
    const A=a.v.profile,B=v.profile
    let left=Infinity,right=-Infinity
    const end=Math.min(A.left.length,B.left.length+dy)
    for(let i=Math.max(0,dy);i<end;i++){
      left=Math.min(left,A.left[i]-B.right[i-dy])
      right=Math.max(right,A.right[i]-B.left[i-dy])
    }
    const result=[left-gap,right+gap]
    if(rows.size>=512)rows.clear()
    rows.set(dy,result)
    return result
  }
  function insert(placed,item,stride,extra){
    const choices=[]
    let best=null,score=Infinity
    for(const v of extra?orientations(item.t):item.t.variants){
      if(v.w>d.L||v.h>d.W)continue
      v.profile??=profile(item.t,v)
      const last=Math.floor((d.W-v.h)/step)
      let local=null
      for(let row=0;row<=last;row+=stride){
        if((row%32)===0&&performance.now()>=deadline)return null
        let x=0
        // A jump to the right can enter an earlier interval, so recheck until stable.
        let changed=true
        while(changed&&x+v.w<=d.L&&(!local||x<local.x)){
          changed=false
          for(const a of placed){
            if(a.x>x+v.w+gap)break
            if(a.x+a.v.w+gap<=x||a.row+a.v.profile.right.length<=row||
              row+v.profile.right.length<=a.row)continue
            const [lo,hi]=forbidden(a,v,row-a.row)
            if(x>a.x+lo&&x<a.x+hi){x=a.x+hi;changed=true}
          }
        }
        if(x+v.w<=d.L&&(!local||x<local.x)){
          local={x,y:row*step,cost:x+v.w}
          if(local.cost<score){
            score=local.cost
            best={t:item.t,copy:item.copy,row,v,x,y:local.y,choices,hole:true}
          }
          if(x===0)break
        }
      }
      choices[orientations(item.t).indexOf(v)]=local
    }
    if(best){
      stats.insertions++
      const idx=placed.findIndex(a=>a.x>best.x)
      placed.splice(idx<0?placed.length:idx,0,best)
    }
    return best
  }
  function rebuild(state,removed,stride,extra){
    const placed=state.placed.filter(a=>!removed.has(a))
    const sorted=placed.slice().sort((a,b)=>a.x-b.x)
    const pending=state.missing.concat([...removed])
    // Reuse previous orientation costs as a regret estimate.
    function priority(a){
      if(!a.choices)return Infinity
      const costs=a.choices.filter(Boolean).map(c=>c.cost).sort((a,b)=>a-b)
      return costs.length<2?Infinity:costs[1]-costs[0]
    }
    pending.sort((a,b)=>(priority(b)-priority(a))||b.t.area-a.t.area)
    const missing=[],failed=new Set()
    for(const item of pending){
      if(performance.now()>=deadline)return null
      const a=!failed.has(item.t)&&insert(sorted,item,stride,extra)
      if(a)placed.push(a)
      else {missing.push(item);failed.add(item.t)}
    }
    return {placed,missing}
  }
  function improve(state,seed,limit){
    let work=rebuild(state,new Set(),4,false)
    if(!work)return null
    let rng=seed
    const rand=()=>((rng=(Math.imul(rng,1664525)+1013904223)>>>0)/4294967296)
    for(let i=0;i<limit&&work.missing.length&&performance.now()<deadline;i++){
      // UCB1 explores under-sampled operators while exploiting measured reductions.
      const ucb=a=>a.count?a.reward/a.count+Math.sqrt(2*Math.log(stats.rounds+1)/a.count):Infinity
      const op=fixed?stats.arms[stats.rounds%stats.arms.length]:stats.arms.reduce((a,b)=>ucb(a)>=ucb(b)?a:b)
      const pivot=work.placed[Math.floor(rand()*work.placed.length)]
      const ranked=work.placed.map(a=>({a,key:op===stats.arms[0]?d.L-a.x-a.v.w+rand()*160:
        op===stats.arms[1]?Math.hypot(a.x-pivot.x,a.y-pivot.y):a.t.area*(.2+rand())}))
      ranked.sort((a,b)=>a.key-b.key)
      const removed=new Set(ranked.slice(0,3+Math.floor(rand()*5)).map(p=>p.a))
      const trial=rebuild(work,removed,4,true)
      if(!trial)return null
      const loss=w=>w.missing.reduce((s,a)=>s+a.t.area,0)
      const progress=(loss(work)-loss(trial))/loss(work)
      stats.rounds++;op.count++
      op.reward+=Math.max(0,progress)
      if(progress>=0){stats.accepted++;work=trial}
    }
    return work.missing.length?null:work.placed
  }
  return {stats,improve}
}
async function solve(d,seconds,emit=()=>{},mode="v3",initialSeed=1){
  const start=performance.now(),elapsed=()=>(performance.now()-start)/1000
  if(!Number.isInteger(d.L)||!Number.isInteger(d.W)||d.L>6000||d.W>1500)throw Error('Khổ vải ngoài phạm vi demo')
  const types=prepare(d),A=types.reduce((s,t)=>s+t.area*t.quantity,0)
  const upper=Math.floor(d.L*d.W/A),qty=types.reduce((s,t)=>s+t.quantity,0)
  if(!Number.isFinite(upper)||!Number.isFinite(A))throw Error('Diện tích không hợp lệ')
  const limit=Math.min(upper,Math.floor(10000/qty))
  const deadline=start+Math.min(110,seconds)*1000
  if(mode==='hfpr'){
    const hfpr=(typeof module==='undefined'?createHFPR:require('./hfpr.js'))(
      d,types,{orientations,variants,output,check},deadline,initialSeed)
    return hfpr.run(emit,start)
  }
  const enhanced=mode==='v4plus'
  const {stats,improve}=createRepair(d,deadline,enhanced)
  types.forEach((t,i)=>orientations(t).forEach((v,j)=>v.uid=16*i+j))
  const plus=enhanced||mode==='v3plus'||mode==='v4'
  let fusion=null
  const v3=plus||mode==='v3'?(typeof module==='undefined'?createV3:require('./search.js'))(
    d,types,{orientations,variants,fixed:enhanced,remember:(k,state)=>fusion?.remember(k,state)},stats,deadline,initialSeed,plus):null
  const v4=enhanced||mode==='v4'?(typeof module==='undefined'?createV4:require('./v4.js'))(d,types,v3.tools,stats,deadline):null
  if(enhanced)fusion=(typeof module==='undefined'?createPlus:require('./plus.js'))(d,types,v4,v3.tools,stats,deadline)
  let tiers=0
  let trials=0
  let builds=0,failures=0
  let incumbent=null
  let method='base'
  let n=0,attempt=0,base=[],best=[],last=0,trace=[]
  function snapshot(phase){
    return {phase,method,stats:structuredClone(stats),trace,n,attempt,upper,elapsed:elapsed(),placements:best,validated:true,utilization:n*A/(d.L*d.W)}
  }
  for(let fails=0;n<limit&&fails<48&&performance.now()<deadline;){
    const k=limit>60&&fails===0?Math.min(limit,Math.max(n+1,2*n)):n+1
    const p=pack(d,types,k,++attempt)
    if(p){base=p;n=k;fails=0}else fails++
  }
  best=output(base)
  if(!check(d,best,n))throw Error('Bố cục theo hàng chưa đạt kiểm tra')
  emit(snapshot('base'))
  for(let seed=initialSeed;n<limit&&performance.now()<deadline;seed++){
    attempt++
    // First try a high target with synchronized rollback. Then alternate untouched
    // V4 construction, diagonal search and short repairs of the near-feasible states.
    const tier=enhanced&&(tiers===0||tiers===1&&n<.79*limit||failures%7===5)
    const repair=enhanced&&!tier&&failures>=3&&failures%4===3
    const combined=tier||repair
    // If the first hierarchy wastes much of the available area, try long pieces first.
    const tierOrder=tiers===1?2:tiers===2?1:tiers
    const result=tier?fusion.build(n,limit,tierOrder):repair?fusion.expand(n,incumbent):null
    if(tier)tiers++
    const firstTrial=!combined&&v4&&trials===0
    const periodic=!combined&&v4&&(firstTrial||failures%5===2||method==='v4'&&!failures)
    // Try jumping over intermediate counts. A failed jump never changes the incumbent.
    const target=result?.n??(periodic&&trials===0?Math.max(n+1,Math.floor(.77*limit)):n+1)
    const angled=plus&&(failures%4===1||failures===0&&method==="diagonal"||seed===initialSeed+4)
    const warm=!angled&&v3&&method==="v3"&&seed%7===0
    const advanced=combined||periodic||angled||warm||v3&&(seed%5===0||failures>1&&seed%3!==0)
    const reuse=method!=='balance'&&method!=='repack'&&method!=="v4"&&method!=="diagonal"&&mode!=='contour'&&incumbent&&seed%7===0
    const state=combined?{placed:result?.placed,missing:[]}:periodic?{placed:v4.search(target,trials++),missing:[]}:advanced?{placed:v3.search(n+1,++builds,warm?incumbent:null,angled),missing:[]}:reuse?{placed:incumbent,missing:types.flatMap(t=>
      Array.from({length:t.quantity},(_,i)=>({t,copy:n*t.quantity+i})))}:contour(d,types,n+1,seed,deadline,mode!=="contour"&&seed%3!==0)
    if(!state)break
    let p=state.missing.length?null:state.placed
    const before=stats.rounds
    if(!advanced&&!p&&mode!=='contour'&&state.missing.length<=Math.max(75,qty*3)&&(reuse||seed%3!==0)){
      p=improve(state,seed,3)
    }
    if(!firstTrial)failures++
    if(p){
      const candidate=output(p)
      if(check(d,candidate,target)){
        failures=0
        if(combined)stats.plus.gains++
        method=tier?'balance':repair?'repack':periodic?'v4':angled?'diagonal':advanced?'v3':!state.missing.length?'contour':stats.rounds>before?'alns':'holes'
        trace=p.map(a=>({angle:a.v.angle*180/Math.PI,slot:advanced?v3.slot(a):orientations(a.t).indexOf(a.v),pair:a.pair,
          hole:a.hole,choices:a.choices||[],row:a.row,x:a.x}))
        incumbent=p;best=candidate;n=target;if(v3)stats.missing={};emit(snapshot('gain'))
      }
    }
    if(elapsed()-last>.25){last=elapsed();emit({phase:'search',stats:structuredClone(stats),attempt,n,elapsed:last})}
  }
  return snapshot('done')
}
root.FabricSolver={solve,prepare,pack,profile,orientations,variants}
if(typeof module!=='undefined')module.exports=root.FabricSolver
})(globalThis)







