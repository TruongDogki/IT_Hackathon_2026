const assert=require('node:assert/strict')
const {inspect,run}=require('../cli.cjs')
const {prepare,orientations,variants}=require('../src/engine.js')
const createV3=require('../src/search.js')
const createV4=require('../src/v4.js')

const d=require('../samples/set_000009.json')
const types=prepare(d),stats={arms:[],hits:0,misses:0,insertions:0}
const deadline=performance.now()+30000
const v3=createV3(d,types,{orientations,variants},stats,deadline,1,true)
const v4=createV4(d,types,v3.tools,stats,deadline)
for(let i=0;i<4;i++)v4.search(24,i)
assert(stats.v4.motifs>0)
assert(stats.v4.mixed>0)
assert(stats.v4.triples>0)
assert(stats.v4.repeats>0)
assert.equal(stats.v4.completed,4)
v4.search(24,12)
assert.equal(stats.v4.trials,4)

async function test(){
  const mixed={L:500,W:250,pieces:[
    {id:'R',quantity:2,vertices:[[0,0],[100,0],[100,50],[0,50]]},
    {id:'C',quantity:1,radius:25}
  ]}
  for(const input of [mixed,require('../samples/set_000000.json')]){
    const p=await run(input,3,'v4')
    assert(!p.watchdog)
    assert(p.stats.v4.trials>0)
    assert(p.n>0)
    assert.equal(inspect(input,JSON.parse(p.json)).n,p.n)
  }
  console.log('V4 motifs, periodic packing, worker and checker passed')
}
test().catch(e=>{console.error(e);process.exitCode=1})
