# R1869Y 插件包格式（`.xil` / `XIL1869Y`）与插件开发规范

`.xil` 是本项目使用的包扩展名；由于其他项目也使用 `.xil`，R1869Y 的包在文件头魔数和清单中都显式标识系统：魔数 `XIL1869Y`，清单必须 `system=R1869Y`，否则设备直接拒绝。

每个插件在设备本地磁盘上由一个 `.xil` 包 + 同名 `.cfg` 配置文件组成（如 `/mnt/userdata/plugins/wifi.xil` + `wifi.cfg`）；插件 ID 与包文件名统一使用小写。USB 只保留 `rndis,adb`，不再挂载 U 盘 mass_storage，插件源全部为设备本地。启用时 `.xil` 解包并**内存解压**到 `/tmp/plugins/<id>/`，同名 `.cfg` 也快照到内存；之后磁盘 `.xil`/`.cfg` 的修改不影响运行中的版本，只标记“磁盘有更新”，由 Web（“保存并重载”/“重载到最新版”）或 `ctl reload` 重新读取最新版并重启（失败回滚）。

## 1. 文件格式（XIL1869Y v1）

```
+----------------------------+  0
| Header (128 bytes)         |
+----------------------------+  128
| Manifest (UTF-8)           |  manifest_size bytes
+----------------------------+  128 + manifest_size = payload_offset
| Stored payload             |  stored_payload_size bytes
+----------------------------+  文件末尾
```

### 1.1 文件头（128 字节，小端）

| 偏移 | 大小 | 字段 | 说明 |
|---|---|---|---|
| 0 | 8 | `magic` | ASCII `XIL1869Y` |
| 8 | 2 | `version` | 固定 `1` |
| 10 | 2 | `header_size` | 固定 `128` |
| 12 | 4 | `manifest_size` | 清单字节数，`1..16384` |
| 16 | 4 | `file_count` | 文件数 `1..64`，与清单 `file=` 行数一致 |
| 20 | 4 | `flags` | bit0=1 表示存储 payload 为 **raw DEFLATE**；bit1..31 必须为 0 |
| 24 | 8 | `payload_offset` | 必须等于 `128 + manifest_size` |
| 32 | 8 | `payload_size` | **解压后**所有文件大小之和（未压缩长度），≤2,097,152 |
| 40 | 32 | `manifest_sha256` | 清单字节 SHA-256 |
| 72 | 32 | `payload_sha256` | **未压缩** payload（文件按顺序拼接）的 SHA-256 |
| 104 | 8 | `stored_payload_size` | 文件中实际存储的 payload 字节数；`flags=0` 时必须为 0（此时等于 `payload_size`）；`flags bit0=1` 时必须 `1..2,097,152` |
| 112 | 16 | `reserved` | 必须全 0 |

- `flags=0`（未压缩）：文件总长度 = `128 + manifest_size + payload_size`。
- `flags bit0=1`（压缩）：文件总长度 = `128 + manifest_size + stored_payload_size`；`stored_payload_size` 为 raw DEFLATE（RFC1951，无 zlib/gzip 头）字节数；解压必须恰好得到 `payload_size` 字节并消耗全部 `stored_payload_size` 字节。
- 包文件总大小上限 2 MiB；解压后 payload 上限 2 MiB；清单最大 16 KiB；≤64 个文件；配置文件默认模板最大 128 KiB。

### 1.2 清单（Manifest）

UTF-8 文本，LF 换行，`key=value`；空行与 `#`/`;` 注释忽略；未知键忽略。

| 键 | 必填 | 说明 |
|---|---|---|
| `format` | 是 | 固定 `1` |
| `system` | 是 | 固定 `R1869Y`；缺少/不符即拒绝 |
| `id` | 是 | 插件 ID：`[A-Za-z0-9_-]{1,20}` |
| `name` | 否 | 显示名，≤23 字节，默认同 `id` |
| `version` | 否 | 版本字符串，≤31 字节，默认 `0`；**每次插件修改必须递增**（见第 4 节） |
| `entry` | 是 | 入口文件相对路径，必须在 `file=` 中且可执行（0755） |
| `autostart` | 否 | `1`（默认）或 `0/false/no/off`；可被设备持久化自动启动覆盖（`plugin-mgr.state`）覆盖 |
| `health_port` | 否 | 可选健康检查 TCP 端口 1..65535，0/缺省仅进程存活检查 |
| `cfg` | 否 | `1` 表示插件需要同名 `.cfg` 配置文件（默认 0） |
| `cfg_default` | 否 | 包内默认配置模板相对路径（需 `cfg=1` 且在 `file=` 中） |
| `file` | 是（1..64 行） | `file=<path>,<mode>,<size>,<sha256>` |

约束：`path` 相对、≤63 字节、≤4 段，禁止 `/` 开头、`\`、`,`、控制字符、`.`/`..` 路径段与 `PLUGIN.CFG`；`mode` 仅 `0644`/`0755`；`size` 之和必须等于文件头 `payload_size`；`sha256` 为 64 位小写十六进制；同一路径（大小写不敏感）不得重复。

示例：
```
format=1
system=R1869Y
id=ssh
name=ssh
version=2
entry=run.sh
autostart=1
health_port=0
cfg=1
cfg_default=default.cfg
file=default.cfg,0644,32,<sha256>
file=dropbear,0755,454440,<sha256>
file=run.sh,0755,133,<sha256>
```

## 2. 存放、加载与更新

### 2.1 存放

- **唯一存放位置（本地包）**：`/mnt/userdata/plugins/<名字>.xil` + 同名 `<名字>.cfg`（Web 上传固定 `<ID>.xil`，保留已有 `<ID>.cfg`；同一 ID 多包取版本较高/修改时间较新者）。
- **旧格式本地目录 `/mnt/userdata/srv/plugins/<ID>/PLUGIN.CFG` 兼容已移除**；`/mnt/userdata/srv/packages` 不再使用；`boot` 启动时清理空的遗留 `srv/plugins`。
- **不再有 U 盘插件源**：USB 复合设备仅 `rndis,adb`，`plugin-mgr` 已禁用 U 盘扫描，也不再向 FAT 写入 `.cfg`；旧的 U 盘模板/写入器代码仅作 legacy 保留。

### 2.2 启用/加载到内存

1. 校验头、清单 SHA-256、清单字段；若 `flags bit0=1` 用内置 `puff` 将 raw DEFLATE payload 解压到内存缓冲区，校验长度；校验整体与每个文件的 SHA-256（按文件元数据签名缓存，未变化不重复解压校验）。
2. 配置文件：`cfg=1` 或同名 `.cfg` 存在时：
   - 读取本地 `/mnt/userdata/plugins/<名字>.cfg`；缺失且 `cfg=1` 时自动创建默认 `<名字>.cfg`：优先复制包内 `cfg_default` 模板，否则写入 `# R1869Y plugin <ID> default configuration`。
   - 将 `.cfg` 快照到内存 `/tmp/plugins/<id>/<名字>.cfg`，运行进程只读快照；本地磁盘 `.cfg` 保留供 Web 读取/保存。
3. 解包到 `/tmp/plugins/<id>/`（tmpfs；旧版本轮换到 `/tmp/plugins/.old/<id>`），生成兼容 `PLUGIN.CFG`，并记录包内文件列表（供 Web 详情目录树显示，不含生成的 `PLUGIN.CFG` 与 cfg 快照）。
4. 启动进程环境（舞台仍为内存 tmpfs；每个插件有独立 cache/临时目录 `/mnt/userdata/cache/<id>`，配额 128 KiB；不设置 `PLUGIN_DATA`/`PLUGIN_DATA_USB`）：
   - `PLUGIN_DIR=/tmp/plugins/<id>`（stage 在 tmpfs，重启清空）；
   - `PLUGIN_CFG=/tmp/plugins/<ID>/<名字>.cfg`（cfg 快照）；
   - `PLUGIN_CFG_DISK=/mnt/userdata/plugins/<名字>.cfg`（本地包才有）；
   - `PLUGIN_CACHE`/`PLUGIN_TMPDIR`/`TMPDIR`/`TMP`/`TEMP`=`/mnt/userdata/cache/<id>`（启用/启动时创建；`plugin-mgr` 约每 1 秒检查目录递归总大小，超过 128 KiB 按 mtime 删除最旧文件直至 ≤128 KiB 并记日志；卸载/移除插件时删除 cache 目录）；
   - 运行内存不设固定 128 KiB 上限，按插件自身设计使用。
5. 启动后 5 秒试用（更新或设置 `health_port` 时）：期间退出或端口探测失败自动回滚旧暂存/旧包元数据并记录失败签名，不循环重试。
6. 磁盘后续变化（替换 `.xil`、修改/删除/新增 `.cfg`，包括通过 Web 保存 `.cfg`）只置 `has_update=true`，不替换内存版本；`has_update` 时 Web 显示“磁盘有更新”。

### 2.3 重载（重启到磁盘最新版）

- `plugin-mgr ctl reload <ID>` 或 Web `POST /api/action`（`action=reload&id=`）：重新解析磁盘最高优先级候选、解压/解包、快照新 cfg、重启并进入 5 秒试用；失败自动回滚旧版并保持 `has_update`。
- `restart` 只重启当前内存快照；`start` 使用当前内存快照；禁用后 `enable` 若 `has_update` 会自动先重载最新版。
- **自动启动覆盖（持久化）与启用联动**：`plugin-mgr ctl autostart <ID> 0|1` 或 Web `POST /api/action`（`action=autostart&id=<ID>&value=0|1`）设置每插件自动启动覆盖；状态文件 `/mnt/userdata/srv/plugin-mgr.state` 格式为 `id=enabled` 或 `id=enabled:autostart`（兼容旧 `id=enabled`，禁用记录旧格式自动归一化为自动启动关闭），覆盖值优先于 `.xil` 清单 `autostart`。**开启自动启动会同时启用并立即启动插件（即使此前已禁用/停止）；手动启用 `enable` 也会立即启动插件（即使自动启动关闭）；禁用 `disable` 会停止插件并同时关闭自动启动；关闭自动启动不会停止当前运行实例，执行开机/异常退出不自动拉起。** 可随时手动 `start`/`stop`。
- **Web 配置管理**：`GET /api/config?id=` 调用 `plugin-mgr ctl GETCFG <id>` 读取本地 `<id>.cfg`（返回 `content`/`size`/`file`/`path`/`has_update`）；`POST /api/config?id=` 将原始 cfg 文本（≤8 KiB）写入 `/mnt/userdata/plugins/.cfg.incoming.tmp`，再调用 `ctl SETCFG <id>` 原子替换本地 `<id>.cfg`，保存只置 `has_update=true`；随后 `POST /api/action action=reload&id=` 使新配置生效。`GETCFG/SETCFG` 只对本地包且 `cfg=1` 的插件开放。插件包根目录含 `ui.html` 时，面板自动显示“插件设置”并加载插件自带界面：`webd` 通过通用反向代理 `/api/plugin/<id>/...` 连接插件在 `/tmp/run/plugin-<id>.sock` 的本地 HTTP 服务（读取 `/ui.html` 与插件 API）；面板前端不含插件专属逻辑。
- **Web 上传**：`POST /api/upload` 原始 `.xil`（≤2 MiB）流式写 `/mnt/userdata/plugins/.incoming.tmp`，`ctl install` 完整校验（含解压校验）后原子写 `<ID>.xil` 并扫描；未加载→直接启用 `pending=false`；已加载→返回 `pending=true` 与当前 `loaded_version`，等待用户重载。
- **卸载**：`ctl uninstall <ID>` 删除本地 `/mnt/userdata/plugins/<ID>.xil` + 同名 `.cfg`，并删除 `/mnt/userdata/cache/<ID>`；插件运行内存/暂存不保留。

## 3. 插件缓存与临时目录（cache 128 KiB 配额 + 可按需使用内存）

- 每个插件有独立临时/缓存目录 `/mnt/userdata/cache/<id>`（`/cache/<id>` 同路径），通过 `TMPDIR`/`PLUGIN_CACHE`/`PLUGIN_TMPDIR` 暴露；目录在启用/启动时自动创建（用户手动删除后重启插件会重建），卸载/移除插件时自动删除。
- 配额 **128 KiB/插件**：`plugin-mgr` 约每 1 秒递归统计 cache 目录，超过 128 KiB 时按 mtime 从旧到新删除普通文件，直到总量 ≤128 KiB，并写日志 `plugin <id>: cache quota 128 KiB exceeded (...)`；不递归跟踪符号链接，不统计目录本身；这是软性强制清理（瞬间超限仍可能短暂存在，插件应主动控制体积）。
- 运行内存：插件可按自身设计使用内存（例如 SSH/ADB/Web 当前 RSS 均超过 128 KiB），128 KiB 限制仅针对 cache 目录占用，不是内存硬上限；纯内存临时文件仍可用 `/tmp` tmpfs 或 `$PLUGIN_DIR`，重启不保留。
- U 盘 mass_storage 已取消，设备端 FAT 写入器（`fatw_*`）不再参与插件加载/配置写回，仅保留 `fatw rootwrite` 调试命令与兼容代码。
- 插件标准输出/错误日志由 plugin-mgr 管理在 `/tmp/log/plugin-<ID>.log`（Web 日志面板查看），位于内存，重启清空。

## 4. 插件开发规范

1. 源码目录包含运行文件与 `PLUGIN.CFG`（`name/version/entry/autostart/health_port`，可选 `cfg`/`cfg_default`/`sha256=`）；目录名与插件 ID 使用小写（`src/plugins/wifi`、`src/plugins/web`、`src/plugins/ssh`、`src/plugins/adb`；可选独立插件 `src/plugins/frpc`）。
2. **版本规则（强制）**：
   - **插件版本不允许一直保持 `v1`；每次修改插件都必须提升版本号**。修改范围包括但不限于：C/脚本源码、`run.sh`、`panel.js`、`ui.html`、`default.cfg`、清单、内置二进制/依赖库。
   - 推荐使用递增整数（`1 → 2 → 3 → …`，对应面板显示 `v2`/`v3`），也可用语义化版本字符串（如 `1.1`/`1.2`，manifest 支持 ≤31 字节字符串）；**必须保证新版本号严格大于旧版本**。
   - 版本号写在 `src/plugins/<id>/PLUGIN.CFG` 的 `version=`，由 `tools/build/make_plugin_packages.py` 写入 `.xil` manifest；修改插件的同一次提交/构建必须同步提升版本并重新打包、重建镜像，不允许“改了内容但版本没变”。
   - 只有内容完全未变化的重新构建/重打包才可沿用原版本。当前默认插件版本：`wifi v4`、`web v9`、`adb v2`、`ssh v1`；可选独立插件 `frpc v1`（不在默认固件内）。
   - **新插件默认不进入默认固件**：除非用户明确要求，否则新开发插件只作为独立 `.xil` 发布在 `release/packages/`，不得修改 `make_userdata_jffs2.py` 的 `PLUGIN_IDS`、rootfs 或整片镜像把新插件写入默认固件；默认固件保持仅预置 `wifi/web/ssh/adb` 四个默认插件（如当前可选 `frpc.xil`）。
   - 同一 ID 的新包版本/内容变化会更新包 SHA-256，替换后 `plugin-mgr` 显示 `has_update`，等待重载生效。
3. `entry` 必须为可执行入口（建议 `run.sh`）；用 `D=$(dirname "$0")` 或 `$PLUGIN_DIR` 定位包内文件。
4. 需要配置时清单写 `cfg=1`，可选把默认模板打进包并写 `cfg_default=default.cfg`；运行时只读 `$PLUGIN_CFG`（快照），不要直接依赖磁盘 `.cfg`；Web 通过 `GETCFG/SETCFG` 编辑本地 `.cfg` 并让用户重载；必须容忍只有注释头的默认配置（如 `wifi` 的 251 B `default.cfg`，含静态 IP/冲突回退注释示例）。若插件自带设置界面，在包根放 `ui.html` 并由插件进程在 `/tmp/run/plugin-<id>.sock` 提供 HTTP 服务（`GET /ui.html` 与插件 API）；面板会自动显示“插件设置”，界面通过 `/api/config?id=<id>`、`/api/action` 与 `/api/plugin/<id>/...` 完成配置/扫描等交互，新增插件界面无需修改面板服务（当前 `wifi` 即此模式：`ui.html` + `wifi-manage` 内置服务提供 `/api/scan` 与 `/api/status`（可选 `frpc` 同样用 `ui.html` + 内置服务提供 `/api/status`，配置为 INI 风格 TCP 映射表单）；`wifi.cfg` 支持 `ssid/password/key_mgmt/hidden/ip_mode/ip/netmask/gateway/dns/conflict_fallback`，`ip_mode=static` 时连接后 ARP 探测静态 IP 冲突，`conflict_fallback=1`（默认）冲突则本次运行回退 DHCP）。
5. 若插件需要在 Web 面板任意位置展示信息（如顶部状态图标/悬浮卡片），在包根放 `panel.js`：面板发现运行中的本地插件包含该文件后经 `GET /api/panel/<id>.js`（webd 直接读取暂存的 `/tmp/plugins/<id>/panel.js`，≤64 KiB）加载，并以 `api` 参数执行（脚本顶层写 `(function(api){...})(api)`）。通用 API：`api.id`、`api.url(path)`（访问自身 `/api/plugin/<id>/...`）、`api.mount(target, node|html, {mode})`（`target` 为命名槽位 `header-left|header-right|plugins-bar|files-bar|page-top|page-bottom|footer` 或任意 CSS 选择器；`mode` 为 `append|prepend|before|after|replace`）、`api.style(css)`、`api.on('plugins'|'view'|'connection'|'system', fn)`、`api.openSettings(id)`、`api.toast(msg,bad)`、`api.onCleanup(fn)`；也可返回清理函数。插件停止/重载/卸载时面板自动移除其挂载节点、样式、事件并调用清理函数。插件之间彼此独立，面板不内置任何插件专属 UI；当前 `wifi` 的 `panel.js` 即用 `header-right` 图标 + 悬浮详情卡片（SSID/IP/地址来源/MAC 地址/网关/信号/信道/BSSID/实时速率/累计流量，点击打开设置；鼠标可移入浮层驻留）。
6. 插件临时/缓存文件优先写 `$TMPDIR`（即 `$PLUGIN_CACHE`=`/mnt/userdata/cache/<id>`），单插件总量应 ≤128 KiB（超限会被 plugin-mgr 删最旧文件）；运行时 pid/socket 等短生命周期文件可放 `/tmp` 或 `/tmp/run`（重启清空）；不要依赖重启后保留内存文件。当前 SSH 的 `dropbear.pid` 使用 `/tmp/run/dropbear.pid`，WiFi 读取快照 `/tmp/plugins/wifi/wifi.cfg` 并生成 `/tmp/wifi/wpa_supplicant.conf`。
7. 用 `tools/xil_pack.py` 打包（默认压缩），`tools/build/make_plugin_packages.py` 统一产出 `release/packages/*.xil` 与 `checksums.txt`；用设备 `plugin-mgr pkg verify|unpack <file.xil>` 离线自检。面板与插件 API 之间只通过通用代理 `/api/plugin/<id>/...`、通用配置接口 `/api/config`、通用扩展接口 `/api/panel/<id>.js` 协作，禁止把插件专属逻辑写进面板。

## 5. PC 工具与设备命令

```powershell
python tools\xil_pack.py pack src\plugins\ssh -o ssh.xil
python tools\xil_pack.py pack .\myplugin --cfg --cfg-default default.cfg --version 2 -o myplugin.xil
python tools\xil_pack.py pack .\myplugin --no-compress -o myplugin-raw.xil
python tools\xil_pack.py verify|inspect|unpack|list ...
```

ADB 包内 `LIB/libnvram.so` 为 `src/adb_libnvram_stub.c` 编译的内存版属性桩（2,156 B），不依赖缺失的原厂 NV 服务，避免 vendor `adbd` 启动阻塞导致 `offline`。

插件 ID 与包文件名统一小写（`web.xil` / `ssh.xil` / `adb.xil` / `wifi.xil` / 可选 `frpc.xil`）；ID 匹配与状态查询不区分大小写。

`tools/build/make_plugin_packages.py` 生成 `release/packages/{wifi,ssh,adb,web}.xil` + `frpc.xil`（可选独立）+ `checksums.txt`（当前版本：wifi **v4** **490,265** / ssh **v1** 240,653 / adb **v2** **52,029** / web **v9** **53,264** B（MD5 `5702b7a68e54294e3aacbfedb16bd0b6`），均压缩；可选 `frpc` **v1** **72,958** B，MD5 `eab421f98e9a431643d43349479d5e08`，内含 `frpc` 112,668 B、`ui.html` 14,529 B、`panel.js` 7,518 B、`default.cfg` 401 B、`run.sh` 71 B，仅 TCP 代理/默认 frps 明文 + TCPMux，不纳入默认固件；`wifi` 包内含 `default.cfg` 251 B、`panel.js` 9,775 B、`ui.html` 20,161 B 与 `wifi-manage` 98,568 B（扫描/状态 API/log + 流量计数 + 本机 MAC + 静态 IPv4/ARP 冲突探测/冲突回退 DHCP），清单 `cfg=1`/`cfg_default=default.cfg`；`adb` 包 `run.sh` 为日志包装脚本 883 B；`web` 包内含 `webd` 96,824 B 与 `run.sh`，其中 webd 提供配置/文件管理/文件夹大小/目录占用、自动启动切换 action、`/api/panel/<id>.js` 与通用插件 UI 代理 API）。

`release/v10` 整片镜像的 userdata 由 `tools/build/make_userdata_jffs2.py` 生成预置 JFFS2，默认只包含 `adb.xil`、`ssh.xil`、`web.xil`、`wifi.xil` 与 `wifi.cfg`，整片刷写后四个默认插件自动加载（`frpc.xil` 不包含在默认固件/userdata/整片镜像中，需另行上传安装）；首次启动仍由 rootfs 播种 `/mnt/userdata/srv/web` 页面与 `web.xil`。

```sh
/usr/sbin/plugin-mgr ctl list
/usr/sbin/plugin-mgr ctl install /tmp/ssh.xil
/usr/sbin/plugin-mgr ctl reload ssh
/usr/sbin/plugin-mgr ctl scan
/usr/sbin/plugin-mgr ctl uninstall ssh
/usr/sbin/plugin-mgr pkg verify /tmp/ssh.xil
/usr/sbin/plugin-mgr pkg unpack /tmp/ssh.xil /tmp/ssh-out
/usr/sbin/plugin-mgr fatw rootwrite IMG NAME LOCALFILE   # legacy 调试，不参与插件加载
```

Web 控制台：`http://10.11.11.1/`（端口 80）；插件列表操作列齿轮“插件设置”（本地包且含 `ui.html` 或 `cfg=1`）或详情 → “插件设置”：带 `ui.html` 的插件（当前为 wifi）动态加载插件自带界面（面板经 `/api/plugin/<id>/...` 代理到 `/tmp/run/plugin-<id>.sock`；WiFi 界面提供 SSID/密码/加密方式/隐藏 SSID、IP 获取方式（DHCP/静态 IP）、静态 IP 地址/子网掩码/默认网关/DNS、冲突时自动改用 DHCP 选项与“搜索附近 WiFi”扫描选 SSID、当前连接状态与本机 MAC 提示）；根目录 `panel.js` 提供通用界面扩展（见第 4 条），WiFi 插件在右上角显示状态图标，悬浮显示连接信息、地址来源、MAC 地址与实时/累计流量，点击打开设置。其他 `cfg=1` 插件读取/保存 `/mnt/userdata/plugins/<id>.cfg` 文本，支持保存与保存并重载；顶部“文件管理”选单根 `/mnt/userdata`、默认进入 `/mnt/userdata/plugins`，可浏览 `cache`/`etc_rw`/`plugins`/`srv`/`var`，支持上传（≤2 MiB）/下载/新建文件夹/重命名/递归删除/文本编辑（≤64 KiB），顶部两条图（整分区使用率 + 当前目录占用组合，悬停高亮固定浮层且不改布局），文件夹行可点计算器递归统计大小；后端通过 `/api/files`、`/api/file`、`/api/files/op`、`/api/files/size`、`/api/files/usage` 限制范围并防路径穿越。
