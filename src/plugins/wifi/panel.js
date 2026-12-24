(function(api){
  'use strict'
  var doc=document, timer=0, busy=false, alive=true
  api.style(
    '.wifi-top{display:flex;align-items:center;justify-content:center;width:32px;height:32px;padding:0;border:0;border-radius:4px;background:none;color:#5be5b0;cursor:pointer;flex:none}'+
    '.wifi-top:hover{background:#ffffff0d;color:#8af1ca}'+
    '.wifi-top:focus-visible{outline:2px solid #5be5b0;outline-offset:2px}'+
    '.wifi-top:active{transform:scale(.95)}'+
    '.wifi-top svg{width:19px;height:19px;fill:none;stroke:currentColor;stroke-width:1.5;stroke-linecap:round;stroke-linejoin:round;flex:none;pointer-events:none}'+
    '.wifi-pop{position:fixed;z-index:80;width:250px;max-width:calc(100vw - 16px);padding:10px 12px;border:1px solid #46545a;border-radius:6px;background:#15181b;box-shadow:0 10px 32px #000b;color:#dfe6ea;font:12px/1.45 "Segoe UI","Microsoft YaHei",sans-serif;pointer-events:auto;user-select:text}'+
    '.wifi-pop h4{display:flex;align-items:center;gap:6px;margin:0 0 8px;font-size:13px;font-weight:600;color:#f0f4f5;white-space:nowrap}'+
    '.wifi-pop .wifi-dot{width:7px;height:7px;border-radius:50%;background:#5be5b0;box-shadow:0 0 0 3px #5be5b026;flex:none}'+
    '.wifi-pop .wifi-pop-ssid{min-width:0;overflow:hidden;text-overflow:ellipsis;color:#5be5b0}'+
    '.wifi-pop dl{display:grid;grid-template-columns:auto minmax(0,1fr);gap:4px 12px;margin:0}'+
    '.wifi-pop dt{color:#97a1a9;white-space:nowrap}'+
    '.wifi-pop dd{margin:0;text-align:right;color:#dfe6ea;font-family:Consolas,monospace;overflow-wrap:anywhere}'+
    '.wifi-pop .wifi-pop-bars{display:inline-flex;align-items:flex-end;gap:2px;height:12px;margin-right:4px;vertical-align:-2px}'+
    '.wifi-pop .wifi-pop-bars i{display:block;width:3px;border-radius:1px;background:#3b444a}'+
    '.wifi-pop .wifi-pop-bars i:nth-child(1){height:4px}'+
    '.wifi-pop .wifi-pop-bars i:nth-child(2){height:6px}'+
    '.wifi-pop .wifi-pop-bars i:nth-child(3){height:9px}'+
    '.wifi-pop .wifi-pop-bars i:nth-child(4){height:12px}'+
    '.wifi-pop .wifi-pop-bars.s4 i:nth-child(-n+4),.wifi-pop .wifi-pop-bars.s3 i:nth-child(-n+3),.wifi-pop .wifi-pop-bars.s2 i:nth-child(-n+2),.wifi-pop .wifi-pop-bars.s1 i:nth-child(1){background:#5be5b0}'+
    '.wifi-pop .wifi-pop-bars.s2 i:nth-child(-n+2),.wifi-pop .wifi-pop-bars.s1 i:nth-child(1){background:#f0a85b}'+
    '.wifi-pop .wp-rate,.wifi-pop .wp-total{display:flex;justify-content:flex-end;gap:8px;flex-wrap:wrap}'+
    '.wifi-pop .wp-down{color:#5be5b0}'+
    '.wifi-pop .wp-up{color:#7fb7ff}'+
    '.wifi-pop .wifi-hint{margin:8px 0 0;padding-top:6px;border-top:1px solid #262b2f;color:#7f8a91;font-size:11px}'
  )
  var btn=doc.createElement('button')
  btn.type='button'
  btn.className='wifi-top'
  btn.hidden=true
  btn.setAttribute('aria-label','WiFi 连接信息')
  btn.setAttribute('aria-describedby','wifi-pop')
  btn.innerHTML='<svg viewBox="0 0 24 24" aria-hidden="true"><path d="M2.5 8.5a15 15 0 0 1 19 0M5.5 12.5a10 10 0 0 1 13 0M8.5 16.5a5 5 0 0 1 7 0M12 20h.1"/></svg>'
  var pop=doc.createElement('div')
  pop.className='wifi-pop'
  pop.id='wifi-pop'
  pop.setAttribute('role','tooltip')
  pop.hidden=true
  pop.innerHTML='<h4><span class="wifi-dot"></span><span>WiFi 已连接</span><span class="wifi-pop-ssid"></span></h4>'+
    '<dl><dt>IP 地址</dt><dd class="wp-ip">—</dd>'+
    '<dt>地址来源</dt><dd class="wp-src">—</dd>'+
    '<dt>MAC 地址</dt><dd class="wp-mac">—</dd>'+
    '<dt>网关</dt><dd class="wp-gw">—</dd>'+
    '<dt>信号</dt><dd><span class="wifi-pop-bars" aria-hidden="true"><i></i><i></i><i></i><i></i></span><span class="wp-sig">—</span></dd>'+
    '<dt>信道</dt><dd class="wp-chan">—</dd>'+
    '<dt>BSSID</dt><dd class="wp-bssid">—</dd>'+
    '<dt>实时速率</dt><dd class="wp-rate"><span class="wp-down">↓ 0 B/s</span><span class="wp-up">↑ 0 B/s</span></dd>'+
    '<dt>累计流量</dt><dd class="wp-total"><span class="wp-down">↓ 0 B</span><span class="wp-up">↑ 0 B</span></dd></dl>'+
    '<p class="wifi-hint">点击图标打开 WiFi 设置</p>'
  var ssidPop=pop.querySelector('.wifi-pop-ssid'), ipPop=pop.querySelector('.wp-ip'), gwPop=pop.querySelector('.wp-gw'), srcPop=pop.querySelector('.wp-src'), macPop=pop.querySelector('.wp-mac')
  var sigPop=pop.querySelector('.wp-sig'), barsPop=pop.querySelector('.wifi-pop-bars'), chanPop=pop.querySelector('.wp-chan'), bssidPop=pop.querySelector('.wp-bssid')
  var downRateEl=pop.querySelector('.wp-rate .wp-down'), upRateEl=pop.querySelector('.wp-rate .wp-up')
  var downTotalEl=pop.querySelector('.wp-total .wp-down'), upTotalEl=pop.querySelector('.wp-total .wp-up')
  var lastTraffic=null, rateDown=0, rateUp=0
  function put(n,v){if(n.textContent!==v)n.textContent=v}
  function fmtBytes(n){
    n=Math.max(0,Number(n)||0)
    if(n>=1073741824)return (n/1073741824).toFixed(2)+' GiB'
    if(n>=1048576)return (n/1048576).toFixed(2)+' MiB'
    if(n>=1024)return (n/1024).toFixed(1)+' KiB'
    return Math.round(n)+' B'
  }
  function fmtRate(n){
    n=Math.max(0,Number(n)||0)
    if(n>=1048576)return (n/1048576).toFixed(2)+' MB/s'
    if(n>=1024)return (n/1024).toFixed(1)+' KB/s'
    return Math.round(n)+' B/s'
  }
  function resetTraffic(){lastTraffic=null;rateDown=rateUp=0}
  function updateTraffic(j,now){
    var rx=Number(j.rx_bytes),tx=Number(j.tx_bytes)
    if(!isFinite(rx)||rx<0)rx=0
    if(!isFinite(tx)||tx<0)tx=0
    if(lastTraffic&&rx>=lastTraffic.rx&&tx>=lastTraffic.tx){
      var dt=(now-lastTraffic.t)/1000
      if(dt>0.2&&dt<=10){
        rateDown=(rx-lastTraffic.rx)/dt
        rateUp=(tx-lastTraffic.tx)/dt
      }else if(dt>0.2){rateDown=rateUp=0}
    }else{rateDown=rateUp=0}
    lastTraffic={rx:rx,tx:tx,t:now}
    put(downRateEl,'↓ '+fmtRate(rateDown))
    put(upRateEl,'↑ '+fmtRate(rateUp))
    put(downTotalEl,'↓ '+fmtBytes(rx))
    put(upTotalEl,'↑ '+fmtBytes(tx))
  }
  function pct(dbm){return Math.max(0,Math.min(100,Math.round(2*(dbm+100))))}
  function level(p){return p>=75?'s4':p>=50?'s3':p>=25?'s2':'s1'}
  function chanOf(freq){
    if(freq>=2412&&freq<=2472)return Math.round((freq-2407)/5)
    if(freq==2484)return 14
    if(freq>=5000)return Math.round((freq-5000)/5)
    return ''
  }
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
  function show(){
    if(btn.hidden||!alive)return
    clearHide()
    pop.hidden=false
    place()
  }
  function hide(){clearHide();pop.hidden=true}
  function hideLater(){
    clearHide()
    hideTimer=setTimeout(function(){
      hideTimer=0
      if(!btnHover&&!popHover&&!btnFocus)pop.hidden=true
    },160)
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
  function render(j){
    var connected=!!(j&&j.configured&&j.iface_exists&&j.wpa_running&&String(j.wpa_state||'').toUpperCase()=='COMPLETED')
    if(!connected){resetTraffic();dismiss();btn.hidden=true;return}
    var ssid=j.ssid||j.config_ssid||'WiFi'
    var hasSig=typeof j.signal=='number'&&isFinite(j.signal)
    var p=hasSig?pct(j.signal):null
    put(ssidPop,ssid)
    put(ipPop,j.ip||'正在获取 IP…')
    var src=j.ip_source==='dhcp-fallback'?'DHCP（静态 IP 冲突回退）':j.ip_source==='static'?('静态 IP'+(j.static_conflict?'（存在冲突）':'')):j.ip_source==='dhcp'?'DHCP':'—'
    put(srcPop,src)
    put(macPop,j.mac||'—')
    put(gwPop,j.gateway||'—')
    put(sigPop,hasSig?j.signal+' dBm ('+p+'%)':'—')
    barsPop.className='wifi-pop-bars'+(p==null?'':' '+level(p))
    barsPop.hidden=p==null
    var ch=j.freq?chanOf(j.freq):''
    put(chanPop,j.freq?((ch?'信道 '+ch+' · ':'')+j.freq+' MHz'):'—')
    put(bssidPop,j.bssid||'—')
    updateTraffic(j,Date.now())
    btn.setAttribute('aria-label','WiFi 已连接 '+ssid+(hasSig?'，信号 '+j.signal+' dBm':'')+'，点击打开设置')
    btn.hidden=false
  }
  async function load(){
    if(busy||!alive)return
    busy=true
    try{
      var resp=await fetch(api.url('api/status'),{cache:'no-store'})
      var j=await resp.json()
      if(!resp.ok||!j.ok)throw Error('status')
      if(alive)render(j)
    }catch(e){
      if(alive){dismiss();btn.hidden=true}
    }finally{busy=false}
  }
  function loop(){
    clearTimeout(timer)
    if(!alive||doc.hidden)return
    timer=setTimeout(async function(){
      await load()
      loop()
    },2500)
  }
  function wake(){
    clearTimeout(timer)
    if(!alive)return
    load()
    loop()
  }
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
