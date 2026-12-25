'use strict'
const $=id=>document.getElementById(id)
// Drawn on a shared 20-unit grid. Only static paths are used as SVG markup.
const ring='M18 10a8 8 0 1 1-16 0 8 8 0 1 1 16 0Z',
  frame='M4 3h12q2 0 2 2v10q0 2-2 2H4q-2 0-2-2V5q0-2 2-2Z',
  folder='M2 5q0-2 2-2h4l2 2h6q2 0 2 2v8q0 2-2 2H4q-2 0-2-2Z',
  sheet='M4 2h8l4 4v12H4ZM11 2v5h5',
  tray='M2 13v2q0 2 2 2h12q2 0 2-2v-2'
const paths={
  plugins:'M2 2h6v6H2Zm9 3 4-4 4 4-4 4ZM2 12h6v6H2Zm10 0h6v6h-6Z',
  monitor:'M1.5 12V4q0-1.5 1.5-1.5h14q1.5 0 1.5 1.5v9q0 1.5-1.5 1.5H3q-1.5 0-1.5-1.5ZM4 9h3l2-4 2.5 7 2-4H16M10 15v3m-4 0h8',
  folder,folderplus:folder+'M10 8v6m-3-3h6',
  refresh:'M17.5 3v5h-5M3 8a7.5 7.5 0 0 1 14.5 0M2.5 17v-5h5M17 12a7.5 7.5 0 0 1-14.5 0',
  help:ring+'M7.7 7.5a2.4 2.4 0 1 1 3.5 2.1Q10 10.2 10 11.3M10 14h.01',
  info:ring+'M10 9v5m0-8h.1',
  clock:ring+'M10 5v5l3 2',
  cpu:'M4 4h12v12H4ZM7 7h6v6H7ZM7 2v2m6-2v2M7 16v2m6-2v2M2 7h2m-2 6h2m12-6h2m-2 6h2',
  mem:'M1.5 5h17v8h-17ZM5 8v2m3-2v2m4-2v2m3-2v2M3 13v2.5m3-2.5v2.5m3-2.5v2.5m5-2.5v2.5m3-2.5v2.5',
  disk:'M2 11l3-8h10l3 8v4q0 2-2 2H4q-2 0-2-2ZM2 11h16m-4 3h1m-5 0h.1',
  usb:'M6 7h8v9q0 2-2 2H8q-2 0-2-2ZM7 7V2h6v5m-4 7h2',
  trend:'M2 3v14h16M5 12l4-5 3.5 3.5L18 4',
  stats:'M3 3v14h15M6 5h7M6 9h11M6 13h4',
  partitions:frame+'M7 3v14m0-8h11',
  usage:'M8.5 2a8 8 0 1 0 9.5 9.5H8.5Z M11.5 1.5v7h7a8 8 0 0 0-7-7Z',
  search:'M14 8.5a6 6 0 1 1-12 0 6 6 0 1 1 12 0ZM12.5 13l5 5',
  scan:'M6.5 16.5H4q-2 0-2-2v-9q0-2 2-2h4l2 2h6q2 0 2 2M16 12.5a3.5 3.5 0 1 1-7 0 3.5 3.5 0 1 1 7 0Zm-1 2.5 3.5 3.5',
  upload:tray+'M10 12V2m-4 4 4-4 4 4',
  download:tray+'M10 2v10m-4-4 4 4 4-4',
  export:'M14 6V4q0-2-2-2H5Q3 2 3 4v12q0 2 2 2h7q2 0 2-2v-1M8 10.5h10M15 7l3.5 3.5L15 14',
  close:'M4 4l12 12M4 16 16 4',
  expand:'M12 2h6v6m0-6-6 6M8 18H2v-6m0 6 6-6',
  web:ring+'M2 10h16M10 2a12 12 0 0 0 0 16 12 12 0 0 0 0-16Z',
  ssh:frame+'M5 7l3 3-3 3m5 0h4',
  wifi:'M1.5 7a13 13 0 0 1 17 0M4.5 10a8.5 8.5 0 0 1 11 0M7 13a4.5 4.5 0 0 1 6 0M10 16h.1',
  adb:'M2 15a8 8 0 0 1 16 0ZM6 8 4 4m10 4 2-4M7 11.5h.1m5.9 0h.1',
  network:'M7 2h6v5H7ZM2 13h5v5H2Zm11 0h5v5h-5ZM10 7v3m-5.5 3v-3h11v3',
  vpn:'M10 2l7 3v5q0 5-7 8-7-3-7-8V5ZM7 10l2 2 4-5',
  relay:'M2 6h15l-4-4M18 14H3l4 4',
  box:'M10 1.5 18 6v8l-8 4.5L2 14V6ZM2 6l8 4.5L18 6m-8 4.5v8M6 4l8 4.5',
  log:'M6 18h9a2 2 0 0 0 2-2V3H5v11M8 7h6m-6 3h5M15 18a2 2 0 0 1-2-2v-2H2v2a2 2 0 0 0 2 2h2',
  settings:'M8 1.75h4l.5 2.1 2 1.2 2.2-.5 1.8 3.2-1.6 1.5v1.6l1.6 1.5-1.8 3.2-2.2-.5-2 1.2-.5 2H8l-.5-2-2-1.2-2.2.5-1.8-3.2 1.6-1.5v-1.6L1.5 7.75l1.8-3.2 2.2.5 2-1.2ZM13 10a3 3 0 1 1-6 0 3 3 0 0 1 6 0Z',
  lock:'M5 9h10v8H5ZM7 9V6a3 3 0 0 1 6 0v3M10 12.5v1.5',
  logout:'M8 3H4Q2 3 2 5v10q0 2 2 2h4M13 6l4 4-4 4m4-4H7',
  stop:'M5.5 4h9Q16 4 16 5.5v9q0 1.5-1.5 1.5h-9Q4 16 4 14.5v-9Q4 4 5.5 4Z',start:'M5 4q0-1.5 1.5-.6L17 10 6.5 16.6Q5 17.5 5 16Z',
  reload:'M17.5 11a7.5 7.5 0 1 1-1.4-5.4L17.5 7M17.5 2v5h-5',
  restart:'M10 2v7M5.5 5a7 7 0 1 0 9 0',
  up:'M6 4v9q0 3 3 3h8M2 8l4-4 4 4',
  edit:'M3 13.5 14 2.5 17.5 6 6.5 17H3ZM11.5 5l3.5 3.5M11 17h6',
  rename:'M8.5 2h5M11 2v16m-2.5 0h5M7.5 5H3q-1 0-1 1v8q0 1 1 1h4.5m7-10H17q1 0 1 1v8q0 1-1 1h-2.5',
  trash:'M2 5h16M7 5V2h6v3M4 5l1 12q0 1 1 1h8q1 0 1-1l1-12M8 9v5m4-5v5',
  calc:'M4 2h12v16H4ZM4 8h12M8 11h.1m3.9 0h.1M8 15h.1m3.9 0h.1',
  file:sheet,text:sheet+'M7 11h6m-6 3h4',
  code:'M6 6l-4 4 4 4m8-8 4 4-4 4M12 3 8 17'
}
const icon=k=>'<svg class="icon" viewBox="0 0 20 20" aria-hidden="true"><path d="'+paths[k]+'"/></svg>'
for(let n of document.querySelectorAll('[data-i]')){
  n.insertAdjacentHTML('afterbegin',icon(n.dataset.i))
  if(n.ariaLabel)n.title=n.ariaLabel
}
$('address').textContent=location.host
const modal=$('modal'), content=$('content'), list=$('list'), search=$('search'), tabs=[...$('tabs').children]
const labels={running:'运行中',disabled:'已禁用',stopped:'已停止',failed:'加载失败',backoff:'退避重试',starting:'启动中',
  stop:'停止',start:'启动',restart:'重启',reload:'重载',disable:'禁用',enable:'启用','autostart-on':'开启自动启动','autostart-off':'关闭自动启动',uninstall:'卸载',scan:'扫描插件源',upload:'上传 .xil'}
const info={web:'Web 管理服务',ssh:'远程终端',wifi:'无线网络',adb:'Android 调试桥'}
const services={http:'web',dns:'network',ddns:'network',mqtt:'network',ntp:'clock',vpn:'vpn',proxy:'relay',frpc:'relay',sftp:'folder',syslog:'log',netmon:'monitor',uart:'usb'}
function fileIcon(e){
  if(e.type=='dir')return 'folder'
  if(/\.xil$/i.test(e.name))return 'box'
  if(/\.(cfg|ini|conf)$/i.test(e.name))return 'settings'
  if(/\.(sh|js|css|html?|xml|json)$/i.test(e.name))return 'code'
  return e.text?'text':'file'
}
// Visible controls are icon-only. Keep a native hint and a name for screen readers.
function mark(button,key,label,target,hint=label){
  button.innerHTML=icon(key)
  button.title=hint
  button.setAttribute('aria-label',label+' '+target)
  return button
}
function add(parent,tag,text,cls){
  let n=document.createElement(tag)
  if(text!=null)n.textContent=text
  if(cls)n.className=cls
  parent.append(n)
  return n
}
function btn(parent,text,fn,cls){
  let b=add(parent,'button',text,cls)
  b.onclick=fn
  return b
}
function cfgField(form,label,input){
  add(form,'label',label)
  form.append(input)
  return input
}
function put(n,v){if(n.textContent!==v)n.textContent=v}
const time=()=>new Date().toTimeString().slice(0,8)
let notice
function toast(msg,bad=false,ms){
  let t=$('toast')
  t.className=bad?'bad':''
  t.textContent=msg
  t.hidden=false
  clearTimeout(notice)
  notice=setTimeout(()=>t.hidden=true,ms||(bad?5000:2600))
}
function download(name,body){
  let a=document.createElement('a')
  a.href=URL.createObjectURL(new Blob([body],{type:'text/plain;charset=utf-8'}))
  a.download=name
  a.click()
  setTimeout(()=>URL.revokeObjectURL(a.href),5000)
}
// Login overlay + API authentication. Static assets and /api/health, /api/session,
// /api/login, /api/logout are public; all other APIs require the session cookie.
const loginEl=$('login'),loginForm=$('loginForm'),loginPwd=$('loginPwd'),loginBtn=$('loginBtn'),loginMsg=$('loginMsg'),loginTip=$('loginTip')
const rawFetch=window.fetch.bind(window)
let loginShown=false,loginIsDefault=false
function setLoginMsg(msg){loginMsg.textContent=msg||''}
function applyLoginInfo(info){
  loginIsDefault=!!(info&&info.default_password)
  if(loginIsDefault){
    loginPwd.placeholder='默认密码 r1869y'
    loginPwd.value='r1869y'
    loginTip.textContent='当前仍为默认密码 r1869y，可直接点击登录；登录后请在右上角锁图标或“插件使用指南”中修改。'
  }else{
    loginPwd.placeholder='管理密码'
    loginPwd.value=''
    loginTip.textContent='请输入管理密码；登录后可在右上角锁图标或“插件使用指南”中修改登录密码或退出登录。'
  }
}
function showLogin(msg){
  if(loginShown){if(msg)setLoginMsg(msg);return}
  loginShown=true
  for(let k in timers)clearTimeout(timers[k])
  clearInterval(tick)
  loginEl.hidden=false
  setLoginMsg(msg||'')
  setTimeout(()=>{loginPwd.focus();loginPwd.select()},30)
}
window.fetch=async function(input,init){
  let resp=await rawFetch(input,init)
  let url=typeof input==='string'?input:(input&&input.url)||''
  if(resp.status===401&&!/\/api\/(login|password)(?:\?|$)/.test(url))showLogin('登录已过期，请重新登录')
  return resp
}
loginForm.addEventListener('submit',async e=>{
  e.preventDefault()
  let pwd=loginPwd.value
  if(!pwd)return setLoginMsg('请输入密码')
  loginBtn.disabled=true
  setLoginMsg('')
  try{
    let resp=await rawFetch('/api/login',{method:'POST',cache:'no-store',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({password:pwd})})
    let j
    try{j=await resp.json()}catch{throw Error('设备返回异常响应')}
    if(!resp.ok||!j.ok)throw Error(j.error||'登录失败')
    loginPwd.value=''
    location.reload()
  }catch(err){
    setLoginMsg(err&&err.message?err.message:'登录失败')
    loginBtn.disabled=false
    loginPwd.focus();loginPwd.select()
  }
})
async function logout(){
  try{await rawFetch('/api/logout',{method:'POST',cache:'no-store'})}catch(e){}
  location.reload()
}
function confirmLogout(){
  popup('退出登录？','')
  add(content,'p','退出后当前浏览器会话失效，需要重新输入管理密码登录。')
  action('取消',closePanel)
  action('确认退出',logout,'primary danger')
}
function changePassword(){
  popup('修改登录密码','')
  let form=add(content,'div',null,'cfgform')
  let oldp=cfgField(form,'原密码',Object.assign(document.createElement('input'),{type:'password',maxLength:64,autocomplete:'current-password'}))
  let newp=cfgField(form,'新密码',Object.assign(document.createElement('input'),{type:'password',maxLength:64,autocomplete:'new-password'}))
  let newp2=cfgField(form,'确认新密码',Object.assign(document.createElement('input'),{type:'password',maxLength:64,autocomplete:'new-password'}))
  add(content,'p','新密码长度 4..64 字节；修改后其他已登录页面需重新登录。','cfgmeta')
  action('取消',closePanel)
  action('保存新密码',async()=>{
    if(busy)return
    if(newp.value.length<4||newp.value.length>64)return toast('新密码长度需为 4..64 字节',true)
    if(newp.value!==newp2.value)return toast('两次输入的新密码不一致',true)
    busy=true
    try{
      let resp=await rawFetch('/api/password',{method:'POST',cache:'no-store',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({old:oldp.value,new:newp.value})})
      let j
      try{j=await resp.json()}catch{throw Error('设备返回异常响应')}
      if(!resp.ok||!j.ok)throw Error(j.error||'修改失败')
      loginIsDefault=false
      closePanel()
      toast('登录密码已修改')
    }catch(err){toast(err&&err.message?err.message:'修改失败',true)}
    finally{busy=false}
  },'primary')
  setTimeout(()=>oldp.focus(),30)
}

const pluginColors={web:'#5be5b0',ssh:'#4ec9e0',wifi:'#b9e35b',adb:'#8b7cf6'}
const extraColors=['#ff8fab','#f7c948','#7ee0d0','#d4a5ff','#ff9f6e','#6fb3ff']
function pluginColor(id){
  if(Object.hasOwn(pluginColors,id))return pluginColors[id]
  let h=0
  for(let i=0;i<id.length;i++)h=(h*31+id.charCodeAt(i))>>>0
  return extraColors[h%extraColors.length]
}
// The outer ring uses device totals. The inner ring uses the plugin subtotal.
const pieTip=$('memtip')
let hotSlice,hotRow
function clearSlice(){
  pieTip.hidden=true
  hotSlice?.classList.remove('hot')
  hotSlice=null
  if(hotRow){hotRow.classList.remove('memhot');hotRow=null}
}
function showSlice(slice,fromRow=false){
  clearSlice()
  if(!slice)return
  hotSlice=slice
  slice.classList.add('hot')
  let svg=slice.ownerSVGElement,s=slice.item
  if(s.id){
    hotRow=rows.get(s.id)
    hotRow?.classList.add('memhot')
  }
  if(fromRow)return
  pieTip.replaceChildren()
  add(pieTip,'b',s.name).style.setProperty('--c',s.color)
  add(pieTip,'span',s.value)
  pieTip.hidden=false
  let r=svg.getBoundingClientRect(),w=pieTip.offsetWidth
  pieTip.style.left=Math.max(8,Math.min(innerWidth-w-8,r.left+(r.width-w)/2))+'px'
  let y=r.top-pieTip.offsetHeight-4
  pieTip.style.top=(y<6?r.bottom+4:y)+'px'
}
window.onscroll=window.onresize=clearSlice
const sliceFor=id=>[...$('memstack').children].find(c=>c.item.id===id)
function paintPie(svg,parts){
  let pos=0,inner=false,i=0
  for(let s of parts){
    if(!(s.pct>0))continue
    if(s.id&&!inner){pos=0;inner=true}
    let c=svg.children[i++]
    if(!c){
      c=document.createElementNS(svg.namespaceURI,'circle')
      c.setAttribute('pathLength',100)
      c.setAttribute('tabindex',0)
      c.setAttribute('role','img')
      c.onmouseenter=c.onfocus=()=>showSlice(c)
      c.onmouseleave=c.onblur=clearSlice
      svg.append(c)
    }
    if(c===hotSlice&&(c.item.name!==s.name||c.item.id!==s.id))clearSlice()
    if(!s.value)s.value=kb(s.kb)+' · '+s.pct.toFixed(1)+'%'
    let label=s.name+' '+s.value
    if(c.item?.pct!==s.pct||c.pos!==pos||c.item.color!==s.color||c.item.id!==s.id){
      c.setAttribute('r',s.id?13.5:27)
      c.classList.toggle('plugin',!!s.id)
      c.style.color=s.color
      c.setAttribute('stroke-dasharray',s.pct+' 100')
      c.setAttribute('stroke-dashoffset',-pos)
      c.pos=pos
    }
    c.item=s
    if(c.getAttribute('aria-label')!==label){
      c.setAttribute('aria-label',label)
      if(c===hotSlice&&!pieTip.hidden)showSlice(c)
    }
    pos+=s.pct
  }
  while(svg.children.length>i){
    if(svg.lastChild===hotSlice)clearSlice()
    svg.lastChild.remove()
  }
}
function drawMemory(m){
  let id=pieTip.hidden&&hotRow?.plugin.id
  let total=Math.max(1,m.total_kb),used=Math.max(0,Math.min(total,m.used_kb))
  let cache=Math.min(total-used,(m.buffers_kb||0)+(m.cached_kb||0)),free=total-used-cache
  let running=plugins.filter(p=>p.pid>0&&p.mem_kb>0).sort((a,b)=>b.mem_kb-a.mem_kb)
  let sum=running.reduce((n,p)=>n+p.mem_kb,0)
  let slices=[
    {name:'已用内存',color:'var(--mint)',pct:100*used/total,value:kb(used)+' · 系统 '+kb(Math.max(0,used-sum))+' · 插件 '+kb(sum)},
    {name:'缓存',color:'#4f6b78',kb:cache,pct:100*cache/total},
    {name:'空闲',color:'#343b42',kb:free,pct:100*free/total}
  ]
  for(let p of running){
    let pct=100*p.mem_kb/sum
    slices.push({id:p.id,name:p.id,color:pluginColor(p.id),pct,
      value:kb(p.mem_kb)+' · 占插件内存 '+pct.toFixed(1)+'% · 占总内存 '+(100*p.mem_kb/total).toFixed(1)+'%'})
  }
  paintPie($('memstack'),slices)
  if(id&&!hotSlice)showSlice(sliceFor(id),true)
}
function drawStorage(u){
  let pct=Math.min(100,Math.max(0,u.use_pct||0))
  paintPie($('diskpie'),[
    {name:'已用存储',color:pct>=90?'#ffbc79':pct>=75?'#f7c948':'var(--mint)',kb:u.used_kb,pct},
    {name:'可用存储',color:'#343b42',kb:u.free_kb,pct:100-pct}
  ])
}
const meters=[['CPU 使用率','cpu'],['内存使用率','mem'],['用户存储','disk']].map(([title,k])=>{
  let n=add($('stats'),'div')
  let viz=k=='cpu'?'<i></i>':'<svg class="pie" id="'+(k=='mem'?'memstack':'diskpie')+'" viewBox="-36 -36 72 72" role="group" aria-label="'+(k=='mem'?'内存组成，内环为插件占比':'用户存储组成')+'"></svg>'
  n.innerHTML='<span>'+icon(k)+title+'</span><strong>–</strong>'+viz+'<small>–</small>'
  return (pct,meta)=>{
    let v=Math.max(0,Math.min(100,pct)).toFixed(1)
    if(n.dataset.value!==v){
      n.dataset.value=v
      n.children[1].innerHTML=v+'<em>%</em>'
      if(k=='cpu')n.style.setProperty('--pct',v+'%')
    }
    put(n.lastChild,meta)
  }
})
const bytes=n=>(n||0)>=1048576?((n||0)/1048576).toFixed(2)+' MiB':(n||0)>=1024?((n||0)/1024).toFixed(1)+' KiB':(n||0)+' B'
const kb=n=>n>=1048576?(n/1048576).toFixed(2)+' GiB':n>=1024?(n/1024).toFixed(1)+' MiB':n+' KiB'
function clock(n){
  let t=new Date(n*1000).toISOString()
  return n>=86400?Math.floor(n/86400)+'天 '+t.slice(11,13)+'时':t.slice(11,19)
}
let sys,stamp,monitor,partsKey,historyData=[],tick
function uptime(){
  if(sys&&!sysError)put($('uptime'),clock(Math.floor(sys.uptime+(performance.now()-stamp)/1000)))
}
function fileSpace(u){
  let bar=$('fspacebar'),txt=$('fspacetext')
  if(!bar||!txt||!u)return
  let pct=Math.max(0,Math.min(100,u.use_pct||0))
  let totalBlocks=Math.round((u.total_kb||3488)/32)
  if(typeof sys!=='undefined'&&sys&&sys.mtd){let um=sys.mtd.find(x=>x.name==='userdata');if(um&&um.blocks)totalBlocks=um.blocks}
  let filled=Math.max(0,Math.min(totalBlocks,Math.ceil((u.used_kb||0)/32)))
  bar.style.setProperty('--pct',pct.toFixed(1)+'%')
  bar.classList.toggle('warn',pct>=75&&pct<90)
  bar.classList.toggle('hot',pct>=90)
  bar.setAttribute('aria-valuenow',pct.toFixed(1))
  bar.title='用户存储整分区（mtd5 userdata，statvfs）：已用 '+kb(u.used_kb)+' / '+kb(u.total_kb)+' · 可用 '+kb(u.free_kb)+' · '+filled+' / '+totalBlocks+' 块（每块 32 KiB）；包含全部目录文件与 JFFS2 开销，不等于当前目录总和'
  if(txt)txt.title=bar.title
  put(txt,'已用 '+kb(u.used_kb)+' / '+kb(u.total_kb)+' · 可用 '+kb(u.free_kb)+' · '+filled+'/'+totalBlocks+' 块 ('+pct.toFixed(1)+'%)')
}
function sample(s){
  sys=s
  stamp=performance.now()
  uptime()
  let m=s.mem,u=s.storage.userdata,pct=100*m.used_kb/(m.total_kb||1)
  put($('chip'),'ZX297520V3 · '+s.procs+' 进程')
  meters[0](s.cpu_pct,'负载 '+s.load.map(v=>v.toFixed(2)).join('/'))
  meters[1](pct,kb(m.used_kb)+' / '+kb(m.total_kb))
  meters[2](u.use_pct,kb(u.used_kb)+' / '+kb(u.total_kb))
  drawMemory(m)
  drawStorage(u)
  fileSpace(u)
  historyData.push([time(),s.cpu_pct,pct])
  if(historyData.length>60)historyData.shift()
  details()
  emitPluginEvent('system',s)
}
function pairs(dl,items){
  items.forEach(([key,value],i)=>{
    if(!dl.children[i*2]){
      add(dl,'dt',key)
      add(dl,'dd')
    }
    put(dl.children[i*2+1],String(value))
  })
}
function details(){
  if(!sys)return
  let m=sys.mem,{userdata:u,tmp:t}=sys.storage
  if(monitor){
    let running=plugins.filter(p=>p.pid>0),pm=running.reduce((s,p)=>s+(p.mem_kb||0),0)
    let memText=running.length?running.map(p=>p.id+' '+kb(p.mem_kb||0)).join(' · ')+'（合计 '+kb(pm)+'）':'无运行中插件'
    pairs($('details'),[
      ['平均负载',sys.load.join(' / ')],['进程',sys.procs+' 个 · '+sys.running+' 个运行中'],
      ['系统内存',kb(m.used_kb)+' / '+kb(m.total_kb)+' · 可用 '+kb(m.avail_kb)+'（'+(100*m.used_kb/(m.total_kb||1)).toFixed(1)+'%）'],
      ['插件内存',memText],
      ['内存构成','匿名 '+kb(m.anon_kb||0)+' · 共享 '+kb(m.shmem_kb||0)+' · Slab '+kb(m.slab_kb||0)],
      ['内核/页表',kb((m.kernel_stack_kb||0)+(m.page_tables_kb||0)+(m.sunreclaim_kb||0))+'（栈+页表+不可回收 Slab）'],
      ['缓存与缓冲',kb(m.buffers_kb+m.cached_kb)],
      ['交换空间',kb(m.swap_total_kb-m.swap_free_kb)+' / '+kb(m.swap_total_kb)],['用户区',kb(u.used_kb)+' / '+kb(u.total_kb)+' · 可用 '+kb(u.free_kb)],['临时目录 /tmp',kb(t.used_kb)+' · '+t.files+' 个文件']
    ])
  }
  let h=historyData
  for(let i=0;i<2;i++){
    let points=h.map((r,j)=>Math.round(600*j/Math.max(1,h.length-1))+' '+(138-1.36*r[i+1]).toFixed(1))
    let d='M'+points.join('L')+(h.length==1?'H600':'')
    $('chart').children[i+2].setAttribute('d',d)
    if(!i)$('chart').children[1].setAttribute('d',d+'V140H0Z')
  }
  put($('range'),h.length==1?'等待下次采样':h[0][0]+' — '+h[h.length-1][0]+'　共 '+h.length+' 次采样')
  if(!monitor)return
  $('export').disabled=false
  let key=JSON.stringify(sys.mtd)
  if(key===partsKey)return
  partsKey=key
  $('strip').replaceChildren()
  $('mtd').replaceChildren()
  let nandKb=sys.mtd.reduce((n,p)=>n+(+p.size_kb||0),0)||1
  for(let p of sys.mtd){
    let row=add($('mtd'),'tr'),seg=add($('strip'),'span')
    seg.style.flex=p.size_kb
    seg.style.background=['#859592','#a4c4ba','#4d7269','#537366','#b4c1bf','var(--mint)'][row.sectionRowIndex%6]
    row.style.setProperty('--accent',seg.style.background)
    seg.title=p.name+' '+kb(p.size_kb)+(p.blocks?' · '+p.blocks+' 块':'')+' · 占总 NAND '+(100*p.size_kb/nandKb).toFixed(1)+'%'
    let blocks=p.blocks!=null?p.blocks:Math.round(p.size_kb/32)
    let freeText='—'
    if(p.free_kb!=null){
      let fb=p.free_kb<=0?'0.0 块':p.free_kb<32?'<1块':(p.free_kb/32).toFixed(1)+' 块'
      freeText=kb(p.free_kb)+'（'+fb+'）'
    }
    let cells=[p.dev,p.name,kb(p.size_kb)+'（'+blocks+' 块）',(100*p.size_kb/nandKb).toFixed(1)+'%',p.use_pct==null?'—':p.use_pct.toFixed(1)+'%',freeText,p.mount||'—',p.rw?'读写':p.mount?'只读':'裸分区']
    cells.forEach((v,i)=>{let td=add(row,'td',v);if(i===4&&p.used_kb!=null)td.title=kb(p.used_kb)+' / '+kb(p.size_kb)})
  }
}
$('export').onclick=()=>download('R1869Y.json',JSON.stringify({system:sys,plugins,history:historyData},null,2))

// Keep unchanged rows mounted across polls so focus, selection and scroll survive.
let plugins=[],filter=0,online=false,view='manage'
const channel=$('channel')
const rows=new Map()
const group=p=>p.state=='running'?1:p.state=='disabled'?3:2
function apply(reset=true){
  let q=search.value.trim().toLowerCase(),visible=0
  for(let p of plugins){
    let row=rows.get(p.id)
    let hide=!!(filter&&group(p)!=filter||q&&!row.textContent.toLowerCase().includes(q))
    if(row.hidden!=hide)row.hidden=hide
    if(!hide)visible++
  }
  $('empty').hidden=!!visible
  if(reset)$('viewport').scrollTop=0
  if(view=='manage')put($('summary'),'显示 '+visible+' / '+plugins.length+' 个插件')
  if(!visible)put($('empty'),plugins.length?'没有符合条件的插件':'未发现插件，请检查本地目录后重新扫描。')
}
search.oninput=apply
tabs.forEach((b,i)=>b.onclick=()=>{
  filter=i
  tabs.forEach((n,j)=>n.setAttribute('aria-pressed',i==j))
  apply()
})
function makeRow(p,row){
  let id=p.id,key=id.toLowerCase()
  row.onmouseenter=row.onfocusin=()=>showSlice(sliceFor(id),true)
  row.onmouseleave=row.onfocusout=clearSlice
  let kind=Object.hasOwn(info,key)?key:Object.hasOwn(services,key)?services[key]:'plugins'
  let open=()=>showPlugin(id),name=btn(add(row,'td'),'',open,'name')
  name.title=id+' · '+p.name
  name.innerHTML=icon(kind)
  let text=add(name,'span')
  add(text,'strong',id)
  add(text,'small',p.name&&p.name.toUpperCase()!=id.toUpperCase()?p.name:Object.hasOwn(info,key)?info[key]:'扩展插件')
  add(row,'td','v'+p.version)
  let state=add(row,'td')
  add(state,'span')
  add(state,'small','','trial')
  let local=p.source=='local'
  let pidCell=add(row,'td')
  add(pidCell,'span')
  add(pidCell,'small','','mem')
  let pkgCell=add(row,'td',p.pkg_size?bytes(p.pkg_size):'—')
  let autoCell=add(row,'td')
  let autoBtn=btn(autoCell,'',()=>ask(row.plugin,row.plugin.autostart?'autostart-off':'autostart-on'),'switch')
  autoBtn.setAttribute('role','switch')
  autoBtn.setAttribute('aria-label','自动启动 '+id)
  autoBtn.title='点击切换自动启动（开机/加载时是否自动运行）'
  row.autostart=autoBtn
  add(row,'td')
  let toggle=btn(add(row,'td'),'',()=>ask(row.plugin,row.plugin.enabled?'disable':'enable'),'switch')
  toggle.setAttribute('role','switch')
  toggle.ariaLabel='启用 '+id
  let op=add(add(row,'td'),'div',null,'flex op')
  // Keep optional actions on the left. The common controls align from the right.
  row.settings=mark(btn(op,'',()=>openSettings(id)),'settings','设置',id,'插件设置')
  row.run=btn(op,'',()=>ask(row.plugin,row.plugin.pid>0?'stop':'start'))
  mark(btn(op,'',()=>log(id)),'log','日志',id,'查看运行日志')
  row.reload=mark(btn(op,'',()=>ask(row.plugin,'reload'),'reload'),'reload','重载',id,'重载插件，读取磁盘上的插件包和配置后重启')
  mark(btn(op,'',open,'more'),'info','详情',id,'插件详情与更多操作')
}
function pluginSort(a,b){
  let an=String(a.name||a.id||''),bn=String(b.name||b.id||'')
  return an.localeCompare(bn,undefined,{sensitivity:'base',numeric:true})||
    String(a.id||'').localeCompare(String(b.id||''),undefined,{sensitivity:'base',numeric:true})
}
function render(input){
  let data=[...input].sort(pluginSort)
  let counts=[data.length,0,0,0]
  plugins=data
  for(let [id,row] of rows)if(!data.some(p=>p.id==id)){
    row.remove()
    rows.delete(id)
  }
  data.forEach((p,i)=>{
    counts[group(p)]++
    let sig=JSON.stringify(p),row=rows.get(p.id)
    if(!row){
      row=document.createElement('tr')
      rows.set(p.id,row)
    }
    if(row.sig!==sig){
      if(!row.plugin||['version','source','name','health_port','autostart','format','pkg','pkg_size'].some(k=>row.plugin[k]!==p[k])){
        row.replaceChildren()
        makeRow(p,row)
      }
      row.sig=sig
      row.plugin=p
      let [,version,state,pidCell,pkgCell,,fails,toggle]=row.cells
      let autoBtn=row.autostart
      let badge=state.firstChild
      version.title=p.version
      badge.className='state '+p.state
      put(badge,labels[p.state]||p.state)
      put(state.lastChild,p.trial?'5 秒试用中':p.has_update?'磁盘有更新':p.has_old?'保留旧版':'')
      put(pidCell.firstChild,p.pid>0?String(p.pid):'—')
      put(pidCell.lastChild,p.mem_kb>0?kb(p.mem_kb):p.pid>0?'0 KiB':'')
      pidCell.lastChild.style.color=p.mem_kb>0?pluginColor(p.id):''
      put(pkgCell,p.pkg_size?bytes(p.pkg_size):'—')
      autoBtn.setAttribute('aria-checked',p.autostart?'true':'false')
      autoBtn.title='自动启动：'+(p.autostart?'已开启（点击关闭）':'已关闭（点击开启）')
      put(fails,String(p.fails||0))
      fails.className=p.fails?'danger':''
      toggle.firstChild.setAttribute('aria-checked',p.enabled)
      let cmd=p.pid>0?'stop':'start',run=row.run
      run.disabled=row.reload.disabled=!p.enabled||(p.pid<=0&&!p.loaded)
      row.settings.hidden=!canSettings(p)
      if(run.className!=cmd){
        run.className=cmd
        mark(run,cmd,labels[cmd],p.id)
      }
    }else data[i]=row.plugin
    if(row!==list.children[i])list.insertBefore(row,list.children[i]||null)
  })
  tabs.forEach((b,i)=>put(b.firstElementChild,String(counts[i])))
  apply(false)
  syncPluginExt(plugins)
  emitPluginEvent('plugins',plugins)
  if(sys){drawMemory(sys.mem);details()}
  let id=channel.value
  if(!data.length||data.length!=channel.length||data.some((p,i)=>channel[i].value!==p.id)){
    channel.replaceChildren(...data.map(p=>new Option(p.id,p.id)))
    channel.value=find(id)?id:find('web')?'web':data[0]?.id||''
    if(channel.value!=id||!channel.value)channel.onchange()
  }
}
// Both log panes share a request slot. Never put a late response in a new pane.
const tail=$('tail')
let inView=false
function following(){
  return inView&&view=='manage'&&!modal.open&&channel.value
}
function follow(){
  clearTimeout(timers.log)
  let live=auto&&following()&&!document.hidden
  put($('live'),live?'实时':'')
  if(live)poll('log')
}
channel.onchange=()=>{
  let empty=!channel.value
  $('expand').disabled=$('pull').disabled=empty
  put(tail,empty?'暂无插件日志':'')
  if(!empty)poll('log')
  else follow()
}
$('pull').onclick=()=>poll('log')
$('expand').onclick=()=>log(channel.value)
function connection(ok){
  online=ok
  put($('conn'),ok?'设备在线':'连接中断')
  $('conn').className=ok?'online':''
  emitPluginEvent('connection',ok)
}
function popup(title,cls=''){
  clearSlice()
  content.replaceChildren()
  $('actions').replaceChildren()
  modal.className=cls
  put($('title'),title)
  if(!modal.open)modal.showModal()
  follow()
  modal.scrollTop=0
}
function action(text,fn,cls,key){
  let b=btn($('actions'),text,fn,cls)
  if(key)b.insertAdjacentHTML('afterbegin',icon(key))
  return b
}
const closePanel=()=>modal.close()
$('close').onclick=closePanel
modal.onclick=e=>{
  if(e.target!=modal)return
  let r=modal.getBoundingClientRect()
  if(e.clientX<r.left||e.clientX>r.right||e.clientY<r.top||e.clientY>r.bottom)closePanel()
}
$('help').onclick=()=>{
  popup('插件使用指南')
  for(let msg of [
    '插件包与配置统一保存在设备本地 /mnt/userdata/plugins/：<名字>.xil + 同名 <名字>.cfg；通过 Web 上传/更新/设置，USB 只提供 RNDIS + ADB，不再挂载 U 盘。',
    '启用时解包并解压 .xil、把 .cfg 快照到内存；之后改磁盘上的 .xil/.cfg 不影响正在运行的版本，网页显示“磁盘有更新”。',
    '更新后点击“重载”/“重载到最新版”读取磁盘最新 .xil/.cfg 并重启；5 秒试用或健康检查失败自动回滚。停止仅本次生效；禁用后重新启用会加载最新版并立即启动。',
    '自动启动列与启用列均为滑动开关：开启自动启动会同时启用并启动插件（若插件之前被禁用或停止）；关闭自动启动后，设备开机或异常退出后不会自动拉起，当前运行的实例不受影响，可手动启用/启动或停止；禁用插件会同时关闭自动启动。该设置持久保存在 userdata，并优先于插件包清单 autostart。',
    '.xil 是 R1869Y 专用插件包（XIL1869Y + system=R1869Y；支持 raw DEFLATE 压缩，启用时内存解压），其他项目的 .xil 会被拒绝；最大 2 MiB。清单 cfg=1 表示需要 .cfg，缺失时启用自动生成默认配置；插件 ID 和包名统一使用小写。',
    '插件设置：插件包内带 ui.html 的插件由面板动态显示“插件设置”并加载插件自带的设置界面（界面与扫描等逻辑都在插件里，面板只做通用代理）；其他 cfg=1 插件显示文本配置编辑器。保存后写入本地 .cfg，运行版本不变，点“保存并重载”或“重载”后生效。',
    '插件界面扩展：运行中的本地插件包可在根目录附带 panel.js，面板通过 /api/panel/<id>.js 加载并传入通用 API（api.mount 挂载到 header-left、header-right、plugins-bar、files-bar、page-top、page-bottom、footer 等位置或任意 CSS 选择器，api.style 注入样式，api.on 监听 plugins/view/connection/system 事件，api.openSettings 打开插件设置，并自动清理挂载节点与清理函数）。例如 WiFi 插件在连上 WiFi 后于右上角显示状态图标，悬浮卡片展示 SSID、IP、网关、信号、信道、实时速率与累计流量，点击可直接打开 WiFi 设置；后续插件需要显示信息均沿用同一机制，面板不加入插件专属逻辑。',
    '插件包解包/暂存仍在内存 /tmp/plugins/<id>（重启清空）；插件临时/缓存目录为 /mnt/userdata/cache/<id>（环境变量 TMPDIR / PLUGIN_CACHE / PLUGIN_TMPDIR），每个插件缓存配额 128 KiB，超限由 plugin-mgr 清理最旧文件；运行内存按插件自身设计使用。',
    '文件管理页可浏览设备本地 /mnt/userdata，支持上传、下载、新建文件夹、重命名、删除与编辑文本文件。单文件上传上限为 2 MiB，文本编辑上限为 64 KiB。第一条显示整分区的空间使用率，块数按每块 32 KiB 计算。第二条显示当前目录各项的大小占比。悬停可查看名称、大小和百分比，点击目录色带可进入目录。点击计算器可统计文件夹大小。',
    '/tmp/run/plugin-mgr.sock · plugin-mgr ctl list|status|start|stop|restart|reload|enable|disable|scan|install [FILE.xil]|uninstall|log'
  ])add(content,'p',msg)
  add(content,'p','访问认证：Web 控制台与 API 需要管理密码登录（默认 r1869y，会话有效期 12 小时）；右上角锁图标或本窗口均可修改登录密码，登录状态在 web 插件重载后保持。','cfgmeta')
  action('退出登录',confirmLogout)
  action('修改登录密码',changePassword,'primary')
}
const find=id=>plugins.find(p=>p.id===id)
function treeRows(files){
  let root={dirs:new Map(),files:[]}
  for(let f of files||[]){
    let parts=String(f.path||'').split('/').filter(Boolean)
    if(!parts.length)continue
    let n=root
    for(let i=0;i<parts.length-1;i++){
      if(!n.dirs.has(parts[i]))n.dirs.set(parts[i],{dirs:new Map(),files:[]})
      n=n.dirs.get(parts[i])
    }
    n.files.push({name:parts[parts.length-1],size:+f.size||0,mode:String(f.mode||'')})
  }
  let rows=[]
  function walk(node,prefix){
    let dirs=[...node.dirs.keys()].sort((a,b)=>a.localeCompare(b))
    let fl=[...node.files].sort((a,b)=>a.name.localeCompare(b.name))
    let items=[...dirs.map(name=>({dir:true,name})),...fl.map(x=>({dir:false,...x}))]
    items.forEach((it,i)=>{
      let last=i===items.length-1,conn=last?'└─ ':'├─ '
      rows.push({prefix,conn,name:it.name+(it.dir?'/':''),dir:it.dir,size:it.dir?'':bytes(it.size),mode:it.mode||''})
      if(it.dir)walk(node.dirs.get(it.name),prefix+(last?'   ':'│  '))
    })
  }
  walk(root,'')
  return rows
}
function renderFileTree(files,parent,rootName){
  let box=add(parent,'div',null,'filetree')
  add(box,'div',rootName,'troot')
  for(let r of treeRows(files)){
    let row=add(box,'div',null,'trow'+(r.dir?' dir':''))
    add(row,'span',r.prefix+r.conn,'tpre')
    add(row,'span',r.name,'tname')
    if(!r.dir){add(row,'span',r.size,'tsize');add(row,'span',r.mode,'tmode')}
  }
  return box
}
function showPlugin(id){
  let p=find(id),local=p.source=='local'
  popup(id+' · 插件详情','detail')
  let grid=add(content,'div',null,'detailgrid')
  let raw=(p.files||[]).reduce((s,f)=>s+(+f.size||0),0)
  let ratio=p.format=='package'&&p.pkg_size>0&&raw>0?Math.max(0,(1-p.pkg_size/raw)*100).toFixed(1)+'%（原 '+bytes(raw)+' → '+bytes(p.pkg_size)+'）':'—'
  let left=add(grid,'div',null,'dcol')
  pairs(add(left,'dl'),[
    ['名称',p.name||id],['版本',p.version],['状态',labels[p.state]+(p.enabled&&p.manual_stop?' · 手动停止':'')],['进程 PID',p.pid>0?p.pid:'—'],
    ['内存占用',p.mem_kb!=null?kb(p.mem_kb)+(p.procs?' · '+p.procs+' 个进程':''):'—'],
    ['格式',p.format=='package'?'插件包 (.xil)':'目录'],['包文件',p.pkg||'—'],
    ['包大小',p.pkg_size?bytes(p.pkg_size):'—'],['压缩率',ratio],
    ['配置文件',p.cfg?p.cfg+(p.cfg_disk?'（'+p.cfg_disk+'）':'（U 盘）'):'无'],
    ['暂存目录',p.stage||'—'],['健康检查端口',p.health_port||'—'],['自动启动',p.autostart?'是':'否'],
    ['加载状态',p.loaded?'已加载':'未加载'],['连续失败',p.fails],
    ['更新状态',(p.trial?'5 秒试用中 · ':'')+(p.has_update?'磁盘有更新（重载后生效） · ':'')+(p.has_old?'保留旧版':'无旧版')]
  ])
  let right=add(grid,'div',null,'tcol')
  add(right,'h3','插件包目录结构')
  if(p.files&&p.files.length) renderFileTree(p.files,right,p.pkg||(id+'/'))
  else add(right,'p','无文件列表（未加载）')
  if(p.has_update)add(content,'p','磁盘上的 .xil/.cfg 已变化；当前运行的是内存中已加载版本。点击“重载到最新版”后生效。','trial')
  if(id=='web')add(content,'p','重载/重启或停止 web 会断开当前连接。','trial')
  if(!local)add(content,'p','请在电脑上删除 U 盘根目录中的 .xil（及同名 .cfg）来卸载。')
  if(canSettings(p))action('插件设置',()=>openSettings(id),'','settings')
  action('卸载',()=>ask(p,'uninstall'),'danger','trash').disabled=!local
  action('重启',()=>ask(p,'restart'),'','restart').disabled=!p.enabled||(!p.loaded&&p.pid<=0)
  action('重载到最新版',()=>ask(p,'reload'),'primary','reload').disabled=!p.enabled||(!p.loaded&&p.pid<=0)
  action('查看日志',()=>log(id),'','log')
}
const pluginUiFile=p=>!!(p&&p.files&&p.files.some(f=>f.path==='ui.html'))
const canSettings=p=>!!(p&&p.source=='local'&&p.packaged&&(pluginUiFile(p)||p.cfg_disk))
function openSettings(id){let p=find(id);if(p)(pluginUiFile(p)?pluginUiPanel(id):configPanel(id))}
window.addEventListener('message',e=>{
  if(e.origin!==location.origin&&e.origin!=='null')return
  let d=e.data
  if(!d||d.r1869y!=='plugin-ui')return
  if(d.message)toast(d.message,!!d.bad)
  if(d.saved){last='';poll('list')}
  if(d.close)closePanel()
})
async function pluginUiPanel(id){
  let p=find(id)
  if(!p)return
  popup(id+' · 插件设置','config pluginui-dialog')
  add(content,'p','正在加载插件设置界面…','cfgmeta')
  let html
  try{
    let resp=await fetch('/api/plugin/'+encodeURIComponent(id)+'/ui.html',{cache:'no-store'})
    let raw=await resp.text()
    if(!resp.ok){let j;try{j=JSON.parse(raw)}catch{}throw Error(j&&j.error?j.error:'HTTP '+resp.status)}
    html=raw
  }catch(e){
    content.replaceChildren();add(content,'p','无法加载插件设置界面：'+(e&&e.name=='Error'?e.message:'请求失败')+'（请确认插件已启用并运行）','cfgmeta')
    action('关闭',closePanel);return
  }
  content.replaceChildren()
  let frame=document.createElement('iframe')
  frame.className='pluginui';frame.title=id+' 插件设置'
  frame.setAttribute('sandbox','allow-scripts allow-forms allow-same-origin allow-modals')
  frame.srcdoc=html
  content.append(frame)
  action('关闭',closePanel)
}
async function configPanel(id){
  let p=find(id)
  if(!p)return
  popup(id+' · 插件设置','config')
  add(content,'p','正在读取配置…','cfgmeta')
  let j
  try{ j=await request('config?id='+encodeURIComponent(id)) }
  catch(e){ content.replaceChildren(); add(content,'p','读取配置失败：'+e.message); action('关闭',closePanel); return }
  content.replaceChildren(); $('actions').replaceChildren()
  add(content,'p',(j.file||id+'.cfg')+' · '+(j.size??(j.content||'').length)+' 字节 · '+(j.path||''),'cfgmeta')
  let ta=add(content,'textarea','')
  ta.value=j.content||'';ta.spellcheck=false;ta.rows=12
  let editor={get:()=>ta.value,validate:()=>''}

  action('取消',closePanel)
  action('保存',()=>saveConfig(id,editor,false))
  action('保存并重载',()=>saveConfig(id,editor,true),'primary')
}
async function saveConfig(id,editor,reload){
  if(busy)return
  let text=editor.get(),err=editor.validate()
  if(err)return toast(err,true)
  busy=true
  try{
    let resp=await fetch('/api/config?id='+encodeURIComponent(id),{method:'POST',cache:'no-store',headers:{'Content-Type':'text/plain;charset=utf-8'},body:text})
    let raw=await resp.text(),j
    try{j=JSON.parse(raw)}catch{throw Error('设备返回异常响应')}
    if(!resp.ok||!j.ok)throw Error(j.error||'保存失败')
    last=''
    closePanel()
    if(reload){
      let r=await request('action',new URLSearchParams({action:'reload',id}))
      toast('已保存并重载 '+id)
    }else toast('已保存 '+(j.file||id+'.cfg')+'；运行版本未变，点击“重载”后生效')
    poll('list')
  }catch(e){toast(e.name=='Error'?e.message:'保存配置失败',true)}
  finally{busy=false}
}
// Generic plugin UI extensions. A running local package may carry a root
// panel.js: the panel fetches /api/panel/<id>.js and runs it with an API that
// lets the plugin mount its own widgets into named slots or any CSS selector,
// register styles/events/cleanup, and open its settings. No plugin-specific
// behavior lives in the panel.
const pluginSlots=new Map([...document.querySelectorAll('[data-slot]')].map(n=>[n.dataset.slot,n]))
const pluginExt=new Map(),pluginEvents=new Map()
let pluginExtSeq=0
function emitPluginEvent(event,data){
  let set=pluginEvents.get(event)
  if(set)for(let fn of [...set]){try{fn(data)}catch(e){console.warn('plugin UI handler failed',e)}}
}
function clearPluginExt(r){
  if(r.timer){clearTimeout(r.timer);r.timer=0}
  for(let l of r.listeners.splice(0)){
    let s=pluginEvents.get(l.event)
    if(s){s.delete(l.fn);if(!s.size)pluginEvents.delete(l.event)}
  }
  for(let fn of r.cleanups.splice(0).reverse()){try{fn()}catch(e){}}
  for(let n of r.nodes.splice(0).reverse()){try{n.remove()}catch(e){}}
}
function disposePluginExt(id){
  let r=pluginExt.get(id)
  if(!r)return
  pluginExt.delete(id)
  clearPluginExt(r)
}
function makePluginApi(id,r){
  const target=t=>{
    if(typeof t!='string')return t instanceof Element?t:null
    let n=pluginSlots.get(t)
    if(n)return n
    try{return document.querySelector(t)}catch{return null}
  }
  const api={
    id,
    version:1,
    slots:[...pluginSlots.keys()],
    url(path){return '/api/plugin/'+encodeURIComponent(id)+'/'+String(path||'').replace(/^\/+/,'')},
    mount(t,content,opts={}){
      let parent=target(t)
      if(!parent)return null
      let node=typeof content=='string'?document.createElement('span'):content
      if(!(node instanceof Node))return null
      if(typeof content=='string')node.innerHTML=content
      let mode=opts.mode||'append'
      if(mode=='replace')parent.replaceChildren(node)
      else if(mode=='prepend')parent.prepend(node)
      else if(mode=='before')parent.before(node)
      else if(mode=='after')parent.after(node)
      else parent.append(node)
      r.nodes.push(node)
      return node
    },
    style(css){
      let s=document.createElement('style')
      s.textContent=css
      s.dataset.plugin=id
      document.head.append(s)
      r.nodes.push(s)
      return s
    },
    openSettings(pid=id){
      let p=find(pid)
      if(p&&canSettings(p))openSettings(pid)
      else toast('插件没有可用的设置界面',true)
    },
    toast(msg,bad){toast(String(msg),!!bad)},
    on(event,fn){
      if(typeof fn!='function')return()=>{}
      let s=pluginEvents.get(event)
      if(!s)pluginEvents.set(event,s=new Set())
      s.add(fn)
      let l={event,fn}
      r.listeners.push(l)
      return()=>{s.delete(fn);let i=r.listeners.indexOf(l);if(i>=0)r.listeners.splice(i,1)}
    },
    onCleanup(fn){if(typeof fn=='function')r.cleanups.push(fn)}
  }
  return api
}
async function loadPluginExt(p,r){
  let fail=e=>{
    if(pluginExt.get(p.id)!==r)return
    clearPluginExt(r)
    r.status='error'
    r.retryAt=Date.now()+8000
    console.warn('plugin UI extension failed: '+p.id,e)
  }
  try{
    let resp=await fetch('/api/panel/'+encodeURIComponent(p.id)+'.js',{cache:'no-store'})
    if(!resp.ok)throw Error('HTTP '+resp.status)
    let code=await resp.text()
    if(pluginExt.get(p.id)!==r)return
    let api=makePluginApi(p.id,r)
    api.__done=ret=>{
      let add=fn=>{
        if(typeof fn!='function')return
        if(pluginExt.get(p.id)===r)r.cleanups.push(fn)
        else try{fn()}catch(e){}
      }
      if(typeof ret=='function')add(ret)
      else if(ret&&typeof ret.then=='function')ret.then(add,err=>console.warn('plugin UI failed: '+p.id,err))
      if(pluginExt.get(p.id)===r)r.status='ready'
    }
    api.__fail=fail
    // Inline script injection avoids eval (which strict CSP may forbid).
    let tag=document.createElement('script')
    window.__r1869PanelApi=api
    tag.textContent='(function(api){var __r;try{__r=(function(){'+code+'\n}).call(null,api)}catch(e){api.__fail(e);return}api.__done(__r)})(window.__r1869PanelApi)\n//# sourceURL=/api/panel/'+p.id+'.js'
    document.head.append(tag)
    tag.remove()
    try{delete window.__r1869PanelApi}catch(e){}
    if(pluginExt.get(p.id)===r&&r.status=='loading'){
      r.timer=setTimeout(()=>{
        if(pluginExt.get(p.id)!==r||r.status!='loading')return
        fail(Error('script did not finish'))
      },1500)
    }
  }catch(e){fail(e)}
}
function syncPluginExt(data){
  let active=new Set()
  for(let p of data){
    let f=(p.files||[]).find(f=>f.path==='panel.js')
    if(!f||p.source!='local'||p.state!='running')continue
    active.add(p.id)
    let sig=[p.pkg_size||0,p.version||'',f.size||0].join('|'),r=pluginExt.get(p.id)
    if(r){
      if(r.sig==sig&&r.status!='error')continue
      if(r.status=='loading')continue
      if(r.status=='error'&&Date.now()<r.retryAt)continue
      disposePluginExt(p.id)
    }
    r={sig,status:'loading',nodes:[],cleanups:[],listeners:[],retryAt:0,timer:0}
    pluginExt.set(p.id,r)
    loadPluginExt(p,r)
  }
  for(let id of [...pluginExt.keys()])if(!active.has(id))disposePluginExt(id)
}
// File manager: browsable directory tree confined to /mnt/userdata/srv
let filePath='plugins',fileParent=null,fileEntries=[],fileReq=0,usageReq=0
const dirSizes=new Map()
const FILE_MAX=2*1024*1024
const joinPath=(dir,name)=>dir?dir+'/'+name:name
const fmtMtime=s=>{
  if(!s)return '—'
  try{return new Date(s*1000).toISOString().slice(0,16).replace('T',' ')}catch{return '—'}
}
function fileCrumbs(rel){
  let box=$('crumbs');box.replaceChildren()
  let root=add(box,'button',null)
  root.innerHTML=icon('disk')+'<span>userdata</span>'
  root.title='/mnt/userdata';root.onclick=()=>fsLoad('')
  let acc=''
  for(let part of String(rel||'').split('/').filter(Boolean)){
    acc=joinPath(acc,part)
    add(box,'span','/','sep')
    let target=acc,b=add(box,'button',part)
    b.title=target;b.onclick=()=>fsLoad(target)
  }
}
function renderFiles(j){
  filePath=j.path||'';fileParent=j.parent==null?null:j.parent;fileEntries=j.entries||[]
  fileCrumbs(filePath)
  put($('fileinfo'),fileEntries.length+' 项')
  $('fup').disabled=filePath==''
  let body=$('flist');body.replaceChildren()
  for(let e of fileEntries){
    let rel=joinPath(filePath,e.name),row=document.createElement('tr')
    let nb=btn(add(row,'td'),'',()=>{
      if(e.type=='dir')fsLoad(rel)
      else if(e.text)fsEdit(rel,e)
      else fsDownload(rel,e.name)
    },'name fname'+(e.type=='dir'?' dir':''))
    nb.innerHTML=icon(fileIcon(e))
    add(nb,'span',e.name)
    nb.title=e.name
    let sizeCell=add(row,'td',e.type=='dir'?'—':bytes(e.size))
    if(e.type=='dir'&&dirSizes.has(rel)){
      let ds=dirSizes.get(rel)
      put(sizeCell,bytes(ds.size));sizeCell.title=ds.files+' 个文件 · '+ds.dirs+' 个子文件夹'
    }
    add(row,'td',fmtMtime(e.mtime))
    let ops=add(add(row,'td'),'div',null,'flex fops')
    if(e.type=='dir'){
      let sz=btn(ops,'',()=>fsDirSize(rel,e.name,sz,sizeCell))
      mark(sz,'calc','统计',e.name,'计算文件夹大小')
    }
    if(e.type=='file'){
      if(e.text){
        let ed=btn(ops,'',()=>fsEdit(rel,e))
        mark(ed,'edit','编辑',e.name,'编辑文件内容')
      }
      let dl=btn(ops,'',()=>fsDownload(rel,e.name))
      mark(dl,'download','下载',e.name)
    }
    let rn=btn(ops,'',()=>fsRename(rel,e))
    mark(rn,'rename','重命名',e.name)
    let del=btn(ops,'',()=>fsDelete(rel,e),'danger')
    mark(del,'trash','删除',e.name)
    body.append(row)
  }
  $('fempty').hidden=!!fileEntries.length
  if(!fileEntries.length)put($('fempty'),'此文件夹为空')
  put($('summary'),'文件管理 · /mnt/userdata'+(filePath?'/'+filePath:''))
}
async function fsLoad(rel){
  let seq=++fileReq
  try{
    let j=await request('files?path='+encodeURIComponent(rel||''))
    if(seq!=fileReq)return
    renderFiles(j)
    if(sys)fileSpace(sys.storage.userdata)
    fsUsage(filePath)
  }catch(e){
    if(seq!=fileReq)return
    $('flist').replaceChildren();$('fempty').hidden=false
    put($('fempty'),'读取失败：'+(e.message||'无法读取文件列表'))
    $('fusagebar').replaceChildren();put($('fusageTotal'),'—')
  }
}
function fsDownload(rel,name){
  let a=document.createElement('a')
  a.href='/api/file?path='+encodeURIComponent(rel)
  a.download=name
  document.body.append(a);a.click()
  setTimeout(()=>a.remove(),500)
}
function fsOp(params){return request('files/op',new URLSearchParams(params))}
async function fsDirSize(rel,name,button,cell){
  if(button.disabled)return
  button.disabled=true
  let old=cell.textContent
  put(cell,'计算中…')
  try{
    let j=await request('files/size?path='+encodeURIComponent(rel))
    dirSizes.set(rel,j)
    put(cell,bytes(j.size))
    cell.title=j.files+' 个文件 · '+j.dirs+' 个子文件夹'
    toast('文件夹 '+name+'：'+bytes(j.size)+'（'+j.files+' 个文件'+(j.dirs?' · '+j.dirs+' 个子文件夹':'')+'）',false,3600)
  }catch(e){
    put(cell,old);toast(e.message||'计算文件夹大小失败',true)
  }finally{button.disabled=false}
}
function usageTipMove(ev){
  let tip=$('usagetip')
  if(!tip||tip.hidden)return
  let x=Math.min(innerWidth-tip.offsetWidth-8,ev.clientX+14)
  let y=Math.max(8,ev.clientY-tip.offsetHeight-10)
  tip.style.left=x+'px';tip.style.top=y+'px'
}
function usageTipHide(){let tip=$('usagetip');if(tip)tip.hidden=true}
async function fsUsage(rel){
  let seq=++usageReq,bar=$('fusagebar'),txt=$('fusageTotal')
  if(!bar||!txt)return
  usageTipHide()
  bar.replaceChildren();put(txt,'正在统计…')
  try{
    let j=await request('files/usage?path='+encodeURIComponent(rel||''))
    if(seq!=usageReq)return
    let entries=(j.entries||[]).filter(e=>e.size>0).sort((a,b)=>b.size-a.size)
    let total=entries.reduce((s,e)=>s+e.size,0)||j.total||0
    bar.replaceChildren()
    if(!total){put(txt,'0 B');bar.title='当前目录为空';return}
    let major=[],restSize=0,restCount=0
    entries.forEach(e=>{
      if(major.length<7&&e.size/total>=0.01)major.push(e)
      else{restSize+=e.size;restCount++}
    })
    if(restCount>0)major.push({name:'其他（'+restCount+' 项）',type:'other',size:restSize})
    let baseUsage='共 '+bytes(total)+' · '+entries.length+' 项'
    const palette=['#5be5b0','#4ec9e0','#b9e35b','#8b7cf6','#f7c948','#ff8fab','#7ee0d0','#d4a5ff']
    major.forEach((e,i)=>{
      let sp=document.createElement('span'),pct=100*e.size/total
      sp.style.width=pct.toFixed(2)+'%'
      sp.style.background=palette[i%palette.length]
      sp.title=e.name+' · '+bytes(e.size)+'（'+pct.toFixed(1)+'%）'
      sp.setAttribute('aria-label',e.name+' '+bytes(e.size)+' '+pct.toFixed(1)+'%')
      sp.tabIndex=0
      const showTip=ev=>{
        let tip=$('usagetip')
        if(!tip)return
        tip.replaceChildren()
        let b=add(tip,'b',e.name)
        b.style.setProperty('--c',sp.style.background)
        add(tip,'span',bytes(e.size)+' · '+pct.toFixed(1)+'%')
        tip.hidden=false
        usageTipMove(ev)
      }
      const hotIn=ev=>{
        bar.querySelectorAll('span.hot').forEach(x=>x.classList.remove('hot'))
        document.querySelectorAll('#flist tr.fhot').forEach(x=>x.classList.remove('fhot'))
        sp.classList.add('hot')
        showTip(ev)
        if(e.type!=='other'){
          let row=[...document.querySelectorAll('#flist tr')].find(tr=>tr.querySelector('.fname span')?.textContent===e.name)
          if(row)row.classList.add('fhot')
        }
      }
      const hotOut=()=>{
        sp.classList.remove('hot')
        usageTipHide()
        document.querySelectorAll('#flist tr.fhot').forEach(x=>x.classList.remove('fhot'))
      }
      sp.onmouseenter=hotIn;sp.onmousemove=usageTipMove;sp.onmouseleave=hotOut
      sp.onfocus=()=>{let r=sp.getBoundingClientRect();hotIn({clientX:r.left+r.width/2,clientY:r.top})}
      sp.onblur=hotOut
      if(e.type==='dir'){
        sp.style.cursor='pointer'
        sp.onclick=()=>fsLoad(joinPath(rel||'',e.name))
        sp.onkeydown=ev=>{if(ev.key==='Enter')fsLoad(joinPath(rel||'',e.name))}
      }
      bar.append(sp)
    })
    bar.title='当前目录占用 '+bytes(total)+' · '+entries.length+' 项（悬停/聚焦分段高亮并联动列表行）'
    put(txt,baseUsage)
  }catch(e){
    if(seq!=usageReq)return
    bar.replaceChildren();put(txt,'统计失败')
  }
}
function fsPrompt(title,label,initial,onOk,okText){
  popup(title,'')
  let wrap=add(content,'div',null,'cfgform')
  let inp=cfgField(wrap,label,Object.assign(document.createElement('input'),{type:'text',maxLength:200,value:initial||'',placeholder:'名称'}))
  action('取消',closePanel)
  action(okText||'确定',()=>{
    let v=inp.value.trim()
    if(!v)return toast('请输入名称',true)
    if(v[0]=='.'||/[\\/]/.test(v))return toast('名称不能以 . 开头或包含斜杠',true)
    onOk(v)
  },'primary')
  setTimeout(()=>{inp.focus();inp.select()},30)
}
function fsMkdir(){
  fsPrompt('新建文件夹','文件夹名称','',async name=>{
    if(fileEntries.some(e=>e.name===name))return toast('已存在同名项目',true)
    try{
      await fsOp({op:'mkdir',path:joinPath(filePath,name)})
      closePanel();toast('已创建文件夹 '+name);dirSizes.clear();fsLoad(filePath)
    }catch(e){toast(e.message,true)}
  },'创建')
}
function fsRename(rel,e){
  fsPrompt('重命名','新名称',e.name,async name=>{
    if(name===e.name){closePanel();return}
    if(fileEntries.some(x=>x.name===name))return toast('已存在同名项目',true)
    try{
      await fsOp({op:'rename',path:rel,dst:name})
      closePanel();toast('已重命名为 '+name);dirSizes.clear();fsLoad(filePath)
    }catch(err){toast(err.message,true)}
  },'重命名')
}
function fsDelete(rel,e){
  popup('确认删除 '+(e.type=='dir'?'文件夹':'文件')+' '+e.name+'？','')
  add(content,'p','路径：/mnt/userdata/'+rel+(e.type=='dir'?'（将递归删除其中全部内容）':''))
  add(content,'strong','删除后无法恢复。','danger')
  action('取消',closePanel)
  action('确认删除',async()=>{
    if(busy)return
    busy=true
    try{
      await fsOp({op:'delete',path:rel})
      closePanel();toast('已删除 '+e.name);last='';dirSizes.clear();fsLoad(filePath)
      if(auto)poll('list')
    }catch(err){toast(err.message,true)}
    finally{busy=false}
  },'primary danger')
}
async function fsEdit(rel,e){
  popup(e.name+' · 编辑文件','config')
  add(content,'p','正在读取文件…','cfgmeta')
  let text
  try{
    let resp=await fetch('/api/file?path='+encodeURIComponent(rel),{cache:'no-store'})
    if(!resp.ok)throw Error('读取失败')
    text=await resp.text()
  }catch(err){
    content.replaceChildren();add(content,'p','读取失败：'+err.message)
    action('关闭',closePanel);return
  }
  content.replaceChildren();$('actions').replaceChildren()
  add(content,'p','/mnt/userdata/'+rel+' · '+bytes(e.size)+' · 纯文本','cfgmeta')
  let ta=add(content,'textarea','')
  ta.value=text;ta.spellcheck=false;ta.rows=14
  action('取消',closePanel)
  action('保存',async()=>{
    if(busy)return
    busy=true
    try{
      let resp=await fetch('/api/file?path='+encodeURIComponent(rel)+'&overwrite=1',{method:'POST',cache:'no-store',headers:{'Content-Type':'text/plain;charset=utf-8'},body:ta.value})
      let raw=await resp.text(),j
      try{j=JSON.parse(raw)}catch{throw Error('设备返回异常响应')}
      if(!resp.ok||!j.ok)throw Error(j.error||'保存失败')
      closePanel();toast('已保存 '+e.name);last='';dirSizes.clear();fsLoad(filePath)
      if(auto)poll('list')
    }catch(err){toast(err.message,true)}
    finally{busy=false}
  },'primary')
}
function fsConfirmOverwrite(name){
  return new Promise(resolve=>{
    popup('文件已存在','')
    add(content,'p','当前目录已有 '+name+'，是否覆盖？')
    add(content,'strong','覆盖后原内容无法恢复。','danger')
    let done=false
    const finish=v=>{if(done)return;done=true;resolve(v)}
    action('取消',()=>{closePanel();finish(false)})
    action('覆盖',()=>{closePanel();finish(true)},'primary danger')
    modal.addEventListener('close',()=>finish(false),{once:true})
  })
}
async function fsUploadOne(f,overwrite){
  let rel=joinPath(filePath,f.name)
  let ctrl=new AbortController(),timeout=setTimeout(()=>ctrl.abort(),30000)
  try{
    let resp=await fetch('/api/file?path='+encodeURIComponent(rel)+(overwrite?'&overwrite=1':''),{method:'POST',cache:'no-store',signal:ctrl.signal,headers:{'Content-Type':'application/octet-stream'},body:f})
    let raw=await resp.text(),j
    try{j=JSON.parse(raw)}catch{throw Error('设备返回异常响应')}
    if(!resp.ok||!j.ok)throw Error(j.error||'上传失败')
    return true
  }catch(e){
    toast(f.name+'：'+(e.name=='AbortError'?'上传超时':e.message||'上传失败'),true)
    return false
  }finally{clearTimeout(timeout)}
}
async function fsUploadFiles(files){
  if(busy)return
  busy=true
  let done=0
  try{
    for(let f of files){
      if(!f.name||f.name[0]=='.'||/[\\/]/.test(f.name)){toast('非法文件名：'+f.name,true);continue}
      if(f.size>FILE_MAX){toast(f.name+' 超过 2 MiB 限制',true);continue}
      let exists=fileEntries.some(e=>e.name===f.name)
      if(exists&&!(await fsConfirmOverwrite(f.name)))continue
      if(await fsUploadOne(f,exists))done++
    }
  }finally{
    busy=false
    if(done){
      toast(done>1?'已上传 '+done+' 个文件':'已上传文件',false,2600)
      last='';dirSizes.clear();await fsLoad(filePath)
      if(auto)poll('list')
    }
  }
}
$('fup').onclick=()=>{if(filePath)fsLoad(fileParent==null?'':fileParent)}
$('frefresh').onclick=()=>fsLoad(filePath)
$('fmkdir').onclick=fsMkdir
$('fupload').onclick=()=>{if(!busy)$('finput').click()}
$('finput').onchange=()=>{let fs=[...$('finput').files];$('finput').value='';if(fs.length)fsUploadFiles(fs)}

function ask(p,cmd){
  if(busy)return
  if(cmd=='enable'||cmd=='start'||cmd=='autostart-on')return execute(cmd,p)
  let title=labels[cmd]+ ' '+p.id
  popup('确认'+title+'？')
  add(content,'p',{
    stop:'仅本次停止，重启设备后按启动配置执行。',
    disable:'插件将停止并关闭自动启动，重启设备后仍禁用。',
    'autostart-off':'关闭自动启动后，重启设备或异常退出后不会自动拉起；当前正在运行的实例不受影响，可随时手动启用、启动或停止。',
    restart:'重启将短暂中断服务，并使用当前已加载到内存的版本（不读取磁盘更新）。',
    reload:'将从磁盘重新读取插件包（.xil）和配置（.cfg），然后重启插件。加载失败时保留原版本。',
    uninstall:'将停止插件并删除本地 <ID>.xil 与同名 .cfg（或本地插件目录），此操作无法撤销。'
  }[cmd])
  if(p.id=='web')add(content,'strong',cmd=='restart'||cmd=='reload'?'web 将重启，页面会短暂断开并尝试重连。':'页面将断开。禁用或卸载 web 后需另行恢复。','danger')
  action('取消',closePanel)
  action('确认'+labels[cmd],()=>execute(cmd,p),cmd=='restart'||cmd=='reload'?'primary':'primary danger')
}

// One in-flight request per resource. A hidden tab has no active polling timers.
const timers={},pending={},delay={list:2500,system:3000}
let auto=true,busy=false,last='',logId='',paused=false,pre,logTime,saveLog,logData='',listError=false,sysError=false
async function request(path,params){
  let ctrl=new AbortController(),timeout=setTimeout(()=>ctrl.abort(),8000)
  try{
    let resp=await fetch('/api/'+path,{cache:'no-store',signal:ctrl.signal,
      method:params?'POST':'GET',body:params})
    let raw=await resp.text()
    if(path=='list'&&resp.ok&&last===raw)return
    let j=JSON.parse(raw)
    if(!resp.ok||!j.ok)throw Error(j.error||'请求失败')
    if(path=='list'){
      render(j.plugins)
      last=raw
    }
    return j
  }finally{clearTimeout(timeout)}
}
function schedule(key,ms=delay[key]){
  clearTimeout(timers[key])
  let live=following()&&auto&&!document.hidden
  if(key=='log')put($('live'),live?'实时':'')
  if(!document.hidden&&(key=='log'?(logId?!paused:live):auto))
    timers[key]=setTimeout(()=>poll(key),ms)
}
async function poll(key){
  if(document.hidden||key=='list'&&busy||key=='log'&&(logId?paused:!following()))return
  if(pending[key])return pending[key]
  clearTimeout(timers[key])
  let target=pre||tail,id=logId||channel.value
  const current=()=>target===(pre||tail)&&id===(logId||channel.value)
  pending[key]=(async()=>{
    try{
      let data=await request(key=='log'?'log?id='+encodeURIComponent(id)+'&bytes='+(logId?8192:2048):key)
      if(key=='system'){
        sample(data)
        sysError=false
      }else if(key=='list'){
        if(!online)connection(true)
        listError=false
      }else if(current()&&(logId?!paused:following())){
        let text=data.log||'暂无日志输出'
        if(target.textContent!==text){
          let bottom=target.scrollHeight-target.clientHeight-target.scrollTop<10
          target.textContent=text
          if(bottom)target.scrollTop=target.scrollHeight
        }
        if(logId){
          logData=data.log||''
          saveLog.disabled=!logData
          put(logTime,'最近 8 KiB · '+time())
        }
      }
      if(key==(monitor?'system':'list'))put($('updated'),'更新于 '+time())
    }catch(e){
      if(key=='list'){connection(false);listError=true;if(!last)put($('empty'),'等待连接设备…')}
      if(key=='system')sysError=true
      if(key=='log'&&current())put(logId?logTime:tail,'日志读取失败')
    }finally{
      let msg=listError?'无法连接设备，检查 web 插件和管理服务。':sysError?'系统采样失败，等待重连。':''
      if($('error').textContent!=msg){
        $('error').textContent=msg
        $('error').hidden=!msg
      }
      delete pending[key]
      schedule(key,key!='log'?delay[key]:!current()?0:logId?2000:3000)
    }
  })()
  return pending[key]
}
function showReconnect(title,sub){
  $('reconnectTitle').textContent=title||'Web 服务正在重启…'
  $('reconnectSub').textContent=sub||'正在等待新版本就绪，完成后页面会自动刷新。'
  $('reconnectRetry').hidden=true
  $('reconnect').hidden=false
}
async function waitWebReconnect(){
  let deadline=Date.now()+25000
  while(Date.now()<deadline){
    try{
      let r=await rawFetch('/api/health',{cache:'no-store'})
      if(r.ok){
        let j=await r.json()
        if(j&&j.ok){
          await new Promise(x=>setTimeout(x,400))
          location.reload()
          return
        }
      }
    }catch(e){}
    await new Promise(x=>setTimeout(x,350))
  }
  $('reconnectTitle').textContent='Web 服务恢复超时'
  $('reconnectSub').textContent='请点击下方按钮手动刷新页面，或检查设备连接。'
  $('reconnectRetry').hidden=false
}
$('reconnectRetry').onclick=()=>location.reload()
async function execute(cmd,p){
  if(busy)return
  closePanel()
  busy=true
  $('scan').disabled=cmd=='scan'
  $('upload').disabled=true
  clearTimeout(timers.list)
  let id=p?p.id:'',self=id=='web',selfReload=self&&(cmd=='reload'||cmd=='restart')
  if(selfReload){
    try{await pending.list}catch(e){}
    showReconnect('Web 服务正在重启…','正在热更新 Web 插件，完成后页面会自动刷新。')
    try{
      await rawFetch('/api/action',{method:'POST',cache:'no-store',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({action:cmd,id})})
    }catch(e){}
    busy=false
    $('scan').disabled=false
    $('upload').disabled=false
    waitWebReconnect()
    return
  }
  try{
    await pending.list
    if(p&&(!online||find(id)!==p))return toast('请刷新插件状态后重试',true)
    let au=cmd=='autostart-on'||cmd=='autostart-off'
    let params=id?{action:au?'autostart':cmd,id}:{action:cmd}
    if(au)params.value=cmd=='autostart-on'?'1':'0'
    let data=await request('action',new URLSearchParams(params))
    if(id==channel.value&&cmd!='uninstall'&&auto)poll('log')
    toast(id?(au?(cmd=='autostart-on'?'已开启 ':'已关闭 ')+id+' 自动启动':cmd=='reload'?'已重载 '+id+'，加载磁盘最新版':labels[cmd]+' '+id+' 的请求已完成'):'扫描完成，共 '+(data.plugins??plugins.length)+' 个插件')
  }catch(e){
    toast(e.name=='Error'?e.message:self?'web 连接中断，正在尝试重连':'无法确认操作结果',true)
  }finally{
    busy=false
    $('scan').disabled=false
    $('upload').disabled=false
    clearTimeout(timers.list)
    if(!document.hidden)timers.list=setTimeout(()=>poll('list'),self&&(cmd=='restart'||cmd=='reload')?1400:150)
  }
}
const file=$('file')
$('upload').onclick=()=>{if(!busy)file.click()}
file.onchange=()=>{let f=file.files[0];file.value='';if(f)uploadPackage(f)}
async function uploadPackage(f){
  if(busy)return toast('正在处理其他操作，请稍候',true)
  if(!/\.xil$/i.test(f.name))return toast('请选择 .xil 插件包',true)
  if(f.size<128||f.size>2*1024*1024)return toast('插件包大小需在 128 B ~ 2 MiB 之间',true)
  closePanel()
  busy=true
  clearTimeout(timers.list)
  $('upload').disabled=$('scan').disabled=true
  let ctrl=new AbortController(),timeout=setTimeout(()=>ctrl.abort(),30000)
  try{
    let resp=await fetch('/api/upload?name='+encodeURIComponent(f.name),{method:'POST',cache:'no-store',signal:ctrl.signal,headers:{'Content-Type':'application/octet-stream'},body:f})
    let raw=await resp.text(),j
    try{j=JSON.parse(raw)}catch{throw Error('设备返回异常响应')}
    if(!resp.ok||!j.ok)throw Error(j.error||'安装失败')
    if(j.pending)toast('已上传 '+j.id+' v'+j.version+'；当前仍运行 v'+j.loaded_version+'，点击“重载”后生效',false,6500)
    else toast('已安装 '+j.id+' v'+j.version+'（'+j.files+' 个文件，'+kb(Math.ceil(j.bytes/1024))+'）',false,4200)
    last=''
  }catch(e){
    toast(e.name=='AbortError'?'上传超时':e.name=='Error'?e.message:'上传失败，web 连接可能中断',true)
  }finally{
    clearTimeout(timeout)
    busy=false
    $('upload').disabled=$('scan').disabled=false
    clearTimeout(timers.list)
    if(!document.hidden){
      timers.list=setTimeout(()=>poll('list'),150)
      if(auto)poll('system')
    }
  }
}
const drop=$('plugins')
if(drop){
  drop.ondragover=e=>{e.preventDefault();drop.classList.add('drop')}
  drop.ondragleave=e=>{if(!drop.contains(e.relatedTarget))drop.classList.remove('drop')}
  drop.ondrop=e=>{e.preventDefault();drop.classList.remove('drop');let f=e.dataTransfer.files[0];if(f)uploadPackage(f)}
}
function log(id){
  popup(id+' · 运行日志','log')
  logId=id
  paused=false
  logData=''
  logTime=add(content,'small','正在读取…')
  pre=add(content,'pre')
  let pause=action('暂停',()=>{
    paused=!paused
    pause.textContent=paused?'继续':'暂停'
    if(paused)clearTimeout(timers.log)
    else poll('log')
  })
  action('刷新',()=>{if(paused)pause.click();else poll('log')})
  saveLog=action('下载日志',()=>download(id+'.log',logData),'primary')
  saveLog.disabled=true
  poll('log')
}
modal.onclose=()=>{
  if(modal.open)return
  clearTimeout(timers.log)
  logId=logData=''
  pre=null
  follow()
  content.replaceChildren()
  $('actions').replaceChildren()
}
$('scan').onclick=()=>execute('scan')
function refresh(){let p=[poll('list'),poll('system')];if(view=='files')p.push(fsLoad(filePath));return Promise.all(p)}
$('refresh').onclick=async function(){
  this.disabled=true
  this.className='busy'
  await Promise.all([refresh(),poll('log')])
  this.className=''
  this.disabled=false
  toast(listError||sysError?'部分数据刷新失败':'数据已刷新',listError||sysError)
}
function route(){
  clearSlice()
  view=location.hash=='#monitor'?'monitor':location.hash=='#files'?'files':'manage'
  monitor=view=='monitor'
  $('system').hidden=view!='monitor'
  $('plugins').hidden=view!='manage'
  $('lower').hidden=view!='manage'
  $('files').hidden=view!='files'
  document.querySelectorAll('nav a').forEach(a=>{
    let target=a.getAttribute('href')||''
    if((view=='monitor'&&target=='#monitor')||(view=='files'&&target=='#files')||(view=='manage'&&target=='#manage'))a.setAttribute('aria-current','page')
    else a.removeAttribute('aria-current')
  })
  if(monitor)$('system').prepend($('trend'))
  else $('lower').prepend($('trend'))
  if(monitor)details()
  if(view=='manage'){last='';apply(false);follow()}
  else follow()
  if(view=='files'){if(sys)fileSpace(sys.storage.userdata);fsLoad(filePath)}
  emitPluginEvent('view',view)
}
function resume(){
  clearInterval(tick)
  for(let k in timers)clearTimeout(timers[k])
  if(document.hidden)return
  if(auto)refresh()
  if(logId)poll('log')
  else follow()
  if(auto)tick=setInterval(uptime,1000)
}
$('auto').onclick=()=>{
  auto=!auto
  $('auto').textContent=auto?'暂停自动刷新':'恢复自动刷新'
  if(auto)resume()
  else{clearInterval(tick);clearTimeout(timers.list);clearTimeout(timers.system);follow()}
}
new IntersectionObserver(([entry])=>{
  inView=entry.isIntersecting
  if(!logId)follow()
}).observe($('tail'))
window.onhashchange=route
document.onvisibilitychange=resume
async function boot(){
  try{
    let resp=await rawFetch('/api/session',{cache:'no-store'})
    let j=await resp.json()
    if(resp.ok&&j&&j.ok){
      applyLoginInfo(j)
      if(j.authenticated){route();resume();return}
      showLogin()
      return
    }
  }catch(e){
    // Device temporarily unreachable: let the normal offline UI retry.
    route();resume();return
  }
  showLogin()
}
$('password').onclick=changePassword
$('logout').onclick=confirmLogout
boot()
