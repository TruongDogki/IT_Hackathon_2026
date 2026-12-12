const fs=require('fs'),path=require('path')
const read=file=>fs.readFileSync(path.join(__dirname,file),'utf8')
const samples={}
for(const id of ['000009','000003','000000','000015','000042']){
  samples[id]=JSON.parse(read('samples/set_'+id+'.json'))
}
const core=['src/geometry.js','src/search.js','src/v4.js','src/plus.js','src/hfpr.js','src/engine.js'].map(read).join('\n;\n')
const worker=core+'\n;'+read('src/worker.js')
const html=read('src/template.html').replace('/*DATA*/',()=> 'const samples='+JSON.stringify(samples)+',workerSource='+JSON.stringify(worker)+';').replace('/*APP*/',()=>core+';'+read('src/app.js'))
fs.writeFileSync(path.join(__dirname,'index.html'),html)


