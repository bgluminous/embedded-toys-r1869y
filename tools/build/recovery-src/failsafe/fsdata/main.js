function $(id){return document.getElementById(id)}
function notify(msg){
  let t=$('toast')
  t.textContent=msg;t.hidden=false
  clearTimeout(notify.timer);notify.timer=setTimeout(()=>t.hidden=true,2800)
}
function go(url){location.href=url}
function ajax(url,done,error=fail,data,progress){
  let x=new XMLHttpRequest()
  x.open(data?'POST':'GET',url)
  x.timeout=300000
  if(progress)x.upload.onprogress=progress
  x.onload=()=>x.status==200?done(x.responseText):error()
  x.onerror=x.ontimeout=x.onabort=error
  x.send(data)
}
function fail(){go('/fail.html')}
function percent(n){
  $('bar').value=n
  $('pct').textContent=n+'%'
}
function json(r){try{return JSON.parse(r)}catch{}}

const targets=[
  ['rootfs','根文件系统',640],['imagefs','内核与固件',3904],
  ['uboot','引导程序',160],['nvrofs','射频校准',32],
  ['userdata','用户数据',3424],['full','整片镜像',8192],
  ['custom','自定义分区或偏移']
]
const tabs=document.querySelectorAll('nav button')
let type,parts=new Map()
function tab(n){
  tabs.forEach((b,i)=>b.setAttribute('aria-pressed',i==n))
  document.querySelectorAll('section').forEach((s,i)=>s.hidden=i!=n)
  if(n==2)loadParts()
}
function size(k){
  return k%1024?k+' KB':k/1024+' MB'
}
function init(){
  tabs.forEach((b,i)=>b.onclick=()=>tab(i))
  targets.forEach(([key,title,k],i)=>{
    let label=document.createElement('label')
    label.innerHTML='<input type="radio" name="ft" value="'+key+'"><b>'+title+'</b>'+
      (k?'<code>'+key+'</code><small>'+size(k)+'</small>':'')
    label.onchange=()=>selectType(i)
    $('types').append(label)
  })
  for(let [key,,k] of [['zloader','',32],targets[3],targets[2],targets[1],targets[0],targets[4]]){
    let b=document.createElement('button')
    b.innerHTML=key+'<small>'+size(k)+' ↓</small>'
    b.onclick=()=>backup(key)
    $('backups').append(b)
  }
  selectType(0)
  $('parts').onchange=()=>{
    if($('parts').value)$('target').value=$('parts').value
    reset()
  }
  $('target').oninput=()=>{syncTarget();reset()}
  const file=$('file'),drop=$('drop')
  drop.ondragover=e=>{e.preventDefault();drop.className='over'}
  drop.ondragleave=()=>drop.className=''
  drop.ondrop=e=>{
    e.preventDefault()
    drop.className=''
    if(!$('edit').disabled&&e.dataTransfer.files.length){
      file.files=e.dataTransfer.files
      file.onchange()
    }
  }
  file.onchange=()=>{
    let f=file.files[0]
    $('filename').textContent=f?f.name:'点击选择固件文件'
    reset()
  }
  $('upload').onclick=startUpload
  $('confirm').onclick=()=>{reset();go('/flashing.html')}
  ajax('/version',v=>{
    $('version').textContent=v.split(' [')[0].split('\n')[0]
    $('info').firstElementChild.textContent+=' · '+$('version').textContent
    $('mode').textContent='恢复模式'
    $('mode').className='ok'
  },()=>$('mode').textContent='连接失败')
  function info(t){
    $('model').textContent=t.includes('|')?t.split(' ')[0]:'探测失败'
    $('flash_info').textContent=t.replace(/ \| /g,'\n')
  }
  ajax('/get_flash_info',info,()=>info('闪存探测失败'))
  loadParts()
}
function syncTarget(){
  let v=$('target').value.trim()
  $('parts').value=parts.has(v)?v:''
}
function selectType(i){
  type=targets[i]
  $('types').children[i].firstChild.checked=true
  $('custom').hidden=type[0]!='custom'
  reset()
}
function capacity(){
  let [key,,k]=type
  if(key=='custom'){
    key=$('target').value.trim().toLowerCase()
    if(/^0x[\da-f]+$/.test(key))return 8388608-Number(key)
  }else if(key=='imagefs'&&!parts.has(key))key='firmware'
  return (parts.get(key)||k)*1024
}
function limit(){
  let f=$('file').files[0],n=capacity()
  $('limit').textContent=(f?f.size+' 字节 · ':'')+
    (n>0?'容量上限 '+(n%1024?n+' 字节':size(n/1024)):'请选择分区或输入十六进制偏移')
}
function reset(){
  $('verify').hidden=true
  $('actions').hidden=false
  limit()
}
function startUpload(){
  let f=$('file').files[0],key=type[0],max=capacity()
  if(!f||!f.size)return notify('请选择有效的固件文件')
  if(!(max>0))return notify('请检查分区名或偏移')
  if(f.size>8388608||f.size>max)return notify('文件超过目标容量')
  let fd=new FormData()
  fd.append(key,f)
  if(key=='custom'){
    key=$('target').value.trim()
    fd.append('custom_target',key)
  }
  $('edit').disabled=$('actions').hidden=true
  $('progress').hidden=false
  percent(0)
  ajax('/upload',r=>{
    let [n,md5]=r.split(' ')
    if(+n!=f.size||!/^[a-f0-9]{32}$/i.test(md5))return fail()
    $('edit').disabled=false
    $('progress').hidden=true
    $('hash').textContent=md5
    $('summary').textContent=type[1]+' · '+key+' · '+n+' 字节'
    $('verify').hidden=false
    if(!$('verify').closest('section').hidden)$('verify').scrollIntoView({block:'nearest'})
  },fail,fd,e=>{if(e.lengthComputable)percent(Math.round(e.loaded/e.total*100))})
}
function backup(key){
  if(!key)return notify('请输入分区名')
  if($('edit').disabled)return notify('请等待上传完成')
  reset()
  go('/backup?part='+encodeURIComponent(key))
}
function loadParts(){
  let st=$('status'),dd=$('parts'),tb=$('list')
  if(!tb.rows.length)st.textContent='正在读取分区表…'
  function render(r){
    let d=json(r),list=d&&Array.isArray(d.parts)?d.parts:[]
    tb.textContent=''
    parts.clear()
    dd.length=0
    dd.add(new Option('选择分区',''))
    st.textContent=!list.length?'无法读取分区表，请检查 USB 连接':
      d.has_ptable?'已识别 ZTE 分区表 · 0x31594876':'未检测到分区表，使用 v8 默认布局'
    list.forEach(({name,offset,size},i)=>{
      parts.set(name.toLowerCase(),parseInt(size))
      dd.add(new Option(name+' · '+size,name))
      let row=tb.insertRow()
      for(let v of [i+1,name,offset,size])row.insertCell().textContent=v
      let cell=row.insertCell()
      for(let action of ['刷入','备份']){
        let b=document.createElement('button')
        b.textContent=action
        b.onclick=()=>{
          if(action=='备份')return backup(name)
          if($('edit').disabled)return notify('请等待上传完成')
          tab(0)
          let j=targets.findIndex(t=>t[0]==name)
          if(j<0)$('target').value=dd.value=name
          selectType(j<0?6:j)
          $('types').scrollIntoView({block:'center'})
        }
        cell.append(b)
      }
    })
    syncTarget()
    limit()
  }
  ajax('/get_partitions',render,render)
}
function flash(){
  let phase='erase',offset=0,retry=0
  function mb(n){return (n/1048576).toFixed(2)+' MB'}
  function step(){
    ajax('/flash_step?mode='+phase+'&offset='+offset,r=>{
      let j=json(r)
      if(!j||j.status!='ok')return fail()
      retry=0
      let erase=phase=='erase',n=j.written
      percent((erase?0:50)+Math.round(50*n/j.total))
      $('detail').textContent=mb(j.done&&erase?0:n)+' / '+mb(j.total)
      $('step').textContent=(erase?'擦除 ':'写入 ')+mb(n-offset)+' · '+(erase?j.erase_ms:j.write_ms)+' ms'
      offset=n
      if(j.done){
        if(!erase){
          $('progress').hidden=true
          $('title').textContent='刷写与回读校验成功'
          $('desc').innerHTML='请断开 USB 和电源，重新上电冷启动 R1869Y。<br>再次进入恢复模式需通过 BootLoader 重新加载。'
          return
        }
        $('title').textContent='正在写入并回读校验'
        phase='write'
        offset=0
      }
      step()
    },()=>{
      if(++retry>5)return fail()
      $('step').textContent='正在重连 '+retry+' / 5'
      setTimeout(step,1000)
    })
  }
  step()
}
if($('types'))init()
else if($('step'))flash()
