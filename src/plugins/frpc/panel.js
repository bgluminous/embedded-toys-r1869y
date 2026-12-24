(function(api){
  'use strict'
  var doc=document, timer=0, busy=false, alive=true
  api.style(
    '.frp-top{display:flex;align-items:center;justify-content:center;width:32px;height:32px;padding:0;border:0;border-radius:4px;background:none;color:#5be5b0;cursor:pointer;flex:none}'+
    '.frp-top:hover{background:#ffffff0d}'+
    '.frp-top:focus-visible{outline:2px solid #5be5b0;outline-offset:2px}'+
    '.frp-top:active{transform:scale(.95)}'+
    '.frp-top.ok{color:#5be5b0}.frp-top.warn{color:#f0a85b}.frp-top.bad{color:#ff9a8a}'+
    '.frp-top svg{width:19px;height:19px;fill:none;stroke:currentColor;stroke-width:1.5;stroke-linecap:round;stroke-linejoin:round;flex:none;pointer-events:none}'+
    '.frp-pop{position:fixed;z-index:80;width:290px;max-width:calc(100vw - 16px);padding:10px 12px;border:1px solid #46545a;border-radius:6px;background:#15181b;box-shadow:0 10px 32px #000b;color:#dfe6ea;font:12px/1.45 "Segoe UI","Microsoft YaHei",sans-serif;pointer-events:auto;user-select:text}'+
    '.frp-pop h4{display:flex;align-items:center;gap:6px;margin:0 0 8px;font-size:13px;font-weight:600;color:#f0f4f5;white-space:nowrap}'+
    '.frp-pop .frp-dot{width:7px;height:7px;border-radius:50%;background:#5be5b0;box-shadow:0 0 0 3px #5be5b026;flex:none}'+
    '.frp-pop.warn .frp-dot{background:#f0a85b;box-shadow:0 0 0 3px #f0a85b26}'+
    '.frp-pop.bad .frp-dot{background:#ff9a8a;box-shadow:0 0 0 3px #ff9a8a26}'+
    '.frp-pop dl{display:grid;grid-template-columns:auto minmax(0,1fr);gap:4px 12px;margin:0}'+
    '.frp-pop dt{color:#97a1a9;white-space:nowrap}'+
    '.frp-pop dd{margin:0;text-align:right;color:#dfe6ea;font-family:Consolas,monospace;overflow-wrap:anywhere}'+
    '.frp-pop .fp-proxies{margin:7px 0 0;padding-top:6px;border-top:1px solid #262b2f;display:grid;gap:3px}'+
    '.frp-pop .fp-px{overflow-wrap:anywhere;color:#cfd7dc}'+
    '.frp-pop .fp-px .ok{color:#5be5b0}.frp-pop .fp-px .bad{color:#ff9a8a}'+
    '.frp-pop .fp-err{margin:6px 0 0;color:#ff9a8a;overflow-wrap:anywhere}'+
    '.frp-pop .frp-hint{margin:8px 0 0;padding-top:6px;border-top:1px solid #262b2f;color:#7f8a91;font-size:11px}'
  )
  var btn=doc.createElement('button')
  btn.type='button'
  btn.className='frp-top'
  btn.hidden=true
  btn.setAttribute('aria-label','FRP 状态')
  btn.setAttribute('aria-describedby','frp-pop')
  btn.innerHTML='<svg viewBox="0 0 24 24" aria-hidden="true"><path d="M8 3v5M16 3v5M6 8h12v4a6 6 0 0 1-12 0zM12 18v3"/></svg>'
  var pop=doc.createElement('div')
  pop.className='frp-pop'
  pop.id='frp-pop'
  pop.setAttribute('role','tooltip')
  pop.hidden=true
  pop.innerHTML='<h4><span class="frp-dot"></span><span class="fp-title">FRP</span></h4>'+
    '<dl><dt>服务器</dt><dd class="fp-server">—</dd>'+
    '<dt>状态</dt><dd class="fp-state">—</dd>'+
    '<dt>Run ID</dt><dd class="fp-run">—</dd>'+
    '<dt>活动连接</dt><dd class="fp-conn">—</dd></dl>'+
    '<div class="fp-proxies"></div>'+
    '<p class="fp-err" hidden></p>'+
    '<p class="frp-hint">点击图标打开 FRPC 设置</p>'
  var titleEl=pop.querySelector('.fp-title'), srvEl=pop.querySelector('.fp-server'),
      stateEl=pop.querySelector('.fp-state'), runEl=pop.querySelector('.fp-run'),
      connEl=pop.querySelector('.fp-conn'), pxEl=pop.querySelector('.fp-proxies'), errEl=pop.querySelector('.fp-err')
  var lastErr=''
  function put(el,v){if(el.textContent!==v)el.textContent=v}
  function place(){
    if(pop.hidden)return
    var r=btn.getBoundingClientRect(),w=pop.offsetWidth,h=pop.offsetHeight
    var left=Math.min(innerWidth-w-8,Math.max(8,r.right-w))
    var top=r.bottom+8
    if(top+h>innerHeight-8)top=Math.max(8,r.top-h-8)
    pop.style.left=Math.round(left)+'px'
    pop.style.top=Math.round(top)+'px'
  }
  var hideTimer=0,btnHover=false,popHover=false,btnFocus=false
  function clearHide(){if(hideTimer){clearTimeout(hideTimer);hideTimer=0}}
  function show(){if(btn.hidden||!alive)return;clearHide();pop.hidden=false;place()}
  function hide(){clearHide();pop.hidden=true}
  function hideLater(){
    clearHide()
    hideTimer=setTimeout(function(){hideTimer=0;if(!btnHover&&!popHover&&!btnFocus)pop.hidden=true},160)
  }
  function dismiss(){btnHover=popHover=btnFocus=false;hide()}
  btn.onclick=function(){dismiss();api.openSettings(api.id)}
  btn.addEventListener('mouseenter',function(){btnHover=true;show()})
  btn.addEventListener('mouseleave',function(){btnHover=false;hideLater()})
  btn.addEventListener('focus',function(){btnFocus=true;show()})
  btn.addEventListener('blur',function(){btnFocus=false;hideLater()})
  pop.addEventListener('mouseenter',function(){popHover=true;clearHide()})
  pop.addEventListener('mouseleave',function(){popHover=false;hideLater()})
  window.addEventListener('resize',dismiss)
  window.addEventListener('scroll',dismiss,true)
  api.mount('header-right',btn)
  api.mount('body',pop)

  var stateNames={unconfigured:'未配置',invalid:'配置无效',connecting:'正在连接',connected:'已连接',reconnecting:'重连中',stopped:'已停止'}
  function render(j){
    if(!j||!j.configured){
      if(lastErr)put(titleEl,'FRP '+lastErr)
      hide();btn.hidden=true;return
    }
    var st=String(j.state||'')
    var cls='ok',stName=stateNames[st]||st||'未知'
    if(st!='connected'){cls=(st=='connecting'||st=='reconnecting')?'warn':'bad'}
    btn.className='frp-top '+cls
    pop.className='frp-pop '+cls
    btn.setAttribute('aria-label','FRP '+stName+'，点击打开设置')
    btn.hidden=false
    put(titleEl,st=='connected'?'FRP 已连接':'FRP '+stName)
    put(srvEl,(j.server_addr||'')+':'+(j.server_port||''))
    put(stateEl,stName+' · TCPMux '+(j.tcp_mux?'开':'关'))
    put(runEl,j.run_id||'—')
    put(connEl,'活动 '+(j.active_conns||0)+' / 累计 '+(j.total_conns||0))
    pxEl.replaceChildren()
    var list=j.proxies||[]
    if(!list.length){
      var e=doc.createElement('div');e.className='fp-px';e.textContent='未配置 TCP 映射';pxEl.appendChild(e)
    }else{
      list.forEach(function(p){
        var line=doc.createElement('div');line.className='fp-px'
        var ns=doc.createElement('span');ns.className=(p.state=='running')?'ok':'bad';ns.textContent=p.name;line.appendChild(ns)
        var more=(p.state=='running')?(' → '+(p.remote_addr||(':'+p.remote_port))):(p.state=='error'?(' 失败'+(p.error?'：'+p.error:'')):' 等待中')
        line.appendChild(doc.createTextNode(more))
        pxEl.appendChild(line)
      })
    }
    var msg=j.last_error||j.config_error||''
    if(msg){errEl.textContent=msg;errEl.hidden=false}else{errEl.textContent='';errEl.hidden=true}
    if(!pop.hidden)place()
  }
  async function load(){
    if(busy||!alive)return
    busy=true
    try{
      var resp=await fetch(api.url('api/status'),{cache:'no-store'})
      var j=await resp.json()
      if(!resp.ok||!j.ok)throw Error('status')
      lastErr=''
      if(alive)render(j)
    }catch(e){
      if(alive){hide();btn.hidden=true}
    }finally{busy=false}
  }
  function loop(){
    clearTimeout(timer)
    if(!alive||doc.hidden)return
    timer=setTimeout(async function(){await load();loop()},2500)
  }
  function wake(){clearTimeout(timer);if(!alive)return;load();loop()}
  doc.addEventListener('visibilitychange',wake)
  api.onCleanup(function(){
    alive=false
    clearTimeout(timer)
    clearHide()
    doc.removeEventListener('visibilitychange',wake)
    window.removeEventListener('resize',dismiss)
    window.removeEventListener('scroll',dismiss,true)
  })
  load()
  loop()
})(api)
