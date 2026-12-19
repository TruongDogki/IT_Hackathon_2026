// node tests/v5.cjs 3 v4plus,hfpr,v5 0 3 9 15 42
const {read,inspect}=require('../cli.cjs')
const {spawnSync}=require('node:child_process')
const path=require('node:path')
const assert=require('node:assert/strict')
const root=path.resolve(__dirname,'..')
const exe=process.env.FABRIC_BIN||path.join(root,'fabric_v5.exe')
const [seconds='3',modes='v5',...ids]=process.argv.slice(2)
const list=modes.split(',')
for(const k of ids.length?ids:['0','3','9','15','42']){
  const file=path.resolve(root,'../data/train/set_'+k.padStart(6,'0')+'.json')
  const input=read(file)
  for(const mode of list){
    const t=performance.now()
    const p=spawnSync(exe,['solve',file,'-',seconds,mode,'42'],{encoding:'utf8',timeout:1000*(Number(seconds)+10),maxBuffer:64*1024*1024})
    const wall=Number(((performance.now()-t)/1000).toFixed(3))
    if(p.status!==0)throw p.error||Error(p.stderr)
    const rep=JSON.parse(p.stderr.trim().split('\n').pop())
    const result=inspect(input,JSON.parse(p.stdout))
    assert.equal(result.n,rep.n)
    assert.equal(rep.mode,mode)
    console.log(JSON.stringify({id:k,mode,seconds,n:rep.n,wall,method:rep.method,util:rep.utilization,found:rep.found,imported:rep.stats.importedN}))
  }
  list.push(list.shift())
}
