// Independent check on the exported coordinates, including containment.
function verify(d,placements,n){
  const types=new Map(d.pieces.map(t=>[t.id,t])),counts=new Map(),eps=1e-7
  const dist=(a,b)=>Math.hypot(a[0]-b[0],a[1]-b[1])
  const cross=(a,b,p)=>(b[0]-a[0])*(p[1]-a[1])-(b[1]-a[1])*(p[0]-a[0])
  function near(p,a,b,g){
    const x=b[0]-a[0],y=b[1]-a[1]
    const t=Math.min(1,Math.max(0,((p[0]-a[0])*x+(p[1]-a[1])*y)/(x*x+y*y)||0))
    return (p[0]-a[0]-t*x)**2+(p[1]-a[1]-t*y)**2<g*g
  }
  function inside([x,y],poly){
    let hit=false
    for(const [a,b] of poly.edges)
      if((a[1]>y)!=(b[1]>y)&&x<a[0]+(y-a[1])*(b[0]-a[0])/(b[1]-a[1]))hit=!hit
    return hit
  }
  function conflict(a,b){
    const g=1-eps+a.r+b.r
    if(a.r&&b.r)return dist(a.p,b.p)<g
    if(b.r)return conflict(b,a)
    if(inside(a.p,b))return true
    if(a.r)return b.edges.some(([u,v])=>near(a.p,u,v,g))
    if(inside(b.p,a))return true
    for(const [p,q,l,r,s,t] of a.edges)for(const [u,v,L,R,S,T] of b.edges){
      if(l>R+g||L>r+g||s>T+g||S>t+g)continue
      if(cross(p,q,u)*cross(p,q,v)<0&&cross(u,v,p)*cross(u,v,q)<0)return true
      if(near(p,u,v,g)||near(q,u,v,g)||near(u,p,q,g)||near(v,p,q,g))return true
    }
    return false
  }
  const boxes=[]
  for(const a of placements){
    const t=types.get(a.piece_id),id=a.set_id
    if(!t||(t.radius?a.vertices!==undefined:a.center!==undefined)||!Number.isInteger(id)||id<1||id>n)return false
    if(!counts.has(id))counts.set(id,new Map())
    const m=counts.get(id)
    m.set(t.id,(m.get(t.id)||0)+1)
    const r=t.radius||0,v=r?[a.center]:a.vertices
    if(!v||v.length!==(r?1:t.vertices.length)||v.some(p=>!p||p.length!==2||!p.every(Number.isFinite)))return false
    if(!r){
      const w=t.vertices,angle=z=>Math.atan2(z[1][1]-z[0][1],z[1][0]-z[0][0])
      const theta=angle(v)-angle(w),c=Math.cos(theta),s=Math.sin(theta)
      if(w.some(([x,y],i)=>{
        x-=w[0][0];y-=w[0][1]
        return dist(v[i],[v[0][0]+x*c-y*s,v[0][1]+x*s+y*c])>1e-6
      }))return false
    }
    const x=v.map(p=>p[0]),y=v.map(p=>p[1])
    const box={p:v[0],r,l:Math.min(...x)-r,h:Math.max(...x)+r,b:Math.min(...y)-r,t:Math.max(...y)+r,
      edges:v.map((p,i)=>{const q=v[(i+1)%v.length];return [p,q,Math.min(p[0],q[0]),Math.max(p[0],q[0]),Math.min(p[1],q[1]),Math.max(p[1],q[1])]})}
    if(box.l< -eps||box.b< -eps||box.h>d.L+eps||box.t>d.W+eps)return false
    boxes.push(box)
  }
  if(counts.size!==n||[...counts.values()].some(m=>d.pieces.some(t=>m.get(t.id)!==t.quantity)))return false
  boxes.sort((a,b)=>a.l-b.l)
  for(let i=0;i<boxes.length;i++){
    const a=boxes[i]
    for(let j=i+1;j<boxes.length&&boxes[j].l<a.h+1;j++){
      const b=boxes[j]
      if(a.t+1>b.b&&b.t+1>a.b&&conflict(a,b))return false
    }
  }
  return true
}
if(typeof module!=='undefined')module.exports=verify
