const assert=require('node:assert/strict')
const {inspect,run}=require('../cli.cjs')
const square=[[0,0],[10,0],[10,10],[0,10]]
const input={L:30,W:20,pieces:[{id:'s',quantity:1,vertices:square},{id:'c',quantity:1,radius:2}]}
const layout=(x,v=square)=>({placements:[{piece_id:'s',set_id:1,vertices:v},{piece_id:'c',set_id:1,center:[x,5]}]})
assert.equal(inspect(input,layout(13)).n,1)
for(const x of [5,12.99,29])assert.throws(()=>inspect(input,layout(x)))
assert.throws(()=>inspect(input,layout(13,square.slice().reverse())))
assert.throws(()=>inspect(input,{placements:layout(13).placements.slice(1)}))
const poly={L:40,W:20,pieces:[{id:'s',quantity:2,vertices:square}]}
const two=x=>({placements:[0,x].map(dx=>({piece_id:'s',set_id:1,vertices:square.map(([u,v])=>[u+dx,v])}))})
assert.equal(inspect(poly,two(11)).n,1)
assert.throws(()=>inspect(poly,two(10.99)))
;(async()=>{
  for(const d of [input,poly,{L:10,W:10,pieces:[{id:'circle',quantity:1,radius:2}]}]){
    const result=await run(d,.3)
    assert(result.n>0)
    assert.equal(inspect(d,JSON.parse(result.json)).n,result.n)
  }
  console.log('Geometry and worker integration passed')
})().catch(e=>{console.error(e);process.exitCode=1})
