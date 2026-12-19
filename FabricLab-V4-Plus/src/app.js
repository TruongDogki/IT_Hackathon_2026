const $=id=>document.getElementById(id)
const palette=['#227d82','#498bc4','#e5974d','#b67391','#89ad66','#209d89','#9a83cc','#df745a','#d4b44e','#58699e','#91bcca','#bd965f','#62886c','#c86b71','#648998','#867c61']
const fmt=(n,d=0)=>n.toLocaleString('vi-VN',{minimumFractionDigits:d,maximumFractionDigits:d})
let pairMode=false
function views(t){
  if(t.views)return t.views
  if(t.radius)return t.variants
  if(typeof FabricSolver==='undefined')return t.variants
  return t.views=FabricSolver.orientations(t).concat(FabricSolver.variants(t,[-.5,.5,-.1,.1,-3,3,-6,6,-9,9].flatMap(delta=>
    t.variants.map(v=>v.angle+delta*Math.PI/180))))
}
const hasOfflineWorker=typeof workerSource==='string'&&typeof FabricSolver!=='undefined'
const workerUrl=hasOfflineWorker?URL.createObjectURL(new Blob([workerSource],{type:'text/javascript'})):null
let useCppServer=location.protocol!=='file:'
let compareActive=false
let worker=null,activeStream=null,activeJobId=null,runSeq=0,input,types,qty,timeline=[],selected=0,filter=null,playback=false,tick,follow=true,seconds
const current=()=>timeline[selected]
async function apiPost(url,payload){
  const res=await fetch(url,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(payload)})
  if(res.status===404||res.status===405){
    const err=Error('Không tìm thấy API C++')
    err.noBackend=true
    throw err
  }
  const data=await res.json()
  if(!res.ok)throw Error(data.error||'Lỗi máy chủ C++')
  return data
}
async function prepareInput(data,checkBounds=true){
  if(useCppServer){
    try{
      const prep=await apiPost('/api/prepare',{input:data,checkBounds})
      if(prep.supportsV5&&!$('mode').querySelector('[value="v5"]')){
        $('mode').prepend(new Option('V5 · V4+ và HFPR','v5'))
        document.title='Fabric Lab V5 · Xếp rập'
        document.querySelector('header span').textContent='IT Hackathon 2026 · V5'
        const title=$('info').querySelector('h1')
        title.textContent='V5 · Kết hợp V4+ và HFPR'
        const intro=document.createElement('p')
        intro.textContent='V4+ dựng các cụm và thử xếp lồng mảnh cong. HFPR tiếp nhận bố cục tốt nhất, dồn các mảnh theo hai trục rồi thử thêm một bộ. Nếu không cải thiện, V5 giữ nguyên kết quả trước đó. Chọn So sánh để xem từng bố cục trên cùng bộ test.'
        title.after(intro)
        if(!compareActive)$('mode').value='v5'
        setCompareLabel()
      }
      if(!prep.supportsV5&&$('mode').value==='v5')throw Error('Máy chủ hiện tại chưa hỗ trợ V5. Hãy chạy fabric_v5.exe --serve.')
      return {types:prep.types,totalQty:prep.totalQty}
    }catch(e){
      if(hasOfflineWorker&&(e.noBackend||e instanceof TypeError)){
        useCppServer=false
      }else throw e
    }
  }
  if(!hasOfflineWorker)throw Error('Hãy chạy máy chủ C++ (fabric_lab.exe --serve) và mở http://127.0.0.1:8080/')
  const t=FabricSolver.prepare(data)
  return {types:t,totalQty:t.reduce((s,x)=>s+x.quantity,0)}
}
function pause(){clearInterval(tick);$('play').textContent='▶ Phát';tick=null}
function stop(){
  runSeq++
  if(worker){worker.terminate();worker=null}
  if(activeStream){activeStream.close();activeStream=null}
  if(activeJobId){
    const id=activeJobId;activeJobId=null
    fetch('/api/stop',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({jobId:id})}).catch(()=>{})
  }
  compareActive=false;setCompareLabel()
  $('run').textContent='▶ Chạy lại'
  $('mode').disabled=$('budget').disabled=false
}
function status(message,error=false){
  $('status').textContent=message
  $('status').className=error?'error':''
}
function clearView(){
  pairMode=false;$('pairs').hidden=true;$('pairnote').hidden=true;stop();pause();timeline=[];selected=0;filter=null;follow=true;playback=false
  $('playback').hidden=true;$('steps').textContent='▷ Xem từng bước'
  $('valid').hidden=true;$('progress').value=0
  for(const id of ['count','util','upper','pieces','delta','waste','qty','timer','desc'])$(id).textContent='—'
  for(const id of ['download','steps','first','last'])$(id).disabled=true
  for(const id of ['legend','fabric','history'])$(id).replaceChildren()
}
const methods={hfpr_block:'HFPR · Block Strategy',hfpr_anchor:'HFPR · Neo bộ đầu',hfpr:'HFPR · Phân tầng & Thu hồi',hfpr_diag:'HFPR · Beam chéo & Thu hồi',hfpr_expand:'HFPR · Nén liên tục & Mở rộng',balance:'V4+ · Cân bằng theo loại',repack:'V4+ · Tái ghép',v4:'V4 · Cụm lặp',diagonal:'V3+ · Xếp chéo',v3:'V3 · Beam + chèn',imported:'Tệp đã kiểm tra',base:'Xếp hàng',contour:'Đường viền',holes:'Lấp hốc',alns:'Sửa vùng'}
function updateStats(s){
  if(!s)return
  $('learning').hidden=$('mode').value==='contour'
  $('pipeline').hidden=s.beam===undefined
  if(s.hfpr){
    const stages={'Block Strategy':s.blockN||0,'Gieo khung P1':s.seeded||0,'Thu hồi biên':s.evictions||0,'Lần Rearrange':s.rearrange||0,'Tăng bộ ngược':s.upwardGains||0,'Nén liên tục (mm)':Math.round(s.contGainMm||0)}
    if($('mode').value==='v5')stages['Bộ nhận từ V4+']=s.importedN||0
    $('stages').replaceChildren(...Object.entries(stages).map(([key,n])=>{
      const box=document.createElement('div'),num=document.createElement('strong')
      num.textContent=fmt(n);box.append(key,num);return box
    }))
    const miss=Object.entries(s.missing||{}).map(([id,n])=>id+' × '+n).join(' · ')
    $('blocked').textContent=miss?'Pha 4 HFPR đang tìm cách chèn thêm +1 bộ — còn thiếu: '+miss:'HFPR đang chạy Block Strategy (khối lặp / tổ ong / cụm làn) → Beam xoay chéo 4 góc phần tư → Thu hồi biên phải → Nén liên tục 2 trục.'
  }else if(s.beam!==undefined){
    const stages={'Cấu hình cặp':s.pairs,'Nhánh đã xét':s.beam,'Lần dựng / sửa':s.restarts,'Lượt SA đi lùi':s.uphill,'Mảnh đã nén':s.compacted}
    if(s.v4)Object.assign(stages,{'Lượt V4':s.v4.trials,'Cụm hỗn hợp':s.v4.mixed,'Cụm ba':s.v4.triples,'Bản lặp thêm':s.v4.repeats,'Mảnh dồn trái':s.v4.shifted})
    if(s.plus)Object.assign(stages,{'Lượt hạ mục tiêu':s.plus.rollbacks,'Mảnh thu hồi':s.plus.removed,'Cụm đã tách':s.plus.split,'Cặp ghép lại':s.plus.repacked,'Lượt dùng lại bố cục':s.plus.resumes,'Lượt thử thêm bộ':s.plus.probes,'Mốc từ nhánh mới':s.plus.gains})
    $('stages').replaceChildren(...Object.entries(stages).map(([key,n])=>{
      const box=document.createElement('div'),num=document.createElement('strong')
      num.textContent=fmt(n);box.append(key,num);return box
    }))
    const miss=Object.entries(s.missing||{}).map(([id,n])=>id+' × '+n).join(' · ')
    $('blocked').textContent=miss?'Lần dựng V3 gần nhất còn thiếu trước khi sửa — '+miss:'Đang theo dõi các mảnh thiếu khi tăng mục tiêu số bộ.'
  }
  $('counters').textContent=fmt(s.insertions||0)+' lượt chèn thành công · '+fmt(s.rounds||0)+' vòng sửa · '+fmt(s.accepted||0)+' lần giữ thay đổi'
  $('arms').replaceChildren(...(s.arms||[]).map(a=>{
    const el=document.createElement('span')
    el.className='ok'
    el.textContent=a.name+' · '+a.count+' lần'+(a.count?' · thưởng TB '+fmt(100*a.reward/a.count,1)+'%':'')
    return el
  }))
  if($('mode').value==='v5'){
    $('policy').textContent=s.hfpr
      ?'Giai đoạn 2 · HFPR thử dồn hình, đặt thêm một bộ và tìm các bố cục khác. V5 giữ mốc tốt nhất đã kiểm tra.'
      :'Giai đoạn 1 · V4+ ghép cụm, thử xếp lồng các mảnh cong và cân bằng số lượng từng loại.'
    return
  }
  $('policy').textContent=s.hfpr?'HFPR chạy Block Strategy, Beam xoay chéo 4 góc phần tư, thu hồi đồng bộ ở biên phải và nén liên tục 2 trục (C++20 / JS).':s.plus?'V4+ luân phiên cách sửa vùng theo thứ tự cố định. Bộ đếm gồm cả các lần thử bị loại.':(s.rounds?'UCB1 ưu tiên cách tháo giúp giảm diện tích còn thiếu, đồng thời thử cách ít dùng.':'Solver thử lấp hốc trước khi tháo một cụm mảnh.')+' Đã dùng lại '+fmt(s.hits||0)+ ' lần tính hình học đã lưu. Thống kê gồm cả nhánh bị loại.'
}
methods.v5_expand='V5 · Dồn hình và thêm bộ'
function comparisonModes(){
  return useCppServer&&$('mode').querySelector('[value="v5"]')?['v4plus','hfpr','v5']:['v4plus','hfpr']
}
const solverNames={v4plus:'V4+',hfpr:'HFPR',v5:'V5'}
function setCompareLabel(){
  const modes=comparisonModes()
  $('compare').textContent='So sánh '+modes.map(m=>solverNames[m]).join(', ')+' · '+modes.length+' × '+$('budget').value+' s'
  $('compare').disabled=compareActive
}
$('budget').onchange=setCompareLabel
$('compare').onclick=()=>start([])
async function start(comparison=null){
  clearView()
  const myRun=++runSeq
  $('comparison').hidden=!comparison
  if(comparison){
    compareActive=true
    setCompareLabel()
    $('mode').value=comparisonModes()[comparison.length]
    $('comparison').textContent=[...comparison.map(c=>c.label),'Đang chạy '+solverNames[$('mode').value]+'…'].join('\n')
  }
  $('learning').hidden=true
  try{
    const prep=await prepareInput(input,true)
    if(myRun!==runSeq)return
    types=prep.types
    qty=prep.totalQty
    if(qty>40||types.some(t=>t.vertices?.length>256))throw Error('Vượt giới hạn mảnh hoặc đỉnh')
    seconds=Number($('budget').value)
    $('size').textContent=fmt(input.L)+' × '+fmt(input.W)+' mm'
    $('qty').textContent=qty+' mảnh/bộ · '+types.length+' loại'
    $('fabric').setAttribute('viewBox',[0,0,input.L,input.W].join(' '))
    $('run').textContent='■ Dừng và giữ kết quả'
    $('mode').disabled=$('budget').disabled=true

    const handleMessage=p=>{
      if(myRun!==runSeq)return
      if(p.error){
        if(activeStream){activeStream.close();activeStream=null}
        activeJobId=null;$('comparison').hidden=true;status(p.error,true);stop();return
      }
      updateStats(p.stats)
      $('timer').textContent=fmt(p.elapsed,2)+' s · '+fmt(p.attempt)+' lần thử'
      $('progress').value=Math.min(1,p.elapsed/seconds)
      if(p.phase==='done'){
        if(activeStream){activeStream.close();activeStream=null}
        activeJobId=null
        $('progress').value=1
        status('Đã lưu '+p.n+' bộ tốt nhất. '+(p.n===p.upper?'Đã đạt cận diện tích.':'Chưa tìm được cách xếp '+(p.n+1)+' bộ trong thời gian đã chọn.'))
        const wasCompare=comparison
        stop()
        if(wasCompare){
          const name=solverNames[$('mode').value]
          const foundAt=timeline.length?timeline.at(-1).elapsed:p.elapsed
          const label=name+'   ·   '+p.n+' bộ   ·   '+fmt(100*p.utilization,2)+'%   ·   đạt mốc sau '+fmt(foundAt,3)+' s   ·   '+(methods[p.method]||p.method)
          wasCompare.push({n:p.n,label,name,history:timeline,done:p,mode:$('mode').value})
          if(wasCompare.length<comparisonModes().length)return start(wasCompare)
          const highest=Math.max(...wasCompare.map(x=>x.n))
          const panel=$('comparison')
          panel.textContent=wasCompare.map(x=>x.label).join('\n')+'\n'+wasCompare.filter(x=>x.n===highest).map(x=>x.name).join(', ')+' đạt kết quả cao nhất với '+highest+' bộ. Ngân sách '+seconds+' giây mỗi lượt.\n'
          const buttons=wasCompare.map(item=>{
            const btn=document.createElement('button')
            btn.textContent='Xem bố cục '+item.name
            btn.onclick=()=>{
              buttons.forEach(b=>b.setAttribute('aria-pressed',String(b===btn)))
              timeline=item.history
              $('mode').value=item.mode
              filter=null;playback=false
              updateStats(item.done.stats)
              $('timer').textContent=fmt(item.done.elapsed,2)+' s · '+fmt(item.done.attempt)+' lần thử'
              status(item.name+' · '+item.n+' bộ hoàn chỉnh. Chọn mốc để xem hoặc tải JSON.')
              if(timeline.length)show(timeline.length-1)
            }
            panel.append(btn)
            return btn
          })
          buttons[wasCompare.map(x=>x.n).lastIndexOf(highest)].click()
        }
        return
      }
      if(p.placements){
        timeline.push(p)
        if(follow)show(timeline.length-1,true)
        else {historyButtons();$('last').className=''}
      }
      status('Đã có '+p.n+' bộ · Đang thử '+(p.n+1)+' bộ với '+((p.n+1)*qty)+' mảnh.')
    }

    if(useCppServer){
      status('Đang chạy tối ưu (C++ engine)…')
      const started=await apiPost('/api/solve',{input,seconds,mode:$('mode').value,seed:comparison||$('mode').value==='v5'?42:1})
      if(myRun!==runSeq){
        fetch('/api/stop',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({jobId:started.jobId})}).catch(()=>{})
        return
      }
      activeJobId=started.jobId
      activeStream=new EventSource('/api/events?id='+encodeURIComponent(activeJobId))
      activeStream.onerror=()=>{
        if(!activeStream)return
        $('comparison').hidden=true;status('Không kết nối được C++ solver',true);stop()
      }
      activeStream.onmessage=({data})=>handleMessage(JSON.parse(data))
    }else{
      if($('mode').value==='v5')throw Error('V5 cần máy chủ C++. Hãy chạy fabric_v5.exe --serve.')
      status('Đang dựng bố cục theo hàng (JS offline)…')
      worker=new Worker(workerUrl)
      worker.onerror=e=>{$('comparison').hidden=true;status(e.message||'Không chạy được solver',true);stop()}
      worker.onmessage=({data})=>handleMessage(data)
      worker.postMessage({input,seconds,mode:$('mode').value})
    }
  }catch(e){$('comparison').hidden=true;status(e.message,true);stop();return}
}
function historyButtons(){
  $('history').replaceChildren(...timeline.map((p,i)=>{
    const button=document.createElement('button')
    button.textContent=p.n+' bộ · '+(methods[p.method]||p.method)
    button.className=i===selected?'active':''
    button.title=fmt(p.elapsed,3)+' giây'
    button.onclick=()=>show(i)
    return button
  }))
}
function show(i,live=false){
  pause();pairMode=false;follow=live;selected=i
  const p=current(),gain=p.n-timeline[0].n
  $('first').className=i===0?'active':''
  $('last').className=i===timeline.length-1&&i>0?'active':''
  for(const id of ['download','first','last'])$(id).disabled=false
  $('valid').hidden=!p.validated
  $('steps').disabled=!p.placements.length||p.method==='imported'
  $('count').textContent=p.n
  $('delta').textContent=gain?'+'+gain+' bộ so với mốc đầu':(p.method==='hfpr_block'?'Chiến lược 0 · Block Strategy':p.method==='hfpr_anchor'?'Pha 1 · Neo bộ đầu (Anytime)':'Mốc khởi đầu')
  $('util').textContent=fmt(p.utilization*100,2)+'%'
  $('waste').textContent='Thừa '+fmt((1-p.utilization)*input.L*input.W/1e6,3)+' m²'
  $('upper').textContent=p.upper+' bộ'
  $('pieces').textContent=fmt(p.placements.length)
  $('method').textContent=i?(methods[p.method]||p.method)+' · Từ '+timeline[i-1].n+' lên '+p.n+' bộ':(p.method.startsWith('hfpr')?(methods[p.method]||p.method)+' · '+p.n+' bộ':'Bước đầu · Xếp theo hàng')
  $('desc').textContent=i?'Mục tiêu là xếp đủ '+p.n*qty+' mảnh. Solver dựng lại theo đường viền, thử bốn hướng xoay và lưu khi đủ bộ. Mốc này tiết kiệm '+fmt((p.utilization-timeline[0].utilization)*input.L*input.W/1e6,3)+' m² so với xếp hàng.':'Mỗi mảnh nằm trong một hộp chữ nhật. Solver ghép các hộp theo hàng với khe 1,001 mm. Các phần lõm nằm trong hộp vẫn còn trống.'
  if(p.method==='holes'||p.method==='alns'){
    const count=p.trace.filter(a=>a.hole).length
    $('desc').textContent='Trong '+p.placements.length+' mảnh có '+count+' mảnh được chèn bằng cách tìm khoảng trống ngoài và trong đường biên. Chọn “Xem từng bước” để đến lần chèn đầu tiên.'
  }
  const counts=new Map()
  for(const tr of p.trace)if(tr.pair)counts.set(tr.pair,(counts.get(tr.pair)||0)+1)
  p.groups=new Set([...counts.keys()].filter(k=>counts.get(k)>=2))
  $('pairs').hidden=p.groups.size===0
  if(p.method==='v5_expand'){
    $('desc').textContent='HFPR nhận khung V4+, thử dồn các mảnh theo hai trục và xếp thêm một bộ hoàn chỉnh.'
  }
  if(p.method==='hfpr_block'){
    $('desc').textContent='Chiến lược 0 (Block Strategy): đóng khối lặp tuần hoàn 1–2 bộ, lưới tổ ong lục giác 90.69% (nếu có hình tròn) hoặc lát làn cụm lặp AA/AB/BA/ABA/BAB kèm nén ràng buộc trái.'
  }
  if(p.method==='hfpr_anchor'){
    $('desc').textContent='Pha 1 HFPR: Đã gieo khung mảnh lớn nhất và neo thành công bộ hoàn chỉnh đầu tiên để đảm bảo có nghiệm hợp lệ sớm (Anytime).'
  }
  if(['hfpr','hfpr_diag','hfpr_expand'].includes(p.method)){
    const hCount=p.trace.filter(a=>a.hole).length
    $('desc').textContent=(p.method==='hfpr_expand'
      ?'HFPR Nén vector liên tục 2 trục đa hướng + ALNS mở rộng: đã xóa độ rơ lưới 2 mm và chèn thành công thêm bộ hoàn chỉnh mới. '
      :p.method==='hfpr_diag'
      ?'HFPR Beam-Skyline xoay chéo 4 góc phần tư (±3°, ±6°, ±9°) + tách dải dài (Strip Deferral) + nén liên tục trước khi lấp khe. '
      :'HFPR (Gieo P1 → Cân bằng từng tầng → Thu hồi biên phải → Rearrange & thăm dò n+1). ')
      +(p.trace.length?'Giữ '+p.groups.size+' cặp lồng nhau và '+hCount+' mảnh chèn vào khe trống.':'Nghiệm đã qua kiểm tra hình học nội bộ 100%.')
  }
  if(['balance','repack','v4','diagonal','v3'].includes(p.method)){
    $('desc').textContent='Sau khi xét các nhánh, solver giữ '+p.groups.size+' cặp nguyên vẹn và '+p.trace.filter(a=>a.hole).length+' mảnh chèn riêng. Các cặp có thể được tách khi sửa vùng.'
  }
  if(p.method==='diagonal'){
    const tilted=p.trace.filter(t=>Math.abs(t.angle/90-Math.round(t.angle/90))>1e-6).length
    const first=new Map()
    let mixed=0
    p.trace.forEach((tr,j)=>{
      if(!p.groups.has(tr.pair))return
      const type=p.placements[j].piece_id
      if(first.has(tr.pair)&&first.get(tr.pair)!==type)mixed++
      first.set(tr.pair,type)
    })
    $('desc').textContent=tilted+' mảnh xoay chéo · '+p.groups.size+' cặp, trong đó '+mixed+' cặp khác loại. Các dải dài và mảnh nhỏ được chèn sau khi dựng cụm chính.'
  }
  $('pairs').textContent=['balance','repack','v4'].includes(p.method)?'Xem cụm rập':'Xem cặp rập'
  if(['balance','repack','v4'].includes(p.method)){
    const members=new Map()
    p.trace.forEach((tr,j)=>{
      if(!p.groups.has(tr.pair))return
      if(!members.has(tr.pair))members.set(tr.pair,new Set())
      members.get(tr.pair).add(p.placements[j].piece_id)
    })
    const mixed=[...members.values()].filter(g=>g.size>1).length
    const triples=[...counts.values()].filter(n=>n===3).length
    $('desc').textContent=p.groups.size+' cụm gồm '+triples+' cụm ba mảnh. Có '+mixed+' cụm khác loại và '+p.trace.filter(a=>a.hole).length+' mảnh chèn riêng. Chọn Xem cụm rập để nối tâm các thành viên.'
  }
  if(p.method==='balance')$('desc').textContent='Chèn theo từng loại và thu hồi mảnh dư khi cần. '+$('desc').textContent
  if(p.method==='repack')$('desc').textContent='Dùng lại bố cục và thử chèn thêm bộ sau khi sửa vùng. '+$('desc').textContent
  if(p.method==='imported'){
    $('delta').textContent='Từ tệp kết quả'
    $('method').textContent='Kiểm tra tọa độ đầu ra'
    $('desc').textContent='Các mảnh khớp dữ liệu đang chọn, đủ số lượng, nằm trong vải và giữ khe 1 mm theo bộ kiểm tra nội bộ. Tệp này chỉ lưu tọa độ cuối.'
    $('first').disabled=$('last').disabled=true
    $('first').className=''
  }
  $('seek').max=p.placements.length
  $('seek').value=p.method==='diagonal'?(p.trace.findIndex(t=>Math.abs(t.angle%90)>1e-6)+1||1):['balance','repack','v4','diagonal','v3'].includes(p.method)&&p.groups.size?2:p.trace.findIndex(a=>a.hole)+1||Math.min(12,p.placements.length)
  if(!p.placements.length)playback=false
  historyButtons();render()
}
function render(preview=null){
  const p=current(),svg=$('fabric'),index=playback?Number($('seek').value)-1:p.placements.length-1
  $('steps').textContent=playback?'Đóng từng bước':'▷ Xem từng bước'
  $('playback').hidden=!playback
  $('pairnote').hidden=!pairMode
  $('pairnote').textContent=p.groups.size+' cụm được giữ. Các mảnh cùng cụm có chung màu và đường nối tâm hộp. Các mảnh rời được làm mờ.'
  $('pairs').className=pairMode?'active':''
  const centers=new Map()
  const group=document.createElementNS(svg.namespaceURI,'g')
  group.setAttribute('transform','translate(0 '+input.W+') scale(1 -1)')
  const node=(tag,attrs)=>{
    const e=document.createElementNS(svg.namespaceURI,tag)
    for(const [k,v] of Object.entries(attrs))e.setAttribute(k,v)
    group.append(e);return e
  }
  const edge=new Float64Array(Math.ceil(input.W/2)+3)
  for(let i=0;i<=index;i++){
    const a=p.placements[i],j=types.findIndex(t=>t.id===a.piece_id),t=types[j],focus=playback&&i===index
    if(playback&&i<index&&p.trace.length){
      const tr=p.trace[i],v=views(t)[tr.slot],right=v.right||(v.profile??=FabricSolver.profile(t,v)).right
      for(let r=0;r<right.length;r++)edge[tr.row+r]=Math.max(edge[tr.row+r],tr.x+right[r])
    }
    if(playback&&!p.trace.length){
      const xs=a.center?[a.center[0]-t.radius,a.center[0]+t.radius]:a.vertices.map(q=>q[0])
      const ys=a.center?[a.center[1]-t.radius,a.center[1]+t.radius]:a.vertices.map(q=>q[1])
      node('rect',{x:Math.min(...xs),y:Math.min(...ys),width:Math.max(...xs)-Math.min(...xs),height:Math.max(...ys)-Math.min(...ys),fill:'#c4d0cf',stroke:'#4d686a','stroke-width':2})
    }
    if(focus&&p.trace.length)node('polyline',{points:Array.from(edge,(x,k)=>x+','+(k*2-2)).join(' '),fill:'none',stroke:'#192e50','stroke-width':7})
    const el=a.center?node('circle',{cx:a.center[0],cy:a.center[1],r:t.radius}):node('polygon',{points:a.vertices.map(q=>q.join(',')).join(' ')})
    el.setAttribute('fill',focus?'#ff9829':palette[j%palette.length])
    el.setAttribute('stroke',focus?'#a63909':'#173c4455')
    el.setAttribute('stroke-width',focus?6:1)
    el.setAttribute('opacity',playback?(focus?1:.5):filter===null||filter===j?1:.1)
    const title=document.createElementNS(svg.namespaceURI,'title')
    title.textContent=a.piece_id+' · Bộ '+a.set_id
    el.append(title)
    if(pairMode){
      const tr=p.trace[i]
      if(!p.groups.has(tr?.pair)){el.setAttribute('opacity',.1);continue}
      el.setAttribute('fill',palette[tr.pair%palette.length])
      const v=views(t)[tr.slot],center=[tr.x+v.w/2,tr.row*2+v.h/2]
      const other=centers.get(tr.pair)
      title.textContent+=' · Cụm '+tr.pair
      if(other){
        node('line',{x1:center[0],y1:center[1],x2:other[0],y2:other[1],stroke:'#153034','stroke-width':5})
        for(const [cx,cy] of [center,other])node('circle',{cx,cy,r:8,fill:'#fff',stroke:'#153034','stroke-width':3})
      }else centers.set(tr.pair,center)
    }
  }
  const chosen=p.trace[index]
  if(playback&&chosen&&preview!==null&&preview!==chosen.slot){
    const t=types.find(t=>t.id===p.placements[index].piece_id)
    const v=views(t)[preview],alt=chosen.choices[preview]
    const c=Math.cos(v.angle),s=Math.sin(v.angle)
    node('polygon',{points:t.vertices.map(([x,y])=>[alt.x-v.minx+c*x-s*y,alt.y-v.miny+s*x+c*y].join(',')).join(' '),
      fill:'#9056cc40',stroke:'#6821a6','stroke-width':6,'stroke-dasharray':'13 6'})
  }
  svg.replaceChildren(group)
  $('legend').replaceChildren(...types.map((t,j)=>{
    const button=document.createElement('button'),swatch=document.createElement('i')
    swatch.style.background=palette[j%palette.length]
    button.append(swatch,t.id+' × '+t.quantity)
    button.className=filter===j?'active':''
    button.onclick=()=>{pause();pairMode=false;playback=false;filter=filter===j?null:j;render()}
    return button
  }))
  if(!playback)return
  const tr=p.trace[index],id=p.placements[index].piece_id
  $('position').textContent='Mảnh '+(index+1)+' / '+p.placements.length
  $('why').textContent=tr?'Đường xanh đậm là mép đã chiếm trước khi đặt '+id+'. Mảnh cam được đặt ở góc '+tr.angle+'° với điểm thấp nhất.':'Hộp xám là diện tích dành riêng cho mỗi mảnh. Mảnh cam '+id+' được đưa vào vị trí tối ưu trong bố cục.'
  $('angles').replaceChildren()
  if(tr)for(const [slot,v] of views(types.find(t=>t.id===id)).slice(0,tr.choices.length).entries()){
    const angle=fmt(v.angle*180/Math.PI,2)
    const chip=document.createElement('button'),cost=tr.choices[slot]?.cost
    chip.disabled=!Number.isFinite(cost)
    chip.onclick=()=>{pause();render(slot===preview?null:slot)}
    if(preview===slot)chip.style.borderColor='#6821a6'
    chip.textContent=angle+'° · '+(Number.isFinite(cost)?fmt(cost,2):'không vừa')
    chip.className=slot===tr.slot?'ok':'muted'
    $('angles').append(chip)
  }
  if(['balance','repack','v4','diagonal','v3'].includes(p.method)&&tr&&!tr.hole)$('why').textContent=id+' · '+fmt(tr.angle,2)+'° · '+(p.groups.has(tr.pair)?'Cặp '+tr.pair:'Mảnh đơn')+'. Nhánh được giữ sau khi xét độ khít, mép phải và các khe trống.'
  if(['balance','repack','v4'].includes(p.method)&&tr&&!tr.hole){
    $('why').textContent=id+' · '+fmt(tr.angle,2)+'° · '+(tr.pair?'Cụm '+tr.pair:'Mảnh đơn')+'. Màu cam cho biết vị trí sau khi dồn trái.'
  }
  if(tr?.hole)$('why').textContent='Mảnh cam '+id+' được chèn tại góc '+fmt(tr.angle,2)+'°. Đường xanh biểu diễn mép ngoài trước bước này.'
  if(tr&&tr.choices.length>1)$('why').textContent+=preview!==null&&preview!==tr.slot?' Viền tím cho thấy phương án '+fmt(views(types.find(t=>t.id===id))[preview].angle*180/Math.PI,2)+'° để so sánh.':' Chọn góc khác để xem vị trí thay thế.'
  $('formula').textContent=['balance','repack','v4','diagonal','v3'].includes(p.method)&&tr&&!tr.hole?'Beam Search giữ nhiều cách xếp cho các mảnh lớn. Mảnh cam thuộc bố cục cuối của nhánh được chọn.':tr?.hole?'Ở mỗi góc, solver tìm khoảng trống bên trái bằng các lát miền cấm. Điểm là tọa độ mép phải tính bằng mm. Điểm càng thấp càng tốt.':tr?'Điểm mỗi góc lấy từ vị trí tốt nhất đã thử. Solver cộng tọa độ mép phải với độ lệch so với mép trung bình nhân trọng số. Điểm thấp được ưu tiên.':'Mỗi mảnh được kiểm tra hình học chính xác với khe 1 mm và phát lại theo thứ tự trong nghiệm cuối.'
  if(['balance','repack','v4'].includes(p.method)&&tr&&!tr.hole)$('formula').textContent='V4 tính bước lặp ngang từ độ rộng lớn nhất trên các lát của cụm. Phát lại theo thứ tự xuất của nghiệm cuối.'
}
$('first').onclick=()=>show(0)
$('last').onclick=()=>show(timeline.length-1,true)
$('pairs').onclick=()=>{pause();follow=false;playback=false;filter=null;pairMode=!pairMode;render()}
$('steps').onclick=()=>{pause();pairMode=false;follow=false;filter=null;playback=!playback;render()}
$('seek').oninput=()=>{pause();render()}
function move(step){
  $('seek').value=Number($('seek').value)+step
  render()
  if($('seek').value===$('seek').max)pause()
}
$('back').onclick=()=>{pause();move(-1)}
$('next').onclick=()=>{pause();move(1)}
$('play').onclick=()=>{
  if(tick)return pause()
  if($('seek').value===$('seek').max)$('seek').value=1
  $('play').textContent='Ⅱ Tạm dừng';tick=setInterval(()=>move(1),300)
}
$('zoom').onclick=()=>{
  const zoom=$('fabric').style.width!=='200%'
  $('fabric').style.width=zoom?'200%':'100%'
  $('zoom').textContent=zoom?'Thu nhỏ':'Phóng to 2×'
}
$('guide').onclick=()=>$('info').showModal()
$('close').onclick=()=>$('info').close()
$('run').onclick=()=>{if(worker||activeStream||activeJobId){if(compareActive)$('comparison').hidden=true;stop();status('Đã dừng tìm kiếm. Các mốc đã kiểm tra được giữ lại.')}else start()}
$('download').onclick=()=>{
  const a=document.createElement('a')
  a.href=URL.createObjectURL(new Blob([JSON.stringify({placements:current().placements})],{type:'application/json'}))
  a.download=current().method+'_layout_'+current().n+'.json';a.click();setTimeout(()=>URL.revokeObjectURL(a.href),1000)
}
for(const id of Object.keys(samples))$('sample').add(new Option('set_'+id,id))
$('sample').onchange=()=>{input=samples[$('sample').value];start()}
let added=0
$('file').onchange=async()=>{
  const files=Array.from($('file').files)
  if(!files.length)return
  $('file').value=''
  const failed=[],ids=[]
  for(const f of files){
    try{
      const data=JSON.parse(await f.text())
      const prep=await prepareInput(data,true)
      const t=prep.types
      if(!Number.isInteger(data.L)||!Number.isInteger(data.W)||data.L>6000||data.W>1500||t.length>30||t.some(x=>x.vertices?.length>256)||prep.totalQty>40)throw Error()
      const id='upload'+(++added)
      samples[id]=data
      $('sample').add(new Option(added+' · '+f.name,id))
      ids.push(id)
    }catch{failed.push(f.name)}
  }
  $('filesNotice').textContent='Đã thêm '+ids.length+' bộ test trong phiên này.'+(failed.length?' Bỏ qua tệp sai định dạng hoặc vượt giới hạn đề gồm '+failed.join(', '):' Chọn tên tệp trong danh sách để chạy lại.')
  if(ids.length){$('sample').value=ids[0];$('sample').onchange()}
}
setCompareLabel()
$('sample').value='000009'
$('sample').onchange()


$('solution').onchange=async()=>{
  const f=$('solution').files[0]
  if(!f)return
  $('solution').value=''
  const source=input
  try{
    const p=JSON.parse(await f.text()).placements
    if(input!==source)return
    if(!Array.isArray(p))throw Error()
    let n,upper,utilization
    if(useCppServer){
      const chk=await apiPost('/api/verify',{input,placements:p})
      if(input!==source)return
      if(!chk.valid)throw Error()
      if(!types){
        const prep=await prepareInput(input,false)
        types=prep.types;qty=prep.totalQty
      }
      n=chk.n;upper=chk.upper;utilization=chk.utilization
    }else{
      n=new Set(p.map(a=>a.set_id)).size
      if(!verify(input,p,n))throw Error()
      if(!types){
        const prep=await prepareInput(input,false)
        types=prep.types;qty=prep.totalQty
      }
      const area=types.reduce((sum,t)=>sum+t.area*t.quantity,0)
      upper=Math.floor(input.W*input.L/area)
      utilization=n*area/(input.W*input.L)
    }
    clearView()
    $('comparison').hidden=true
    $('learning').hidden=true
    $('qty').textContent=qty+' mảnh/bộ · '+types.length+' loại'
    timeline.push({method:'imported',n,placements:p,validated:true,elapsed:0,
      upper,utilization,trace:[]})
    show(0)
    status('Tệp '+f.name+' đạt kiểm tra nội bộ cho '+$('sample').selectedOptions[0].text+'.')
  }catch{
    $('filesNotice').textContent='Không thể xác nhận '+f.name+'. Kiểm tra bộ đầu vào, số lượng, tọa độ, phép xoay và khe giữa các mảnh.'
  }
}
