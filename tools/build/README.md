# 构建说明（tools/build）

本目录是 v10 固件的可复现构建脚本。项目采用精简分层布局（产物统一在 `release/`，备份/保留记录统一在 `backup/`）：

```
R1869Y/
├─ backup/             原厂备份与保留记录（只读；recovery-p2/、stock-uboot-re/）
├─ src/                全部源码
│  ├─ *.c / puff.h     固件 C 源码（init_v3.c / plugin-mgr.c / webd.c / ...）
│  ├─ web/             Web 控制台前端源码
│  ├─ plugins/         插件源码（wifi/ web/ ssh/ adb/，小写 ID）
│  └─ recovery/        恢复平台（Web Failsafe）源码快照
├─ resources/          构建输入与第三方资源（vendor/prebuilt/inputs/overlay/sqfs-ng）
├─ tools/              build/（本目录）与 flash/ 刷机工具、xil_pack.py
├─ release/            全部发布产物（packages/*.xil + v10 镜像与 checksums.txt）
├─ docs/               文档与报告
└─ build/              构建中间产物（已 gitignore：out/、work/，重新生成）
```

`backup/` 和 `firmware/` 不会被脚本修改；所有脚本输出写入 `build/`，确认后再复制 `build/out/v10/*` 到 `release/v10/`。

## 脚本与资源

- `pack_web.py`：把 `src/web/` 源文件压缩为 `resources/prebuilt/plugin-web.zip`（ZIP 注释带源码 SHA-256 指纹）。需要 Python `minify-html` + Node/Terser；`--terser` 指定 Terser CLI 路径。
- `make_plugin_packages.py`：把 `src/plugins/{wifi,ssh,adb,frpc}/` 与 `src/plugins/web/ + resources/prebuilt/webd` 打包到 `release/packages/{wifi,ssh,adb,frpc,web}.xil` 和 `checksums.txt`（默认 raw DEFLATE；`frpc.xil` 为可选独立插件，不进入默认固件）。**版本号读取各插件 `PLUGIN.CFG` 的 `version=`**，插件每次修改必须递增（见 [docs/XIL-PACKAGE-FORMAT.md](../../docs/XIL-PACKAGE-FORMAT.md) 第 4 节）。
- `make_rootfs_v3.py`：构建干净 SquashFS rootfs（`build/out/mtd4_rootfs_clean_576k.bin`，576K/18 块 = 589,824 B；当前 SquashFS bytes_used 577,536 B / 564.0 KiB）。从 `src/` 编译（设置 `ZIG` 时）或使用 `resources/prebuilt/` 的 `init_v3`/`plugin-mgr`/`webd`/`frpc`；从 `resources/overlay/` 写入启动脚本；从 `resources/vendor/` 写入原厂 busybox/固件/库；从 `src/web/`（经 `resources/prebuilt/plugin-web.zip`）写入 `/usr/share/web`；从 `src/plugins/web/ + webd` 打包 `/usr/share/packages/web.xil` 种子。
- `build_v10_images.py`：生成 v10 最终布局（mtd4 rootfs 576K/18 块 @0x408000、mtd5 userdata 3488K/109 块 @0x498000，6 个分区连续占满 8MiB）。基准输入在 `resources/inputs/v9_base/`（mtd0 v9 表与原始 0x5A 版、mtd1/mtd2/mtd3）；修补 mtd0 表的 rootfs 条目 0x0A0000→0x090000、userdata 条目 0x4A8000/0x358000→0x498000/0x368000；调用 `make_userdata_jffs2.py` 生成预置 4 个默认插件包 + `wifi.cfg` 的 userdata 默认 JFFS2（**不包含可选新插件 frpc；未明确要求的新插件不得写入默认固件**）。输出 `release/v10/`（rootfs 中间文件在 `build/out/`）。
- `make_userdata_jffs2.py`：构建默认 userdata JFFS2 镜像（`mtd5_userdata_default_3488k.bin`，3,571,712 B；输入 `release/packages/*.xil` + `src/plugins/wifi/default.cfg`；自校验节点/数据/名字 CRC 与文件重建）。
- `preview_web.py`：生成 [Web 控制台离线预览](../../docs/plugin-web-preview.html)（`10.11.11.1`、端口 80、mock 5 个本地插件（4 个默认 + 可选 frpc 示例）/包目录树/上传/重载/插件配置 GET+POST/文件管理/文件夹大小/目录占用/双环图/插件扩展/闪存分区表，无外链）。
- `build_plugins_v3.py`：兼容用的旧版插件 staging 生成器（输出 `build/out/plugins/`，不是发布路径；正式打包用 `make_plugin_packages.py`）。
- `gen_hostkey.py` / `jffs2_scan.py` / `pack_recovery.py`：辅助脚本。
- `resources/`：`vendor/` 原厂 busybox/uClibc/AIC 固件/库；`prebuilt/` 预编译二进制（`init_v3`、`plugin-mgr` 108,216 B MD5 `4df281664ad6cbea7a63c92195578166`、`webd` 96,824 B MD5 `65c6713295291f84b65a3da4cebf1bb9`、`plugin-web.zip` 29,133 B MD5 `8a63c2c68bfe9d9a1462a5070a1d5bd1`、`wifi-manage-v3` 98,568 B MD5 `f9ecd1df0b492d5f1677a067c8bb3cff`、`frpc` 112,668 B MD5 `18fb046e92fde276c801776b3daa05ed`、dropbear/hostkey 等）；`inputs/v9_base/` 重建基准；`overlay/` rootfs 覆盖文件；`sqfs-ng/` gensquashfs/rdsquashfs。
- `src/`：`init_v3.c`、`plugin-mgr.c`、`webd.c`（含 `GET /api/panel/<id>.js`）、`puff.c/puff.h`、`wifi-manage-v3.c`、`adb_libnvram_stub.c`、`swapon.c`、`mtdflash.c`；`src/frpc/` 为可选 FRPC 插件的 C 源码（`frpc.c`/`frpc_crypto.c`/`frpc_yamux.c`/`frpc.h`）。
- `src/web/`：新版深色“插件控制台”源文件（`index.html` / `style.css` / `app.js`）：插件管理/系统监控/文件管理三页、通用页面槽位与 `panel.js` 扩展加载器、动态插件设置（`ui.html` iframe srcdoc，高度 `min(66vh,500px)`）、文件管理、双环图与闪存分区表等。
- `src/plugins/`：`wifi/`（`PLUGIN.CFG`、`run.sh`、`default.cfg`、`panel.js`、`ui.html`、`wifi-manage`、`wpa_supplicant`、`LIB/`）；`web/`（`PLUGIN.CFG` health_port=80、`run.sh`）；`ssh/`（dropbear 与 hostkey、`run.sh`）；`adb/`（`adbd`、`LIB/` 内存版 `libnvram.so`、`run.sh` 日志包装器）；`frpc/`（可选独立插件：`PLUGIN.CFG`、`run.sh`、`default.cfg`、`ui.html`、`panel.js`、`frpc`；不纳入默认固件）。
- `src/recovery/`：恢复平台 U-Boot 改动源码快照与构建说明（当前 P2 默认：`common/mini_malloc.c`、`common/silent_console.c` 等；默认恢复平台 `tools/flash/u-boot-diag.bin` 117,608 B，MD5 `fb153c6692bbaf03e48c48d8971d0289`；记录在 `backup/recovery-p2/`）。

## 环境要求

- Python 3（`tools/xil_pack.py` 仅标准库）
- Windows 下用 `C:\Program Files\Git\usr\bin\openssl.exe` 或环境变量 `OPENSSL`
- 重编 C：设置 `ZIG` 指向 `zig.exe`（`-target arm-linux-musleabi`）；不设则使用 `resources/prebuilt/`
- 重新打包 UI：`minify-html==0.18.1` + Terser（`node` 可用）

## 插件版本与包规范

- **版本规则（强制）**：插件版本不得长期停留在 `v1`；每次修改插件（源码/脚本/界面/配置模板/清单/二进制）都必须在 `src/plugins/<id>/PLUGIN.CFG` 提升 `version=`，并重新打包与重建镜像；详见 [docs/XIL-PACKAGE-FORMAT.md](../../docs/XIL-PACKAGE-FORMAT.md) 第 4 节。当前默认版本：`wifi v4`、`web v8`、`adb v2`、`ssh v1`；可选独立插件 `frpc v1`（不在默认固件）。
- 格式：128 字节头（`XIL1869Y`、flags bit0=raw DEFLATE、未压缩/存储 payload 大小、双 SHA-256）+ UTF-8 清单（`system=R1869Y`、`cfg=1`/`cfg_default=...`）+ payload；详见 [docs/XIL-PACKAGE-FORMAT.md](../../docs/XIL-PACKAGE-FORMAT.md)。
- 存放：仅本地 `/mnt/userdata/plugins/<名字>.xil` + 同名 `.cfg`；旧本地目录 `/mnt/userdata/srv/plugins/<ID>/` 与 `/mnt/userdata/srv/packages` 已移除；**已取消 U 盘 mass_storage**，`plugin-mgr` 不再扫描 U 盘。
- 加载：解包到 `/tmp/plugins/<ID>/` 并快照 `.cfg`；设置 `PLUGIN_DIR`/`PLUGIN_CFG`/`PLUGIN_CFG_DISK`、`PLUGIN_CACHE`/`PLUGIN_TMPDIR`/`TMPDIR`/`TMP`/`TEMP`=`/mnt/userdata/cache/<ID>`；`cfg=1` 缺失时自动生成默认 `.cfg` 写入 `/mnt/userdata/plugins/<名字>.cfg`；每插件 cache 配额 128 KiB，约每 1 秒检查，超限按 mtime 删最旧文件，卸载/移除时删除 cache 目录。
- 配置与更新：Web `GET/POST /api/config?id=` 或 `ctl GETCFG/SETCFG` 读写 `/mnt/userdata/plugins/<id>.cfg`（≤8 KiB），保存只置 `has_update`；`ctl reload <ID>` 或 Web 重载/保存并重载才重新加载并重启（5 秒试用/健康检查失败回滚）；Web 上传已运行插件返回 `pending=true`。
- 插件设置/扩展：包内 `ui.html` → 面板显示“插件设置”并加载自带界面（`/api/plugin/<id>/...` 代理到 `/tmp/run/plugin-<id>.sock`）；根目录 `panel.js` → 面板经 `/api/panel/<id>.js` 读取暂存脚本并传入通用 API（`api.mount` 挂载槽位/任意 CSS 选择器、`api.style`、`api.on`、`api.openSettings`、`api.onCleanup`；插件停止/重载/移除自动清理）。面板不包含插件专属逻辑。
- WiFi 插件：`wifi-manage` 启动时对 `/dev/wifi_device` 执行 `ioctl(fd, 1UL, 0)` 创建 `wlan0`/`wlan0-vxd`；清单 `cfg=1`/`cfg_default=default.cfg`；配置有效时启动 `wpa_supplicant -Dnl80211`；默认 `ip_mode=dhcp` 启动 `udhcpc`，`ip_mode=static` 首次关联后用 AF_PACKET ARP Probe 探测静态 IP 冲突，无冲突配置静态 IP/掩码/网关/DNS，冲突且 `conflict_fallback=1`（默认）本次运行回退 DHCP，`conflict_fallback=0` 强制静态；未配置时以无 network 的扫描配置保持 `wpa_supplicant` 运行供扫描；内置 UNIX socket 服务提供 `ui.html`、`/api/scan`（ATTACH 等待扫描完成、双遍合并、90 秒缓存）与 `/api/status`（wpa STATUS/SIGNAL_POLL、接口 IP/掩码/网关、进程状态、`/proc/net/dev` 的 `rx_bytes/tx_bytes/rx_packets/tx_packets`、`ip_mode/ip_source/static_*/conflict_fallback/static_conflict/static_fallback_active/mac`），`panel.js` 以 2.5 秒轮询在右上角显示图标并在悬浮卡片展示连接信息、地址来源、MAC 地址与实时/累计流量；WiFi 日志合并到 `/tmp/log/plugin-wifi.log`。
- FRPC 插件（可选，不纳入默认固件）：C 轻量实现（`src/frpc/`），兼容 frp v0.61–v0.72 默认 wire protocol v1；仅 TCP 代理（最多 8 映射），支持 `tcp_mux=1/0`（内置极小 yamux 客户端）、控制通道 AES-128-CFB、自动重连、`frpc --check`；明文传输（不支持 TLS/use_encryption/use_compression/UDP/HTTP/HTTPS/STCP，frps 需保持 `transport.tls.force=false` 且 `tcp_mux` 一致）；`ui.html` Web 表单 + `panel.js` 状态图标/悬浮卡片 + `/api/status`；包 `release/packages/frpc.xil` 72,958 B MD5 `eab421f9…`。
- ADB 插件：`run.sh` 包装 `adbd` 并记录启动/`/dev/android_adb`/USB gadget 状态/停止到 `/tmp/log/plugin-adb.log`，`/tmp/adb.log` 软链到该日志；`LIB/libnvram.so` 为 `src/adb_libnvram_stub.c` 编译的内存版属性桩（2,156 B）。

## 插件控制台与 WEB 端口

- 设备地址 `http://10.11.11.1/`（webd 默认 `-p 80`；`src/plugins/web/run.sh` 传 `-p 80`，`health_port=80`）；PC RNDIS 静态 `10.11.11.100/24`。
- 网页资源打包：`python .\tools\build\pack_web.py --terser <terser bin>`，随后 `python .\tools\build\preview_web.py`。当前 `resources/prebuilt/plugin-web.zip` 为 29,133 B（MD5 `8a63c2c68bfe9d9a1462a5070a1d5bd1`），解压共 78,749 B（app.js 50,359 B `900333aa…`、index.html 6,519 B `1cb32a33…`、style.css 21,871 B `8455551f…`）。
- 更新现有设备：解压 `plugin-web.zip` 三文件到 `/mnt/userdata/srv/web/`；`web` 插件使用 `/mnt/userdata/plugins/web.xil`（替换后 `plugin-mgr ctl reload web`）。

## 构建命令（v10）

```powershell
cd C:\Users\Luminous\Desktop\R1869Y
$env:PYTHONPATH="<pydeps>"   # 提供 minify_html
python .\tools\build\pack_web.py --terser <terser bin>
python .\tools\build\make_plugin_packages.py
python .\tools\build\make_rootfs_v3.py        # 设置 ZIG 会重编 init_v3/plugin-mgr/webd
python .\tools\build\build_v10_images.py
python .\tools\build\preview_web.py
# 可选独立插件 frpc（不进入默认固件；需设置 ZIG）：
& $env:ZIG cc -target arm-linux-musleabi -mcpu=generic+v7a -Os -static -s -pthread -o .\resources\prebuilt\frpc .\src\frpc\frpc.c .\src\frpc\frpc_crypto.c .\src\frpc\frpc_yamux.c
Copy-Item .\resources\prebuilt\frpc .\src\plugins\frpc\frpc -Force
# 核对后手工复制 build\out\v10\* 到 release\v10\
```

输出（`release/v10/`，`make_rootfs_v3.py` 中间文件在 `build/out/mtd4_rootfs_clean_576k.bin`）：
- `mtd0_v10_table.bin`（0x58 USB 启动窗口 + rootfs 576K + userdata 0x498000/3488K，MD5 `c3df06b2beea016dbe16bb054c52b9c4`）
- `mtd0_v10_table_orig.bin`（恢复文件 0x5A 版，MD5 `56dccfb257e8c2dbaa1c8e0f5c646f2c`）
- `mtd1_nvrofs_squashfs_32k.bin`（`afbe59981c2c9e075695c0f8d27837b3`）
- `mtd2_uboot_stock_160k.bin`（`8edf4b305ae84497e3011dc47b4bf257`）
- `mtd3_imagefs_merged_3904k.bin`（`b338e268ddb75f8999dcabf4483a8056`）
- `mtd4_rootfs_clean_576k.bin`（576K / 18 块 / 589,824 B；SquashFS 577,536 B / 564.0 KiB / 97.9%；当前 MD5 `7533dd6b8ec191b4e90e8b40a252e5a3`）
- `mtd5_userdata_default_3488k.bin`（3488K / 109 块 / 3,571,712 B；JFFS2 预置 4 个默认插件包（web v8）+ `wifi.cfg`；当前 MD5 `0949238edaf6b1e8fb963dc23ac171da`）
- `flash_v10_full_8MiB.bin`（当前 MD5 `36371b104b2b80d663f5cc6d225a5e48`，mtd4 576K @0x408000 + mtd5 3488K/109 块 @0x498000 连续占满 8MiB）、`checksums.txt`

`make_rootfs_v3.py` 每次运行会改变 `/etc/shadow` salt 从而改变 rootfs md5（默认密码 `r1869y`）；当前发布副本在 `release/v10/`。

## 分区布局（v10 最终布局：6 个分区连续占满 8MiB）

| MTD | 名称 | 起始 | 大小 | 块数 |
|---|---|---|---:|---:|
| mtd0 | zloader | 0x000000 | 32K | 1 |
| mtd1 | nvrofs | 0x008000 | 32K | 1 |
| mtd2 | uboot | 0x010000 | 160K | 5 |
| mtd3 | imagefs | 0x038000 | 3904K | 122 |
| mtd4 | rootfs | 0x408000 | 576K | 18 |
| mtd5 | userdata | 0x498000 | 3488K | 109 |

`resources/overlay/etc/udhcpd.conf`：网段 `10.11.11.0/24`，池 `10.11.11.100~200`，不提供 router/DNS。恢复平台 `/flash_chunk` 有 mode/地址/长度幂等缓存，连续刷同尺寸 rootfs 需使用 `tools/flash/flash_rootfs_chunk.py`。

- Web 认证与热重载：`webd` 使用自包含 SHA-256 + 加盐密码文件 `/mnt/userdata/srv/.web.auth` + 12 小时无状态 Cookie（`/api/session`/`/api/login`/`/api/logout`/`/api/password`）；`web` 的 reload/restart 先回响应再延迟 350ms 触发插件重载，前端遮罩轮询 `/api/health` 并自动刷新。
- 插件内存优先读 `/proc/<pid>/smaps` 的 PSS（回退 RSS），`/api/list` 含 `mem_mode` 字段。
- `resources/overlay/etc/init.d/boot` 用 `/mnt/userdata/srv/.web_seeded` 存储 rootfs Web 种子 MD5，仅刷 rootfs 时自动更新 `srv/web` 与 `web.xil` 而保留其他 userdata。
