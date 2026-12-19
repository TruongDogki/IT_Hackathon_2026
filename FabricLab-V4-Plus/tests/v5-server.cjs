const {spawn}=require('node:child_process')
const path=require('node:path')
const assert=require('node:assert/strict')
const {inspect}=require('../cli.cjs')
const root=path.resolve(__dirname,'..')
const port=Number(process.env.TEST_PORT||18265)
const url='http://127.0.0.1:'+port
const child=spawn(process.env.FABRIC_BIN||path.join(root,'fabric_v5.exe'),['--serve',String(port),'--web',root],{windowsHide:true})
const post=async(route,body)=>{
  const res=await fetch(url+'/api/'+route,{method:'POST',body:JSON.stringify(body),headers:{'Content-Type':'application/json'},signal:AbortSignal.timeout(8000)})
  assert.equal(res.status,200)
  return res.json()
}
async function test(){
  for(let i=0;i<50;i++){
    if(child.exitCode!==null)throw Error('Server exited')
    try{const page=await fetch(url);assert.match(await page.text(),/supportsV5/);break}
    catch(e){if(i===49)throw e;await new Promise(r=>setTimeout(r,100))}
  }
  for(const input of [require('../samples/set_000009.json'),
    {L:600,W:300,pieces:[{id:'R',quantity:2,vertices:[[0,0],[60,0],[60,80],[0,80]]},{id:'C',quantity:1,radius:50}]}]){
    assert.equal((await post('prepare',{input})).supportsV5,true)
    const {jobId}=await post('solve',{input,mode:'v5',seconds:2,seed:42})
    const res=await fetch(url+'/api/events?id='+jobId,{signal:AbortSignal.timeout(10000)})
    const events=(await res.text()).split('\n').filter(s=>s.startsWith('data: ')).map(s=>JSON.parse(s.slice(6)))
    const end=events.at(-1)
    assert.equal(end.phase,'done')
    assert.ok(end.n>0)
    for(const [i,e] of events.entries()){
      assert.ok(!i||e.n>=events[i-1].n)
      if(e.placements)assert.equal(inspect(input,e).n,e.n)
    }
    if(input.L===6000)assert.ok(end.stats.importedN>0)
    console.log(input.L,end.n,end.stats.importedN,events.length)
  }
}
test().catch(e=>{console.error(e);process.exitCode=1}).finally(()=>child.kill())
