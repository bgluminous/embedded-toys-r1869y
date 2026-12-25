#!/usr/bin/env python3
"""Generate docs/plugin-web-preview.html: single-file offline preview of the
R1869Y Web plugin manager (real web/index.html + style.css + app.js, with a
mock fetch() layer and simulated plugin data; no external resources)."""
import json
import os

B = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(B, "..", ".."))
WEB = os.path.join(ROOT, "src", "web")
OUT = os.path.join(ROOT, "docs", "plugin-web-preview.html")

MOCK_JS = r"""
(function () {
  "use strict";
  var pid = 850, start = Date.now()
  var pluginFiles = {
    web: ["run.sh","webd"],
    ssh: ["dropbear","dropbear_ed25519_host_key","run.sh"],
    wifi: ["LIB/libdl.so.0","LIB/libgcc_s.so.1","LIB/libnl-3.so.200","LIB/libnl-genl-3.so.200","LIB/libpthread.so.0","LIB/librt.so.0","default.cfg","panel.js","run.sh","ui.html","wifi-manage","wpa_supplicant"],
    frpc: ["default.cfg","frpc","panel.js","run.sh","ui.html"],
    adb: ["LIB/libdl.so.0","LIB/libnvram.so","LIB/libpthread.so.0","LIB/libutil.so.0","adbd","run.sh"],
    demo: ["run.sh","data.txt"]
  }
  var pluginVersions = {web:"10", ssh:"1", wifi:"6", frpc:"1", adb:"2"}
  var pluginSizes = {web:__WEB_PKG_SIZE__, ssh:240653, wifi:__WIFI_PKG_SIZE__, frpc:__FRPC_PKG_SIZE__, adb:52029, demo:2048}
  var pluginFileSize = {web:{webd:96824,"run.sh":49}, ssh:{dropbear:454440,dropbear_ed25519_host_key:83,"run.sh":133}, wifi:{"panel.js":__WIFI_PANEL_SIZE__,"ui.html":__WIFI_UI_SIZE__,"wifi-manage":102696,wpa_supplicant:528808,"run.sh":156,"default.cfg":__WIFI_CFG_SIZE__}, frpc:{"default.cfg":__FRPC_CFG_SIZE__,"frpc":__FRPC_BIN_SIZE__,"panel.js":__FRPC_PANEL_SIZE__,"run.sh":__FRPC_RUN_SIZE__,"ui.html":__FRPC_UI_SIZE__}, adb:{adbd:30700,"run.sh":883,"LIB/libnvram.so":2156,"LIB/libdl.so.0":9020,"LIB/libpthread.so.0":54180,"LIB/libutil.so.0":4656}}
  var plugins = [
    ["web", "local", 665, "running", 80, true],
    ["ssh", "local", 662, "running", 0, true],
    ["wifi", "local", 667, "running", 0, true],
    ["frpc", "local", 670, "running", 0, true],
    ["adb", "local", 669, "running", 0, true]
  ].map(plugin)
  function plugin(row) {
    var id = row[0], pkg = !!row[5], pid = row[2]
    var fsizes = pluginFileSize[id] || {}
    return {id:id, name:id, version:pluginVersions[id]||"1", state:row[3], pid:pid,
      loaded:pkg?true:true, enabled:row[3]!="disabled", autostart:true, manual_stop:!pid,
      fails:0, source:row[1], health_port:row[4]||0, has_old:false, trial:false,
      packaged:pkg, format:pkg?"package":"directory", pkg:pkg?id+".xil":"",
      pkg_size: pkg ? (pluginSizes[id]||0) : 0,
      files: (pluginFiles[id]||[]).map(function(p){return {path:p,size:fsizes[p]||(p.indexOf("LIB/")===0?9000:128),mode:"0755"}}),
      cfg:pkg&&(id=="wifi"||id=="frpc")?id+".cfg":"", cfg_disk:pkg&&(id=="wifi"||id=="frpc")?"/mnt/userdata/plugins/"+id+".cfg":"",
      has_update:false, mem_kb:pid?({web:176,ssh:212,wifi:80,adb:384}[id]||96):0, procs:pid?1:0,
      stage:"/tmp/plugins/"+id}
  }
  // The first scan simulates finding more plugins, up to the device limit.
  var extra = ["dns","ntp","ddns","frpc","mqtt","vpn","syslog","sftp","netmon","proxy","uart","http"]
  var configs = {
    wifi: "# R1869Y wifi configuration (editable in the Web console)\nssid=Luminous Temporary\npassword=preview-password\nkey_mgmt=WPA-PSK\nhidden=0\nip_mode=dhcp\n",
    frpc: "# R1869Y frpc configuration (TCP proxies only, INI format)\n[common]\nserver_addr = frps.example.com\nserver_port = 7000\ntoken = preview-token\ntcp_mux = 1\n\n[web]\ntype = tcp\nlocal_ip = 127.0.0.1\nlocal_port = 80\nremote_port = 6080\n\n[ssh]\ntype = tcp\nlocal_ip = 127.0.0.1\nlocal_port = 22\nremote_port = 6022\n"
  }
  var wifiScanAt = 0, wifiScanResults = [
    {ssid:"Luminous Smart", bssid:"a4:a9:30:80:75:96", freq:2412, signal:-52, security:"psk", key_mgmt:"WPA-PSK"},
    {ssid:"Luminous Temporary", bssid:"64:09:80:72:31:28", freq:2472, signal:-59, security:"psk", key_mgmt:"WPA-PSK"},
    {ssid:"Luminous-Guest", bssid:"64:09:80:72:31:29", freq:2472, signal:-66, security:"open", key_mgmt:"NONE"},
    {ssid:"Luminous-WiFi6", bssid:"a4:a9:30:80:75:97", freq:5180, signal:-71, security:"mixed", key_mgmt:"WPA-PSK SAE"},
    {ssid:"CU_h6X7", bssid:"9e:b2:e8:25:b8:d0", freq:2462, signal:-81, security:"psk", key_mgmt:"WPA-PSK"},
    {ssid:"Office-8021X", bssid:"9e:b2:e8:25:b8:d1", freq:2437, signal:-84, security:"enterprise", key_mgmt:""}
  ]
  var WIFI_UI_HTML = __WIFI_UI_HTML__
  var WIFI_PANEL_JS = __WIFI_PANEL_JS__
  var FRPC_UI_HTML = __FRPC_UI_HTML__
  var FRPC_PANEL_JS = __FRPC_PANEL_JS__
  function parseFrpcMock(txt) {
    var common = {}, proxies = [], cur = null;
    String(txt || "").split(/\r?\n/).forEach(function (line) {
      line = line.trim();
      if (!line || line[0] == "#" || line[0] == ";") return;
      if (line[0] == "[") {
        var j = line.indexOf("]"); if (j < 0) return;
        var sec = line.slice(1, j).trim();
        if (sec.toLowerCase() == "common") { cur = common; }
        else { cur = {name: sec}; proxies.push(cur); }
        return;
      }
      if (!cur) return;
      var i = line.indexOf("="); if (i < 0) return;
      cur[line.slice(0, i).trim().toLowerCase()] = line.slice(i + 1).trim();
    });
    return {common: common, proxies: proxies};
  }
  function parseMockCfg(txt) {
    var o = {};
    String(txt || "").split(/\r?\n/).forEach(function (line) {
      line = line.trim();
      if (!line || line[0] == "#" || line[0] == ";") return;
      var i = line.indexOf("=");
      if (i < 0) return;
      var k = line.slice(0, i).trim().toLowerCase(), v = line.slice(i + 1).trim();
      if (v.length >= 2 && v[0] == '"' && v[v.length - 1] == '"') v = v.slice(1, -1);
      o[k] = v;
    });
    return o;
  }
  function rawReply(text, type) {
    return Promise.resolve({ ok: true, status: 200, text: function () { return Promise.resolve(text); }, json: function () { return Promise.resolve().then(function () { return JSON.parse(text); }); } });
  }
  var fsDirs = {"": true, cache: true, etc_rw: true, "etc_rw/psnv": true, plugins: true, srv: true, "srv/web": true, var: true}
  var fsMtime = 1766538000
  var fsFiles = {
    "srv/plugin-mgr.state": {text: "web=1\nssh=1\nwifi=1\nadb=1\n"},
    "plugins/adb.xil": {size: 52029, binary: true},
    "plugins/ssh.xil": {size: 240653, binary: true},
    "plugins/web.xil": {size: __WEB_PKG_SIZE__, binary: true},
    "plugins/wifi.xil": {size: __WIFI_PKG_SIZE__, binary: true},
    "plugins/wifi.cfg": {text: configs.wifi},
    "plugins/frpc.xil": {size: __FRPC_PKG_SIZE__, binary: true},
    "plugins/frpc.cfg": {text: configs.frpc},
    "srv/web/app.js": {text: "// R1869Y 插件控制台前端（离线预览中为占位文本）\n"},
    "srv/web/index.html": {text: "<!doctype html>\n<!-- R1869Y 插件控制台页面（离线预览占位） -->\n"},
    "srv/web/style.css": {text: "/* R1869Y 插件控制台样式（离线预览占位） */\n"}
  }
  function fsNorm(p) { return String(p || "").replace(/^\/+|\/+$/g, "") }
  function fsParent(p) { var i = p.lastIndexOf("/"); return i < 0 ? "" : p.slice(0, i) }
  function fsBase(p) { var i = p.lastIndexOf("/"); return i < 0 ? p : p.slice(i + 1) }
  function fsTextOk(name, size) {
    return size <= 65536 && /\.(txt|cfg|conf|ini|json|md|sh|log|js|css|html?|xml|list|state)$/i.test(name)
  }
  function fsList(p) {
    var seen = {}, out = []
    Object.keys(fsDirs).forEach(function (d) {
      if (!d || fsParent(d) !== p || seen[fsBase(d)]) return
      var n = fsBase(d); seen[n] = 1
      out.push({name: n, type: "dir", size: 0, mtime: fsMtime, text: false})
    })
    Object.keys(fsFiles).forEach(function (f) {
      if (fsParent(f) !== p || seen[fsBase(f)]) return
      var n = fsBase(f), x = fsFiles[f], size = x.binary ? (x.size || 0) : String(x.text || "").length
      seen[n] = 1
      out.push({name: n, type: "file", size: size, mtime: fsMtime, text: !x.binary && fsTextOk(n, size)})
    })
    out.sort(function (a, b) { return a.type === b.type ? a.name.localeCompare(b.name) : (a.type === "dir" ? -1 : 1) })
    return out
  }
  function fsRecSize(p) {
    var s = 0, pfx = p ? p + "/" : "";
    Object.keys(fsFiles).forEach(function (f) {
      if (f.indexOf(pfx) === 0) { var x = fsFiles[f]; s += x.binary ? (x.size || 0) : String(x.text || "").length; }
    });
    return s;
  }
  function fsUsage(p) {
    var seen = {}, entries = [], total = 0;
    Object.keys(fsDirs).forEach(function (d) {
      if (!d || fsParent(d) !== p || seen[fsBase(d)]) return;
      var n = fsBase(d), sz = fsRecSize(d);
      seen[n] = 1; total += sz; entries.push({name: n, type: "dir", size: sz});
    });
    Object.keys(fsFiles).forEach(function (f) {
      if (fsParent(f) !== p || seen[fsBase(f)]) return;
      var n = fsBase(f), x = fsFiles[f], sz = x.binary ? (x.size || 0) : String(x.text || "").length;
      seen[n] = 1; total += sz; entries.push({name: n, type: "file", size: sz});
    });
    return {entries: entries, total: total};
  }
  function fsRm(p) {
    Object.keys(fsDirs).forEach(function (d) { if (d === p || d.indexOf(p + "/") === 0) delete fsDirs[d] })
    Object.keys(fsFiles).forEach(function (f) { if (f === p || f.indexOf(p + "/") === 0) delete fsFiles[f] })
  }
  function fsErr(status, msg) {
    var body = JSON.stringify({ok: false, error: msg})
    return Promise.resolve({ok: false, status: status, text: function () { return Promise.resolve(body) }, json: function () { return Promise.resolve({ok: false, error: msg}) }})
  }
  var logs = {
    ssh: "[678] Jan 01 00:00:03 Not backgrounding\n[701] Jan 01 00:00:36 Child connection from 10.11.11.100:7702\n",
    web: "19:21:03  [webd]  Listening on 0.0.0.0:80\n19:21:03  [webd]  Root /mnt/userdata/srv/web\n19:21:03  [webd]  Connected to /tmp/run/plugin-mgr.sock\n19:21:04  [web]   Health check passed on port 80\n19:21:08  [web]   Version 1 stable after update\n",
    wifi: "wifi-manage started (cfg=/tmp/plugins/wifi/wifi.cfg iface=wlan0-vxd poll=1500ms)\nWiFi interface wlan0-vxd ready\nconfig /tmp/plugins/wifi/wifi.cfg unconfigured (no ssid)\n",
    frpc: "config loaded: server=frps.example.com:7000 tcp_mux=1 token=set proxies=2\nlogin to frps frps.example.com:7000 success: run_id=preview-runid01 tcp_mux=1 tls=0 proxies=2\nproxy web started: remote=:6080\nproxy ssh started: remote=:6022\n",
    adb: "adbd started; listening on /dev/android_adb\n"
  }
  function find(id) {
    for (var i = 0; i < plugins.length; i++)
      if (plugins[i].id.toLowerCase() === String(id).toLowerCase()) return plugins[i];
    return null;
  }
  function reply(obj) {
    return Promise.resolve({ ok: true, status: 200, text: function () { return Promise.resolve(JSON.stringify(obj)); }, json: function () { return Promise.resolve(obj); } });
  }
  function action(body) {
    var p = new URLSearchParams(body || "");
    var act = p.get("action"), id = p.get("id");
    if (act === "scan") {
      extra.splice(0).forEach(function (name, i) {
        var item = plugin([name, "local", i%2 ? 0 : ++pid, i%2 ? "stopped" : "running", 0])
        item.name = ["域名解析","时间同步","动态域名","内网穿透","消息服务","虚拟专网","系统日志","文件传输","网络监控","代理服务","串口服务","静态服务"][i]
        plugins.push(item)
        logs[name] = "Found " + name + " (preview)\n"
      })
      return new Promise(resolve=>setTimeout(()=>resolve(reply({ ok: true, plugins: plugins.length })),540));
    }
    var x = find(id);
    if (!x) return reply({ ok: false, error: "plugin not found" });
    if (act === "autostart") {
      var av = p.get("value");
      if (av !== "0" && av !== "1") return reply({ ok: false, error: "invalid autostart value" });
      if (av === "1") {
        x.autostart = true; x.enabled = true; x.manual_stop = false;
        if (x.state === "disabled" || x.state === "stopped" || !x.pid) {
          x.state = "running"; x.pid = ++pid; x.mem_kb = 96; x.procs = 1;
        }
        x.has_update = false; x.has_old = false; x.trial = false;
      } else x.autostart = false;
      logs[id] = (logs[id] || "") + "autostart " + id + " -> " + (x.autostart ? "on" : "off") + " (preview)\n";
      return reply({ ok: true, id: id, enabled: x.enabled, autostart: x.autostart });
    }
    if (act === "stop") { x.state = "stopped"; x.pid = 0; x.manual_stop = true; x.mem_kb = 0; x.procs = 0; }
    else if (act === "start" || act === "restart" || act === "enable") {
      x.state = "running"; x.pid = ++pid; x.enabled = true; x.manual_stop = false;
      x.mem_kb = 96; x.procs = 1;
      if (act === "restart") { x.has_old = false; x.trial = false; }
    } else if (act === "reload") {
      x.state = "running"; x.pid = ++pid; x.enabled = true; x.manual_stop = false;
      x.has_update = false; x.has_old = false; x.trial = false; x.mem_kb = 96; x.procs = 1;
      if (x.version == "1" && x.id == "ssh") x.version = "2";
      logs[id] = (logs[id] || "") + "reloaded to latest disk version (preview)\n";
      return reply({ ok: true, reloaded: id, version: x.version });
    } else if (act === "disable") { x.state = "disabled"; x.enabled = false; x.autostart = false; x.pid = 0; x.manual_stop = true; x.mem_kb = 0; x.procs = 0; }
    else if (act === "uninstall" || act === "remove") {
      plugins = plugins.filter(function (y) { return y !== x; });
      return reply({ ok: true, uninstalled: "local" });
    } else return reply({ ok: false, error: "unknown action" });
    logs[id] += act+" "+id+" (preview)\n";
    return reply({ ok: true });
  }
  window.fetch = function (url, opts) {
    var u = String(url);
    opts = opts || {};
    var sec=Math.floor((Date.now()-start)/1000);
    if (u.indexOf("/api/system") === 0) return reply({
      ok: true, uptime: 3725+sec, load: [0.18, 0.12, 0.08], running: 1, procs: 48, cpu_pct: [7.4,11.6,8.2,5.7,14.2,9.1,10.9,6.8,4.3][Math.floor(sec/3)%9],
      mem: { total_kb: 22160, free_kb: 7360, buffers_kb: 500, cached_kb: 3392,
             avail_kb: 11252, used_kb: 10908, swap_total_kb: 12284, swap_free_kb: 12284,
             anon_kb: 6200, shmem_kb: 840, slab_kb: 2640, sreclaim_kb: 1180,
             sunreclaim_kb: 1460, kernel_stack_kb: 32, page_tables_kb: 72 },
      storage: {
        userdata: { total_kb: 3488, used_kb: 1004, free_kb: 2484, use_pct: 28.8 },
        tmp: { used_kb: 780, files: 32 }
      },
      mtd: [
        { dev: "mtd0", name: "zloader", size_kb: 32, blocks: 1, mount: "", rw: false, used_kb: 12, free_kb: 20, use_pct: 37.0 },
        { dev: "mtd1", name: "nvrofs", size_kb: 32, blocks: 1, mount: "/mnt/nvrofs", rw: false, used_kb: 12, free_kb: 20, use_pct: 37.3 },
        { dev: "mtd2", name: "uboot", size_kb: 160, blocks: 5, mount: "", rw: false, used_kb: 145, free_kb: 15, use_pct: 90.6 },
        { dev: "mtd3", name: "imagefs", size_kb: 3904, blocks: 122, mount: "/mnt/imagefs", rw: false, used_kb: 3861, free_kb: 42, use_pct: 98.9 },
        { dev: "mtd4", name: "rootfs", size_kb: 576, blocks: 18, mount: "/", rw: false, used_kb: 550, free_kb: 26, use_pct: 95.4 },
        { dev: "mtd5", name: "userdata", size_kb: 3488, blocks: 109, mount: "/mnt/userdata", rw: true, used_kb: 1004, free_kb: 2484, use_pct: 28.8 }
      ]
    });
    if (u.indexOf("/api/list") === 0) return reply({ ok: true, plugins: plugins });
    if (u.indexOf("/api/panel/wifi.js") === 0) return rawReply(WIFI_PANEL_JS, "application/javascript");
    if (u.indexOf("/api/plugin/wifi/ui.html") === 0) return rawReply(WIFI_UI_HTML, "text/html");
    if (u.indexOf("/api/plugin/wifi/api/status") === 0) {
      var cw = parseMockCfg(configs.wifi), cs = cw.ssid || "";
      var wt = Math.floor((Date.now() - start) / 1000), wrx = 1155931 + wt * 14221, wtx = 84210 + wt * 1837;
      var wst = String(cw.ip_mode || "dhcp").toLowerCase() === "static";
      var wsrc = wst ? "static" : "dhcp";
      if (!cs) return reply({ ok: true, configured: false, config_ssid: "", config_key_mgmt: "", config_hidden: false, ip_mode: "dhcp", ip_source: "", static_ip: "", static_netmask: "", static_gateway: "", static_dns: "", conflict_fallback: false, static_conflict: false, static_fallback_active: false, iface: "wlan0-vxd", iface_exists: true, iface_up: true, mac: cw.mac || "02:11:22:33:44:55", wpa_running: true, udhcpc_running: false, wpa_state: "INACTIVE", ssid: "", bssid: "", freq: 0, wpa_key_mgmt: "", signal: null, ip: "", netmask: "", gateway: "", rx_bytes: 0, tx_bytes: 0, rx_packets: 0, tx_packets: 0 });
      return reply({ ok: true, configured: true, config_ssid: cs, config_key_mgmt: cw.key_mgmt || "WPA-PSK", config_hidden: false, ip_mode: wst ? "static" : "dhcp", ip_source: wsrc, static_ip: cw.ip || "", static_netmask: cw.netmask || "", static_gateway: cw.gateway || "", static_dns: cw.dns || "", conflict_fallback: wst && String(cw.conflict_fallback == null ? "1" : cw.conflict_fallback).toLowerCase() != "0", static_conflict: false, static_fallback_active: false, iface: "wlan0-vxd", iface_exists: true, iface_up: true, mac: cw.mac || "02:11:22:33:44:55", wpa_running: true, udhcpc_running: !wst, wpa_state: "COMPLETED", ssid: cs, bssid: "a4:a9:30:80:75:96", freq: 2412, wpa_key_mgmt: "WPA2-PSK", signal: -58, ip: wst ? (cw.ip || "192.168.123.103") : "192.168.123.103", netmask: wst ? (cw.netmask || "255.255.255.0") : "255.255.255.0", gateway: wst ? (cw.gateway || "") : "192.168.123.1", rx_bytes: wrx, tx_bytes: wtx, rx_packets: 5711 + wt * 20, tx_packets: 620 + wt * 6 });
    }
    if (u.indexOf("/api/plugin/wifi/api/scan") === 0) {
      var sq = new URLSearchParams(u.split("?")[1] || ""), sa = sq.get("action");
      if (sa === "start") { wifiScanAt = Date.now(); return reply({ ok: true }); }
      if (sa === "results") {
        if (!wifiScanAt || Date.now() - wifiScanAt < 900) return reply({ ok: true, scanning: true, results: [] });
        return reply({ ok: true, scanning: false, results: wifiScanResults });
      }
      return reply({ ok: false, error: "invalid scan action" });
    }
    if (u.indexOf("/api/panel/frpc.js") === 0) return rawReply(FRPC_PANEL_JS, "application/javascript");
    if (u.indexOf("/api/plugin/frpc/ui.html") === 0) return rawReply(FRPC_UI_HTML, "text/html");
    if (u.indexOf("/api/plugin/frpc/api/status") === 0) {
      var fc = parseFrpcMock(configs.frpc), fcom = fc.common;
      var fsrv = fcom.server_addr || "";
      if (!fsrv) return reply({ ok: true, configured: false, state: "unconfigured", config_error: "", server_addr: "", server_port: 7000, tcp_mux: true, run_id: "", last_error: "", connected_since: 0, active_conns: 0, total_conns: 0, proxies: [] });
      var fsts = fc.proxies.map(function (p) {
        return {name: p.name, local_ip: p.local_ip || "127.0.0.1", local_port: parseInt(p.local_port || "0", 10), remote_port: parseInt(p.remote_port || "0", 10), remote_addr: ":" + (p.remote_port || ""), state: "running", error: ""};
      });
      return reply({ ok: true, configured: true, state: "connected", config_error: "", server_addr: fsrv, server_port: parseInt(fcom.server_port || "7000", 10), tcp_mux: String(fcom.tcp_mux == null ? "1" : fcom.tcp_mux).toLowerCase() != "0", run_id: "preview-runid01", last_error: "", connected_since: 1766538000, active_conns: 1, total_conns: 12, proxies: fsts });
    }
    if (u.indexOf("/api/config") === 0) {
      var cid = new URLSearchParams(u.split("?")[1] || "").get("id");
      var cp = find(cid);
      if (!cp || !cp.cfg) return reply({ ok: false, error: "plugin has no editable config" });
      if (opts.method === "POST") {
        configs[cp.id] = String(opts.body || "");
        if ((cp.id === "wifi" || cp.id === "frpc") && fsFiles["plugins/" + cp.id + ".cfg"]) fsFiles["plugins/" + cp.id + ".cfg"].text = configs[cp.id];
        cp.has_update = true;
        return reply({ ok: true, id: cp.id, file: cp.cfg, size: configs[cp.id].length, has_update: true });
      }
      var cc = configs[cp.id] || "";
      return reply({ ok: true, id: cp.id, file: cp.cfg, path: cp.cfg_disk, size: cc.length, content: cc, has_update: cp.has_update });
    }
    if (u.indexOf("/api/files/usage") === 0) {
      var vp = fsNorm(new URLSearchParams(u.split("?")[1] || "").get("path") || "");
      if (!fsDirs[vp]) return fsErr(404, "directory not found");
      var vu = fsUsage(vp);
      return reply({ok: true, path: vp, entries: vu.entries, total: vu.total});
    }
    if (u.indexOf("/api/files/size") === 0) {
      var zp = fsNorm(new URLSearchParams(u.split("?")[1] || "").get("path") || "");
      if (!fsDirs[zp]) return fsErr(404, "directory not found");
      var zb = 0, zf = 0, zd = 0, zpfx = zp ? zp + "/" : "";
      Object.keys(fsFiles).forEach(function (f) {
        if (f.indexOf(zpfx) === 0) { var zx = fsFiles[f]; zb += zx.binary ? (zx.size || 0) : String(zx.text || "").length; zf++; }
      });
      Object.keys(fsDirs).forEach(function (d) { if (d && d !== zp && d.indexOf(zpfx) === 0) zd++; });
      return reply({ok: true, path: zp, size: zb, files: zf, dirs: zd});
    }
    if (u.indexOf("/api/files/op") === 0 && opts.method === "POST") {
      var opq = new URLSearchParams(opts.body || ""), opv = opq.get("op"), fp = fsNorm(opq.get("path") || "");
      if (!fp) return fsErr(400, "invalid path");
      if (opv === "mkdir") {
        if (fsDirs[fp] || fsFiles[fp]) return fsErr(409, "already exists");
        if (!fsDirs[fsParent(fp)]) return fsErr(400, "parent directory not found");
        fsDirs[fp] = true;
        return reply({ok: true});
      }
      if (opv === "delete") {
        if (!fsDirs[fp] && !fsFiles[fp]) return fsErr(404, "not found");
        fsRm(fp); return reply({ok: true});
      }
      if (opv === "rename") {
        var dst = fsNorm(opq.get("dst") || "");
        if (!dst || dst.indexOf("/") >= 0 || dst[0] === ".") return fsErr(400, "invalid new name");
        if (!fsDirs[fp] && !fsFiles[fp]) return fsErr(404, "not found");
        var np = fsParent(fp) ? fsParent(fp) + "/" + dst : dst;
        if (fsDirs[np] || fsFiles[np]) return fsErr(409, "target already exists");
        if (fsDirs[fp]) { fsDirs[np] = true; Object.keys(fsDirs).forEach(function (d) { if (d.indexOf(fp + "/") === 0) { fsDirs[np + d.slice(fp.length)] = true; delete fsDirs[d] } }); delete fsDirs[fp]; }
        else { fsFiles[np] = fsFiles[fp]; delete fsFiles[fp]; if (np === "plugins/wifi.cfg") configs.wifi = fsFiles[np].text || ""; if (np === "plugins/frpc.cfg") configs.frpc = fsFiles[np].text || ""; }
        return reply({ok: true, path: np});
      }
      return fsErr(400, "unknown op");
    }
    if (u.indexOf("/api/files") === 0) {
      var lp = fsNorm(new URLSearchParams(u.split("?")[1] || "").get("path") || "");
      if (!fsDirs[lp]) return fsErr(404, "directory not found");
      return reply({ok: true, root: "/mnt/userdata", path: lp, abs: "/mnt/userdata" + (lp ? "/" + lp : ""), parent: lp ? fsParent(lp) : null, entries: fsList(lp)});
    }
    if (u.indexOf("/api/file?") === 0 && opts.method === "POST") {
      var upq = new URLSearchParams(u.split("?")[1] || ""), up = fsNorm(upq.get("path") || "");
      if (!up) return fsErr(400, "invalid path");
      var upar = fsParent(up);
      if (!fsDirs[upar]) return fsErr(400, "parent directory not found");
      if ((fsDirs[up] || fsFiles[up]) && upq.get("overwrite") !== "1") return fsErr(409, "file already exists");
      if (fsDirs[up]) return fsErr(400, "cannot overwrite directory");
      return Promise.resolve(opts.body && opts.body.text ? opts.body.text() : String(opts.body || "")).then(function (body) {
        fsFiles[up] = {text: body};
        if (up === "plugins/wifi.cfg") { configs.wifi = body; var wp = find("wifi"); if (wp) wp.has_update = true; }
        if (up === "plugins/frpc.cfg") { configs.frpc = body; var fp2 = find("frpc"); if (fp2) fp2.has_update = true; }
        return reply({ok: true, path: up, size: body.length});
      });
    }
    if (u.indexOf("/api/file?") === 0) {
      var dp = fsNorm(new URLSearchParams(u.split("?")[1] || "").get("path") || "");
      var df = fsFiles[dp];
      if (!df) return fsErr(404, "file not found");
      var txt = df.binary ? "(binary file in offline preview)" : String(df.text || "");
      return Promise.resolve({ok: true, status: 200, text: function () { return Promise.resolve(txt); }});
    }
    if (u.indexOf("/api/health") === 0) return reply({ ok: true, service: "webd-offline-preview" });
    if (u.indexOf("/api/session") === 0) return reply({ ok: true, authenticated: true, default_password: false });
    if (u.indexOf("/api/login") === 0 && opts.method === "POST") return reply({ ok: true });
    if (u.indexOf("/api/logout") === 0 && opts.method === "POST") return reply({ ok: true });
    if (u.indexOf("/api/password") === 0 && opts.method === "POST") return reply({ ok: true });
    if (u.indexOf("/api/status") === 0) {
      var id = new URLSearchParams(u.split("?")[1] || "").get("id");
      var x = find(id);
      return reply(x ? { ok: true, plugin: x } : { ok: false, error: "plugin not found" });
    }
    if (u.indexOf("/api/log") === 0) {
      var q = new URLSearchParams(u.split("?")[1] || "");
      var pid2 = q.get("id"); var p2 = find(pid2);
      if (!p2) return reply({ ok: false, error: "plugin not found" });
      return reply({ ok: true, log: logs[p2.id] || "(离线预览：该插件暂无日志输出)\n" });
    }
    if (u.indexOf("/api/action") === 0 && opts.method === "POST") return action(opts.body);
    if (u.indexOf("/api/upload") === 0 && opts.method === "POST") {
      var old = find("demo");
      if (old) {
        old.version = String((parseInt(old.version, 10) || 1) + 1);
        old.has_update = true;
        return reply({ ok: true, id: "demo", version: old.version, files: 2, bytes: 2048, pending: true, loaded_version: String(parseInt(old.version, 10) - 1), plugins: plugins.length });
      }
      var item = plugin(["demo", "local", ++pid, "running", 0, true]);
      item.name = "示例插件"; item.version = "2"; item.mem_kb = 256; item.procs = 1;
      plugins.push(item);
      logs.demo = "demo installed from demo-2.xil (preview)\n";
      return reply({ ok: true, id: "demo", version: "2", files: 2, bytes: 2048, pending: false, plugins: plugins.length });
    }
    return Promise.resolve({ ok: false, status: 404, text: function () { return Promise.resolve(JSON.stringify({ ok: false, error: "unknown api" })); } });
  };
})();
"""


def main():
    html = open(os.path.join(WEB, "index.html"), encoding="utf-8").read()
    css = open(os.path.join(WEB, "style.css"), encoding="utf-8").read()
    js = open(os.path.join(WEB, "app.js"), encoding="utf-8").read()
    ui_path = os.path.join(ROOT, "src", "plugins", "wifi", "ui.html")
    ui = open(ui_path, encoding="utf-8").read()
    panel_path = os.path.join(ROOT, "src", "plugins", "wifi", "panel.js")
    panel = open(panel_path, encoding="utf-8").read()
    wifi_cfg_path = os.path.join(ROOT, "src", "plugins", "wifi", "default.cfg")
    pkg_path = os.path.join(ROOT, "release", "packages", "wifi.xil")
    pkg_size = os.path.getsize(pkg_path) if os.path.isfile(pkg_path) else 0
    web_pkg_path = os.path.join(ROOT, "release", "packages", "web.xil")
    web_pkg_size = os.path.getsize(web_pkg_path) if os.path.isfile(web_pkg_path) else 0
    frpc_ui_path = os.path.join(ROOT, "src", "plugins", "frpc", "ui.html")
    frpc_ui = open(frpc_ui_path, encoding="utf-8").read()
    frpc_panel_path = os.path.join(ROOT, "src", "plugins", "frpc", "panel.js")
    frpc_panel = open(frpc_panel_path, encoding="utf-8").read()
    frpc_pkg_path = os.path.join(ROOT, "release", "packages", "frpc.xil")
    frpc_pkg_size = os.path.getsize(frpc_pkg_path) if os.path.isfile(frpc_pkg_path) else 0
    frpc_bin_path = os.path.join(ROOT, "src", "plugins", "frpc", "frpc")
    frpc_bin_size = os.path.getsize(frpc_bin_path) if os.path.isfile(frpc_bin_path) else 0
    frpc_cfg_path = os.path.join(ROOT, "src", "plugins", "frpc", "default.cfg")
    frpc_cfg_size = os.path.getsize(frpc_cfg_path) if os.path.isfile(frpc_cfg_path) else 0
    frpc_run_path = os.path.join(ROOT, "src", "plugins", "frpc", "run.sh")
    frpc_run_size = os.path.getsize(frpc_run_path) if os.path.isfile(frpc_run_path) else 0
    # Offline preview: the plugin UI iframe reuses the parent mock fetch().
    mock_head = '<head>\n<script>window.fetch=parent.fetch.bind(parent);</script>'
    if "<head>" not in ui:
        raise SystemExit("WIFI ui.html missing <head>")
    ui = ui.replace("<head>", mock_head, 1)
    if "<head>" not in frpc_ui:
        raise SystemExit("FRPC ui.html missing <head>")
    frpc_ui = frpc_ui.replace("<head>", mock_head, 1)
    mock = (MOCK_JS
            .replace("__WIFI_UI_HTML__", json.dumps(ui, ensure_ascii=False).replace("</", "<\\/"))
            .replace("__WIFI_PANEL_JS__", json.dumps(panel, ensure_ascii=False).replace("</", "<\\/"))
            .replace("__WIFI_UI_SIZE__", str(os.path.getsize(ui_path)))
            .replace("__WIFI_PANEL_SIZE__", str(os.path.getsize(panel_path)))
            .replace("__WIFI_CFG_SIZE__", str(os.path.getsize(wifi_cfg_path)))
            .replace("__WIFI_PKG_SIZE__", str(pkg_size))
            .replace("__FRPC_UI_HTML__", json.dumps(frpc_ui, ensure_ascii=False).replace("</", "<\\/"))
            .replace("__FRPC_PANEL_JS__", json.dumps(frpc_panel, ensure_ascii=False).replace("</", "<\\/"))
            .replace("__FRPC_UI_SIZE__", str(os.path.getsize(frpc_ui_path)))
            .replace("__FRPC_PANEL_SIZE__", str(os.path.getsize(frpc_panel_path)))
            .replace("__FRPC_PKG_SIZE__", str(frpc_pkg_size))
            .replace("__FRPC_BIN_SIZE__", str(frpc_bin_size))
            .replace("__FRPC_CFG_SIZE__", str(frpc_cfg_size))
            .replace("__FRPC_RUN_SIZE__", str(frpc_run_size))
            .replace("__WEB_PKG_SIZE__", str(web_pkg_size)))
    html = html.replace("<title>Luminous · R1869Y 管理控制台</title>", "<title>Luminous · R1869Y 管理控制台（离线预览）</title>")
    html = html.replace('<meta charset="utf-8">', '<meta charset="utf-8"><meta http-equiv="Content-Security-Policy" content="connect-src \'none\'; form-action \'none\'">')
    if js.count('historyData=[]') != 1 or html.count('<script src="/app.js"></script>') != 1:
        raise SystemExit("Preview template is out of sync with web/")
    js = js.replace("location.host", "'10.11.11.1'")
    js = js.replace("'设备在线'", "'离线预览'")
    # Only the offline demo has a sample history on first paint.
    js = js.replace("historyData=[]", """historyData=Array.from({length:24},(_,i)=>[
      new Date(Date.now()-(24-i)*3000).toTimeString().slice(0,8),
      [7,8,7,13,10,9,5,28,18,14,16,9,10,7,8,14,17,9,12,9,6,14,10,9][i],
      [46,46,47,47,47,46,46,48,53,55,55,52,52,50,49,48,49,49,50,51,51,51,49,49][i]
    ])""")
    html = html.replace('<link rel="stylesheet" href="/style.css">', "<style>\n" + css + "</style>")
    html = html.replace('<script src="/app.js"></script>',
                        "<script>\n" + mock + "\n</script>\n<script>\n" + js + "\n</script>")
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(html)
    print("wrote %s: %d bytes" % (OUT, os.path.getsize(OUT)))
    for bad in ('src="http', "src='http", 'href="http', "href='http", "url(http"):
        if bad in html:
            raise SystemExit("external resource found: " + bad)


if __name__ == "__main__":
    main()
