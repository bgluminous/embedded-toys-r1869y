# 构建说明（tools/build）

本目录用于从原厂备份 `backup/`、`inputs/v9_base/` 基准输入与源码重建 v10 镜像。**不会修改 `backup/` 和 `firmware/`**，输出统一写到 `tools/build/out/`（仅 `out/recovery-p2/` 与 `out/stock-uboot-re/` 记录随项目保留）。

## 目录

- `make_rootfs_v3.py`：构建干净 SquashFS rootfs（`out/mtd4_rootfs_clean_576k.bin`，576K/18 块 = 589,824 B；当前 SquashFS bytes_used 569,344 B / 556.0 KiB）；v10 打包 `plugin-mgr`（106,904 B，`.xil`/cfg 快照/reload/puff 内存解压/本地 `GETCFG/SETCFG`/cache 目录与 128 KiB 配额/内存与文件列表；本地包目录 `/mnt/userdata/plugins`；已禁用 U 盘扫描、移除旧本地目录兼容）、`webd`（86,292 B，随 `web.xil` 打包，默认端口 80，上传/config/文件管理/size/usage/mtd blocks/内存字段/`GET /api/panel/<id>.js` 通用界面扩展/通用插件 UI 代理 `/api/plugin/<id>/...`）、默认 Web 控制台（`/usr/share/web`，优先取 `pack_web.assets()`，app.js 44,383 / index.html 5,476 / style.css 19,909 B，合计 69,768 B；双环图、操作列设置按钮、插件设置动态加载插件 `ui.html`（iframe）或通用文本编辑、`panel.js` 通用界面扩展加载器与 7 个页面槽位、文件管理默认 plugins/整分区与目录占用条/高亮/文件夹大小/动态块数文本/文本编辑、闪存分区容量（块数）+占总 NAND+剩余空间（块）列）与 web 本地包种子（`/usr/share/packages/web.xil` 47,449 B，由 `web-plugin/` + `prebuilt/webd` 现场打包）；`/etc/init.d/boot` 设 br0 `10.11.11.1/24`、预建 `/mnt/userdata/{cache,etc_rw/psnv,var,srv,plugins}` 并清理遗留空的 `srv/plugins`、`udhcpd` 池 `10.11.11.100~200`，首启播种 `srv/web` 与 `plugins/web.xil`，不再创建 `usbdisk.img`；rootfs 不含 `/etc/usbdisk.img`
- `build_v10_images.py`：**当前最新 v10 最终布局**：mtd4 rootfs 576K/18 块 @0x408000、mtd5 userdata 3488K/109 块 @0x498000（原 64K 间隙并入，6 个分区连续占满 8MiB）；从 `inputs/v9_base/` 读取基准 mtd0 v9 表（含原始 0x5A 版）与 mtd1/mtd2/mtd3，修补 mtd0 表的 rootfs 条目 size 0x0A0000→0x090000、userdata 条目 0x4A8000/0x358000→0x498000/0x368000（保留 USB 启动窗口 0x58 / 0x5A）；通过 `make_userdata_jffs2.py` 生成预置 `plugins/{adb,ssh,web,wifi}.xil` + `wifi.cfg` 的 3488K/109 块 JFFS2 userdata 镜像（其余块 cleanmarker），输出 `out/v10/`（需先运行 `make_plugin_packages.py`、`make_rootfs_v3.py`）
- `make_userdata_jffs2.py`：构建默认 userdata JFFS2 镜像（mtd5_userdata_default_3488k.bin，3,571,712 B；4 个默认插件包 + wifi.cfg；自校验节点/数据/名字 CRC 与文件重建；由 `build_v10_images.py` 调用，也可单独输出测试镜像）
- `inputs/v9_base/`：v10 重建用基准输入快照（`mtd0_v9_table.bin`、`mtd0_v9_table_orig.bin`、`mtd1_nvrofs_squashfs_32k.bin`、`mtd2_uboot_stock_160k.bin`、`mtd3_imagefs_merged_3904k.bin`，共约 4.0 MiB）；v6–v9 历史构建脚本与旧镜像已清理
- `make_plugin_packages.py`：生成 `plugins/packages/{wifi,ssh,adb,web}.xil` 与 `checksums.txt`（默认 raw DEFLATE 压缩）
- `build_plugins_v3.py`：重组 WIFI/SSH/ADB 插件目录（输出 `out/plugins/`）
- `gen_hostkey.py` / `jffs2_scan.py`：辅助脚本
- `recovery-src/`：恢复平台 U-Boot 源码快照与构建说明（当前快照为 P2（默认）：`common/mini_malloc.c` 替换 dlmalloc、`common/silent_console.c` 直写 PL011 UART1 保留 `printf` 日志、去掉通用 console/stdio/DM serial 栈与 `exports/jumptable`/display 初始化；**P2 已替换为默认 `tools/flash/u-boot-diag.bin`**，构建记录与候选保留在 `out/recovery-p2/`，未写设备 Flash）
- `preview_web.py`：生成 [Web 控制台离线预览](../../docs/plugin-web-preview.html)（`10.11.11.1`、端口 80、mock 4 个本地插件/包目录树/上传/重载/插件配置 GET+POST/文件管理 GET+POST+目录操作/文件夹大小/目录占用/双环图与闪存分区表，无外链）
- `pack_recovery.py` / `pack_web.py`：网页资源压缩；`pack_web.py` 的 ZIP 注释带源码 SHA-256 指纹
- `web/`：新版深色“插件控制台”源文件：插件管理/系统监控/文件管理三页、上传 `.xil`/拖拽、操作列细线图标（设置/启停/日志/重载/详情；settings 在操作列仅对本地 cfg 插件显示）、`PID / 内存` + `包大小` 列、内存双环与存储环形图、系统/插件内存明细、左右两栏插件详情（含 `├─/└─` 目录树、压缩率）、插件设置弹窗（包内含 `ui.html` 的插件动态加载插件自带界面（iframe srcdoc，高度 `min(66vh,500px)`；WiFi 界面含搜索选 SSID 表单），其他 `cfg` 插件通用文本编辑；保存/保存并重载）、通用插件界面扩展（插件根目录 `panel.js` 由面板经 `/api/panel/<id>.js` 加载并传入通用 API：`api.mount` 可挂到 `header-left/header-right/plugins-bar/files-bar/page-top/page-bottom/footer` 槽位或任意 CSS 选择器，另有 `api.style`/`api.on`/`api.openSettings`/`api.onCleanup`；插件停止/重载/移除自动清理，面板不含插件专属逻辑，WiFi 右上角图标与悬浮卡片即用此方式）、列表已移除“来源”列与来源筛选（全部本地包）、文件管理（默认 `/mnt/userdata/plugins`；根 `/mnt/userdata`；面包屑/上传/下载/新建/重命名/删除/文本编辑；整分区进度条 + 当前目录占用组合条，悬停分段高亮/固定浮层/列表行联动且零布局变动；文件夹计算大小）、闪存分区表（容量（块数）/占总 NAND/使用率/剩余空间（块，1 位小数，不足 1 块显示 `<1块`）/挂载点/权限）
- `web-plugin/`：WEB 插件种子（`PLUGIN.CFG` `health_port=80`、`run.sh` `exec "$D/webd" -p 80`）
- `src/`：`init_v3.c`、`plugin-mgr.c`（内置 `puff.c/puff.h` 与仅调试用的 FAT 写入器；本地包扫描 `/mnt/userdata/plugins` + `GETCFG/SETCFG` + 每插件 `/mnt/userdata/cache/<id>` 128 KiB 配额清理；已移除旧本地目录/U盘扫描）、`webd.c`（`GET/POST /api/config`、`GET /api/files`、`GET /api/files/size`、`GET /api/files/usage`、`GET/POST /api/file`、`POST /api/files/op` 文件管理 API（根 `/mnt/userdata`）、`/api/system` mtd `blocks` 字段、`GET /api/panel/<id>.js`（读取 `/tmp/plugins/<id>/panel.js`，≤64 KiB）、任意 `/api/plugin/<id>/...` 通用反向代理到 `/tmp/run/plugin-<id>.sock`）、`swapon.c`、`mtdflash.c`、`wifi-manage-v3.c`（本地 cfg 读取 + `/dev/wifi_device` ioctl 初始化 + 内置 HTTP/UNIX socket 设置界面、`/api/scan` 与 `/api/status` 连接状态 API（含 `/proc/net/dev` 流量计数）；WiFi 日志合并到 `/tmp/log/plugin-wifi.log`）
- `overlay_v3/`：`/etc/init.d/boot`（预建 `cache`/`etc_rw`/`var`/`srv`/`plugins`，清理空的遗留 `srv/plugins`，首启播种 `srv/web` 与 `plugins/web.xil`）、`etc/udhcpd.conf`、`/etc/init.d/usb-gadget`（`functions=rndis,adb`，无 mass_storage/LUN）等
- `vendor/`：原厂 busybox/uClibc/AIC 固件/库
- `prebuilt/`：`init_v3`、`plugin-mgr` 106,904 B（MD5 `3e1f6335cbb3ae20f7b1767e1fb41488`）、`webd` 86,292 B（MD5 `0ecbf4d977a40f2c93278a473fc70182`）、`plugin-web.zip` 26,477 B（MD5 `1d50364905cf3edb4ef6e5376d6cfa73`）、`swapon`、`mtdflash`、`wifi-manage-v3` 89,488 B（MD5 `18036a846ee5e7ccbf1a2663adba2052`）；WIFI 插件另含 `panel.js` 9,350 B、`ui.html` 14,062 B、`dropbear`、`dropbear_ed25519_host_key`
- `sqfs-ng/`：gensquashfs / rdsquashfs

## 环境要求

- Python 3（`tools/xil_pack.py` 仅标准库）
- Windows 下用 `C:\Program Files\Git\usr\bin\openssl.exe` 或环境变量 `OPENSSL`
- 重编 C：设置 `ZIG` 指向 `zig.exe`（`-target arm-linux-musleabi`）；不设则使用 `prebuilt/`
- 重新打包 UI：`minify-html==0.18.1` + Terser（`node` 可用）

## 插件包（`.xil` / XIL1869Y）与内存数据

- 格式：128 字节头（魔数 `XIL1869Y`、flags bit0=raw DEFLATE、未压缩 payload_size、存储 payload size、双 SHA-256）+ 清单（必须 `system=R1869Y`，`cfg=1`/`cfg_default=...`）+ payload；详见 [docs/XIL-PACKAGE-FORMAT.md](../../docs/XIL-PACKAGE-FORMAT.md)。
- `tools/xil_pack.py`：`pack/verify/inspect/unpack/list`；默认压缩，`--no-compress` 可关闭。
- 存放：仅本地 `/mnt/userdata/plugins/<名字>.xil` + 同名 `.cfg`；旧本地目录 `/mnt/userdata/srv/plugins/<ID>/` 与 `/mnt/userdata/srv/packages` 已移除；**已取消 U 盘 mass_storage**，`plugin-mgr` 不再扫描 U 盘。
- 加载：解包到 `/tmp/plugins/<ID>/` 并快照 `.cfg`，设置 `PLUGIN_DIR`/`PLUGIN_CFG`/`PLUGIN_CFG_DISK` 及 `PLUGIN_CACHE`/`PLUGIN_TMPDIR`/`TMPDIR`/`TMP`/`TEMP`=`/mnt/userdata/cache/<ID>`（不设置 `PLUGIN_DATA`/`PLUGIN_DATA_USB`）；`cfg=1` 缺失时自动生成默认 `.cfg` 写入 `/mnt/userdata/plugins/<名字>.cfg`（例如 WiFi 的 `default.cfg` 124 B）；每插件 cache 配额 128 KiB，约每 1 秒检查，超限按 mtime 删除最旧文件，卸载/移除插件时删除 cache 目录。
- 配置与更新：Web `GET/POST /api/config?id=` 或 `ctl GETCFG/SETCFG` 读写 `/mnt/userdata/plugins/<id>.cfg`（≤8 KiB），保存只置 `has_update`；`ctl reload <ID>` 或 Web 重载/保存并重载才重新加载并重启（5 秒试用/健康检查失败回滚）；Web 上传已运行插件返回 `pending=true`。WiFi 使用本地 `wifi.cfg`，不再读取 `WIFI.TXT`；插件包内含 `ui.html` 时面板自动显示“插件设置”并经 `/api/plugin/<id>/...` 加载插件自带界面；运行中本地插件根目录带 `panel.js` 时面板经 `/api/panel/<id>.js` 加载并传入通用 UI 扩展 API（挂载槽位/任意选择器、样式、事件、清理、打开设置），WiFi 的右上角状态图标/悬浮信息即此方式。文件管理 API 提供 `/mnt/userdata` 下的目录浏览/上传/下载/编辑/新建/重命名/删除/文件夹大小/目录占用（默认前端入口 `/mnt/userdata/plugins`）。
- 插件运行数据：解包/暂存内存 `/tmp/plugins/<ID>`（重启清空）；临时/缓存目录 `/mnt/userdata/cache/<ID>`（128 KiB 配额自动清理，卸载删除，重启保留）；运行内存按插件自身设计使用；`plugin-mgr` 不创建 `/tmp/plugin-data`/不设置 `PLUGIN_DATA`。
- ADB 插件：`plugins/ADB/LIB/libnvram.so` 替换为 `src/adb_libnvram_stub.c` 编译的无 libc 依赖内存属性桩（2,156 B，仅导出 `cfg_get_item/cfg_set/cfg_save`）；原厂 `libnvram.so` 的 `cfg_get_item` 阻塞在缺失的 NV 服务消息队列，导致 vendor `adbd` 无法打开 `/dev/android_adb`、PC 侧显示 `offline`。
- WiFi 插件：`wifi-manage` 启动时对 `/dev/wifi_device` 执行 `ioctl(fd, 1UL, 0)` 创建 `wlan0`/`wlan0-vxd`；清单 `cfg=1`/`cfg_default=default.cfg`，从 `$PLUGIN_CFG` 读取本地配置；配置有效时启动 `wpa_supplicant -Dnl80211` + `udhcpc`；未配置/配置无效时以无 network 的扫描配置保持 `wpa_supplicant` 运行，供 Web 扫描周边 AP；内置 HTTP/UNIX socket 服务（`/tmp/run/plugin-wifi.sock`）提供 `ui.html`、`/api/scan`（通过 `ATTACH` 监听 `CTRL-EVENT-SCAN-RESULTS` 等待扫描完成，双遍扫描合并 + 90 秒最近结果缓存，`scanning:true` 时前端不渲染，完成后返回完整列表）与 `/api/status`（wpa STATUS/SIGNAL_POLL + 接口 IP/掩码/网关/进程状态 + `/proc/net/dev` 的 `rx_bytes/tx_bytes/rx_packets/tx_packets`，供插件 `panel.js` 右上角图标悬浮卡片 2.5 秒刷新并计算实时速率/累计流量）；WiFi 日志合并到 `/tmp/log/plugin-wifi.log`（wifi-manage/wpa_supplicant/udhcpc）；WIFI 插件另含 `panel.js` 9,350 B（右上角图标 + 悬浮连接信息/流量卡片 + 点击打开设置）与 `ui.html` 14,062 B（表单/扫描列表）。ADB 插件 `run.sh`（883 B）为日志包装脚本，记录启动、`/dev/android_adb` 状态、USB gadget 状态变化与停止/退出到 `/tmp/log/plugin-adb.log` 并软链 `/tmp/adb.log`；`run.sh` 设置 `WM_WPA` 与 `WM_UI`。

## 插件控制台与 WEB 端口

- 设备地址 `http://10.11.11.1/`（webd 默认 `-p 80`；`web-plugin/run.sh` 传 `-p 80`，`health_port=80`）。
- 原 `8080`/`5080` 端口已弃用；PC RNDIS 静态 `10.11.11.100/24`。
- 网页资源的打包命令为 `python tools\build\pack_web.py --terser <terser bin>`，随后运行 `python tools\build\preview_web.py`。当前 ZIP 为 26,477 B（MD5 `1d50364905cf3edb4ef6e5376d6cfa73`），解压后共 69,768 B（app.js 44,383 B / `4b7c02cd…`，index.html 5,476 B / `18671175…`，style.css 19,909 B / `c60a204f…`，插件 iframe 高度 `min(66vh,500px)`；app.js 整分区条块数动态读取 `/api/system` mtd5 `blocks`，当前显示 `32/109 块`；插件设置弹窗对带 `ui.html` 的插件加载插件自带界面；`panel.js` 通用扩展加载器 + 7 个槽位；已移除“来源”列/来源筛选/详情来源行）。
- 插件和文件列表的操作列都采用细线图标。设置和编辑等可选操作位于左侧，常用操作靠右对齐。文件管理中的两条图等宽，分别显示整分区使用率和当前目录中各项的相对占比。
- 更新现有设备：解压 `plugin-web.zip` 三文件到 `/mnt/userdata/srv/web/`；web 使用本地包 `/mnt/userdata/plugins/web.xil`（Web 上传或复制到该目录后 `reload web`）。

## 构建命令（v10）

```powershell
cd C:\Users\Luminous\Desktop\R1869Y\tools\build
python .\pack_web.py --terser <terser bin>
python .\make_plugin_packages.py
python .\make_rootfs_v3.py
python .\build_v10_images.py
python .\preview_web.py
# 核对后手工复制 out\v10\* 到 ..\..\firmware\v10\
```

输出（`out\v10\`）：
- `mtd0_v10_table.bin`（0x58 USB 启动窗口 + rootfs 576K + userdata 0x498000/3488K，MD5 `c3df06b2beea016dbe16bb054c52b9c4`）
- `mtd0_v10_table_orig.bin`（恢复文件，0x5A + rootfs 576K + userdata 0x498000/3488K，MD5 `56dccfb257e8c2dbaa1c8e0f5c646f2c`）
- `mtd1_nvrofs_squashfs_32k.bin`（`afbe59981c2c9e075695c0f8d27837b3`）
- `mtd2_uboot_stock_160k.bin`（`8edf4b305ae84497e3011dc47b4bf257`）
- `mtd3_imagefs_merged_3904k.bin`（`b338e268ddb75f8999dcabf4483a8056`）
- `mtd4_rootfs_clean_576k.bin`（**576K / 18 块 / 589,824 B**；SquashFS 569,344 B / 556.0 KiB / 96.5%；MD5 `0a0b6200c79b89d9e62228c2b0186fb1`）
- `mtd5_userdata_default_3488k.bin`（**3488K / 109 块 / 3,571,712 B**；JFFS2 预置 4 个默认插件包 + `wifi.cfg`；MD5 `1730f9ba4142387a23fe35616141b378`）
- `flash_v10_full_8MiB.bin`（MD5 `bb8db569e1d00ecf39514220049e1dc4`，mtd4 576K @0x408000 + mtd5 3488K/109 块 @0x498000 连续占满 8MiB，无间隙）、`checksums.txt`

已发布 `firmware/v10/` 与上述校验值一致。`make_rootfs_v3.py` 每次运行会改变 `/etc/shadow` salt 从而改变 rootfs md5（默认密码 `r1869y`）。整片镜像 userdata 为预置默认 JFFS2（含 `adb/ssh/web/wifi.xil` + `wifi.cfg`）；首启仍播种 `web.xil` 到 `/mnt/userdata/plugins/web.xil` 与页面到 `/mnt/userdata/srv/web`，四个默认插件自动运行，无需手工补插件。

## 分区布局（v10 最终布局：6 个分区连续占满 8MiB）

| MTD | 名称 | 起始 | 大小 | 块数 |
|---|---|---|---:|---:|
| mtd0 | zloader | 0x000000 | 32K | 1 |
| mtd1 | nvrofs | 0x008000 | 32K | 1 |
| mtd2 | uboot | 0x010000 | 160K | 5 |
| mtd3 | imagefs | 0x038000 | 3904K | 122 |
| mtd4 | rootfs | 0x408000 | 576K | 18 |
| mtd5 | userdata | 0x498000 | 3488K | 109 |

`overlay_v3/etc/udhcpd.conf`：网段 `10.11.11.0/24`，池 `10.11.11.100~200`，不提供 router/DNS。
恢复平台 `/flash_chunk` 有 mode/地址/长度幂等缓存，连续刷同尺寸 rootfs 需使用 `tools/flash/flash_rootfs_chunk.py`（两遍 multipart erase+write）。
