#!/usr/bin/env node
'use strict'
const started=performance.now()
const fs=require('node:fs')
const path=require('node:path')
const {Worker,isMainThread,workerData,parentPort}=require('node:worker_threads')
const {solve,prepare}=require('./src/engine.js')
const verify=require('./src/geometry.js')

if(!isMainThread){
  const {input,seconds,mode,seed}=workerData
  solve(input,seconds,p=>{
    if(p.placements)parentPort.postMessage({n:p.n,found:p.elapsed,method:p.method,json:JSON.stringify({placements:p.placements})})
  },mode,seed).then(p=>parentPort.postMessage({done:true,stats:p.stats,attempts:p.attempt}))
    .catch(e=>{throw e})
}

function run(input,seconds=110,mode='v4plus',start=performance.now(),seed=1){
  if(!Number.isSafeInteger(seed)||seed<1||!Number.isFinite(seconds)||seconds<=0||seconds>110||!['hfpr','hybrid','contour','v3','v3plus','v4','v4plus'].includes(mode))
    throw Error('Chọn thời gian tìm kiếm trong (0,110] giây và hfpr, v4plus, v4, v3plus, v3, hybrid hoặc contour')
  const types=prepare(input)
  const area=types.reduce((s,t)=>s+t.area*t.quantity,0)
  return new Promise((resolve,reject)=>{
    let best={n:0,json:'{"placements":[]}',method:'empty'}
    const worker=new Worker(__filename,{workerData:{input,seconds,mode,seed}})
    let finished=false
    const timer=setTimeout(()=>finish({watchdog:true}),Math.max(1,Math.min(seconds*1000+2000,114000-performance.now()+start)))
    function finish(info,error){
      if(finished)return
      finished=true
      clearTimeout(timer)
      worker.terminate()
      if(error)return reject(error)
      const {json,n,method,found}=best
      resolve({json,n,method,found,mode,wa:input.L*input.W-area*n,utilization:n*area/(input.L*input.W),...info})
    }
    worker.on('error',e=>finish(null,e))
    worker.on('exit',code=>{if(!finished)finish(null,Error('Solver exited '+code))})
    worker.on('message',msg=>{
      if(msg.done)finish(msg)
      else if(msg.n>=best.n)best=msg
    })
  })
}
const read=file=>JSON.parse(fs.readFileSync(file==='-'?0:file,'utf8').replace(/^\uFEFF/,''))
function inspect(input,solution){
  const types=prepare(input),p=solution.placements
  if(!Array.isArray(p))throw Error('Thiếu placements')
  const n=new Set(p.map(a=>a.set_id)).size
  if(!verify(input,p,n))throw Error('Kết quả không đạt kiểm tra hình học hoặc số lượng')
  const used=n*types.reduce((s,t)=>s+t.area*t.quantity,0)
  return {n,wa:input.L*input.W-used,utilization:used/(input.L*input.W)}
}
async function main(){
  const [cmd,file,out='-',sec='110',mode='v4plus',seed='1']=process.argv.slice(2)
  if(!file||!['solve','check','batch'].includes(cmd))throw Error('node cli.cjs solve input.json output.json [seconds] [hfpr|v4plus|v4|v3plus|v3|hybrid|contour] | check input.json output.json | batch inputDir newOutputDir [seconds] [mode]')
  if(cmd==='check')return console.log(JSON.stringify(inspect(read(file),read(out))))
  const batch=cmd==='batch'
  const files=batch?fs.readdirSync(file).filter(f=>f.endsWith('.json')).sort():[file]
  if(batch){
    if(!files.length||out==='-')throw Error('Cần thư mục đầu vào có JSON và thư mục đầu ra mới')
    fs.mkdirSync(out)
  }
  for(const name of files){
    const start=batch?performance.now():started
    const input=read(batch?path.join(file,name):file)
    const {json,...report}=await run(input,Number(sec),mode,start,Number(seed))
    const target=batch?path.join(out,name):out
    if(target==='-')process.stdout.write(json+'\n')
    else fs.writeFileSync(target,json,{flag:'wx'})
    const line=JSON.stringify({file:name,...report,seconds:(performance.now()-start)/1000})
    console.error(line)
    if(batch)fs.appendFileSync(path.join(out,'report.jsonl'),line+'\n')
  }
}
if(isMainThread&&require.main===module)main().catch(e=>{console.error(e.message);process.exitCode=1})
module.exports={run,inspect,read}



