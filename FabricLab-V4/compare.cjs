const {read,run,inspect}=require('./cli.cjs')
const fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
async function compare(){
  const [seconds='5',seed='1',input=path.join(__dirname,'samples'),output,modeA='v3plus',modeB='v4']=process.argv.slice(2)
  const files=fs.statSync(input).isDirectory()?fs.readdirSync(input).filter(f=>f.endsWith('.json')).sort().map(f=>path.join(input,f)):[input]
  if(!files.length)throw Error('Cần ít nhất một bộ test JSON')
  if(output)fs.mkdirSync(output)
  let wins=0,ties=0,losses=0
  for(const [i,file] of files.entries()){
    const d=read(file),name=path.basename(file),scores={}
    for(const mode of i%2?[modeB,modeA]:[modeA,modeB]){
      const start=performance.now()
      const p=await run(d,Number(seconds),mode,start,Number(seed))
      const wall=(performance.now()-start)/1000
      const score=inspect(d,JSON.parse(p.json))
      assert.equal(score.n,p.n)
      if(p.method==='empty')throw Error('Worker chưa trả nghiệm')
      scores[mode]=score.n
      const row={name,mode,seed:Number(seed),budget:Number(seconds),...score,wall,found:p.found,
        method:p.method,watchdog:!!p.watchdog,v4:p.stats?.v4}
      if(output){
        fs.writeFileSync(path.join(output,mode+'-'+name),p.json,{flag:'wx'})
        fs.appendFileSync(path.join(output,'report.jsonl'),JSON.stringify(row)+'\n')
      }
      console.log([name,mode,score.n,(score.utilization*100).toFixed(2)+'%',wall.toFixed(3)+'s',p.method,p.watchdog?'watchdog':'OK'].join('\t'))
    }
    const delta=scores[modeB]-scores[modeA]
    if(delta>0)wins++
    else if(delta<0)losses++
    else ties++
  }
  console.log({wins,ties,losses})
}
compare().catch(e=>{console.error(e);process.exitCode=1})
