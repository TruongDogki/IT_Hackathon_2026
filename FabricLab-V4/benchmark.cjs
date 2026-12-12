const {read,run,inspect}=require('./cli.cjs')
const assert=require('node:assert/strict')
const path=require('node:path')
;(async()=>{
  const seconds=Number(process.argv[2]||3)
  const ids=process.argv.slice(3)
  for(const id of ids.length?ids:['000009','000003','000000','000015','000042']){
    const d=read(path.join(__dirname,'samples/set_'+id+'.json'))
    for(const mode of ['hybrid','v3']){
      const start=performance.now()
      const result=await run(d,seconds,mode)
      const elapsed=(performance.now()-start)/1000
      const score=inspect(d,JSON.parse(result.json))
      assert.equal(score.n,result.n)
      console.log(JSON.stringify({id,mode,...score,elapsed,method:result.method,rounds:result.stats?.rounds,beam:result.stats?.beam,watchdog:!!result.watchdog}))
    }
  }
})().catch(e=>{console.error(e);process.exitCode=1})
