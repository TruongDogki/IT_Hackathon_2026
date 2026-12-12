const assert=require('node:assert/strict')
const {inspect,run}=require('../cli.cjs')
const {prepare,orientations,variants}=require('../src/engine.js')
const makePlus=require('../src/plus.js')
const box={id:'A',quantity:1,vertices:[[0,0],[10,0],[10,10],[0,10]]}
const input={L:44,W:10,pieces:[box,{...box,id:'B'}]}
const types=prepare(input),deadline=performance.now()+10000
const stats={arms:[],hits:0,misses:0,insertions:0,v4:{completed:0}}
const tools=require('../src/search.js')(input,types,{orientations,variants,fixed:true},stats,deadline,1,true).tools
// Three A's leave room for one B. Lowering the target to two releases one
// extra A on the right. Re-probing must discover the newly opened space.
const item=(t,x,i)=>({t,x,row:0,y:0,v:t.variants[0],pair:i?1:0,copy:i})
const frame=()=>({placed:[0,11.001,22.002].map((x,i)=>item(types[0],x,i))})
const fusion=makePlus(input,types,{frame},tools,stats,deadline)
const p=fusion.build(0,4,0)
assert.equal(p.n,2)
assert.equal(stats.plus.rollbacks,1)
assert.equal(stats.plus.split,1)
const placements=p.placed.map(a=>({piece_id:a.t.id,set_id:a.copy+1,vertices:a.t.vertices.map(([x,y])=>[x+a.x,y])}))
assert.equal(inspect(input,{placements}).n,2)
const backup=JSON.stringify(p.placed.map(a=>[a.x,a.row,a.copy,a.pair]))
assert.equal(fusion.expand(2,p.placed),null)
assert.equal(JSON.stringify(p.placed.map(a=>[a.x,a.row,a.copy,a.pair])),backup)
async function check(){
  const cases=[input,{L:100,W:60,pieces:[box,{id:'C',quantity:2,radius:6}]},
    {L:5,W:5,pieces:[box]},require('../samples/set_000009.json')]
  for(const d of cases){
    const r=await run(d,d.L===6000?3:.4,'v4plus')
    assert(!r.watchdog)
    assert.equal(inspect(d,JSON.parse(r.json)).n,r.n)
    assert(d.L===5?r.n===0:r.n>0)
    if(d.L===6000)assert(r.stats.plus.frames>0)
  }
  console.log('V4+ rollback, geometry, mixed, impossible and worker checks passed')
}
check().catch(e=>{console.error(e);process.exitCode=1})
