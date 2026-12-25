# R1869Y 项目（ZX297520V3 随身 WiFi）

当前版本：**v10**（v10 分区：mtd4 rootfs 缩为 **576K/18 块**、原 64K 间隙并入 userdata（**mtd5 0x498000/3488K/109 块**），mtd0 分区表同步更新（rootfs 条目 0x0A0000→0x090000，userdata 条目 0x4A8000/0x358000→0x498000/0x368000），6 个分区连续占满 8MiB；**固件内置全部四个默认插件（ssh/web/wifi/adb）**（`release/v10` 的 userdata 默认 JFFS2 镜像预置四个 `.xil` + `wifi.cfg`，整片刷写即自带；首启仍播种页面与 `web.xil`）、自定义 `.xil` 插件包 + 同名 `.cfg` 本地配置与 Web 编辑/重载、raw DEFLATE 压缩/puff 内存解压、**已彻底取消 U 盘 mass_storage（USB 只保留 `rndis,adb`）**、插件包/配置统一在 **`/mnt/userdata/plugins`**（旧本地目录兼容与 `srv/packages`/`srv/plugins` 已移除）、插件临时/缓存目录 **`/mnt/userdata/cache/<id>`**（每插件配额 128 KiB，超限清理最旧文件）、插件运行内存按插件自身设计使用、**Web 控制台三页（插件管理/系统监控/文件管理，内存/存储环形图、操作列设置/启停/日志/重载/详情细线图标）**、**插件自带设置界面与界面扩展（插件包内含 `ui.html` 即显示“插件设置”，WiFi 设置界面含附近 WiFi 搜索与点选 SSID；根目录 `panel.js` 由面板经 `/api/panel/<id>.js` 加载并以通用 API 挂载到页面任意槽位或 CSS 选择器，WiFi 插件连上后在右上角显示状态图标、悬浮卡片展示 SSID/IP/地址来源/MAC 地址/网关/信号/信道/BSSID/实时速率/累计流量且鼠标可移入驻留，点击打开设置；WiFi 设置支持自动 DHCP 或静态 IP（ip/netmask/gateway/dns），连接时 ARP 探测静态 IP 冲突并可自动回退 DHCP；面板仅提供 `/api/plugin/<id>/...` 通用代理与通用扩展 API，不含插件专属逻辑）**、**文件管理根 `/mnt/userdata` 默认进入 `plugins`**（整分区存储条 + 当前目录占用组合条，悬停分段高亮/固定浮层/列表行联动且零布局变动，文件夹可计算大小，上传/下载/新建/重命名/删除/文本编辑）、web 本地包 80 端口、WiFi/ADB/SSH 均可用；**插件版本规则：每次插件修改必须提升 PLUGIN.CFG 的 version（不得长期保持 v1），当前默认插件版本 wifi v4 / web v9 / adb v2 / ssh v1（可选独立插件 frpc v1 不在默认固件内；web v7 起列表“自动启动”列为与“启用”列一致的滑动开关并持久保存；web v8 加入“Luminous”个性化签名；web v9 移除顶部徽章、修复导航换行并完善自动启动/启用联动）；**新开发插件未明确要求不写入默认固件（rootfs/默认 userdata/整片镜像）**（详见 docs/XIL-PACKAGE-FORMAT.md）**）。
方案：最小固定只读 SquashFS 基座（mtd4） + 只读 SquashFS NV 基线（mtd1，32K） + 精简重排 JFFS2 imagefs（mtd3，3904K） + userdata（3488K/109 块）本地插件包/配置与 Web 管理；USB 复合设备仅 `rndis,adb`，不再枚举 U 盘。

## 目录结构

```
R1869Y/
├─ README.md                         本文件
├─ .gitignore / .gitattributes       忽略 build/ 等生成物；统一 LF / 二进制标记
├─ backup/                           备份与保留记录（只读，勿覆盖）
│  ├─ mtd0_zloader.bin / mtd1..mtd5.bin / flash_full_8MiB.bin / flash_dump_*.bin  原厂完整备份
│  ├─ recovery-p2/                   默认恢复平台 P2 构建记录与 u-boot-diag-p2.bin
│  └─ stock-uboot-re/                stock U-Boot 反编译分析产物
├─ src/                              全部源码
│  ├─ *.c / puff.h                   固件 C 源码：init_v3.c、plugin-mgr.c、webd.c、wifi-manage-v3.c、
│  │                                 puff.c/puff.h、adb_libnvram_stub.c、swapon.c、mtdflash.c
│  ├─ web/                           Web 控制台前端源码：index.html、style.css、app.js
│  ├─ frpc/                          可选 FRPC 插件的 C 源码：frpc.c、frpc_crypto.c、frpc_yamux.c、frpc.h
│  ├─ plugins/                       插件源码（目录名 = 小写插件 ID；PLUGIN.CFG 版本在每次修改时递增）
│  │  ├─ wifi/                       WIFI 插件 v4（PLUGIN.CFG、run.sh、default.cfg、panel.js、ui.html、wifi-manage、wpa_supplicant、LIB/；支持静态 IP/冲突回退与本机 MAC 显示）
│  │  ├─ web/                        WEB 插件种子 v5（PLUGIN.CFG health_port=80、run.sh；打包时加入 resources/prebuilt/webd）
│  │  ├─ ssh/                        SSH 插件 v1（dropbear、dropbear_ed25519_host_key、run.sh；未修改）
│  │  ├─ adb/                        ADB 插件 v2（adbd、run.sh 日志包装器、LIB/ 含内存版 libnvram.so）
│  │  └─ frpc/                       可选 FRPC 插件 v1（PLUGIN.CFG、run.sh、default.cfg、ui.html、panel.js、frpc；独立可选包，不纳入默认固件）
│  └─ recovery/                      R1869Y 恢复平台（U-Boot Web Failsafe）改动源码快照与构建说明
├─ resources/                        构建输入与第三方资源（不直接修改）
│  ├─ vendor/                        原厂 busybox / uClibc / AIC 固件 / wpa_supplicant / adbd / 库文件
│  ├─ prebuilt/                      预编译 init_v3/plugin-mgr/webd/... 与 plugin-web.zip（29,186 B）
│  ├─ inputs/v9_base/                v10 重建基准输入（mtd0 v9 表 + mtd1/mtd2/mtd3）
│  ├─ overlay/                       /etc 覆盖文件与启动脚本（br0 10.11.11.1、udhcpd 10.11.11.100~200、首启播种 web.xil/页面）
│  └─ sqfs-ng/                       gensquashfs / rdsquashfs 工具
├─ tools/                            构建与刷机工具
│  ├─ xil_pack.py                    .xil 工具：pack / verify / inspect / unpack / list（纯 Python 标准库）
│  ├─ build/                         Python 构建脚本与说明（README.md）
│  │  ├─ pack_web.py                 src/web/ → resources/prebuilt/plugin-web.zip
│  │  ├─ make_plugin_packages.py     src/plugins/ → release/packages/*.xil + checksums.txt
│  │  ├─ make_rootfs_v3.py           → build/out/mtd4_rootfs_clean_576k.bin
│  │  ├─ build_v10_images.py         → release/v10/*（整片与 mtd0–mtd5 镜像）
│  │  ├─ preview_web.py              → docs/plugin-web-preview.html
│  │  └─ make_userdata_jffs2.py / build_plugins_v3.py / gen_hostkey.py / jffs2_scan.py / pack_recovery.py
│  └─ flash/                         Windows 刷机工具与引导文件（README.md / checksums.txt）
├─ release/                          全部发布产物
│  ├─ packages/                      .xil 包：wifi.xil v4 / web.xil v9 / ssh.xil v1 / adb.xil v2 / frpc.xil v1（可选，不在默认固件）+ checksums.txt
│  └─ v10/                           v10 发布镜像：整片 8MiB、mtd0–mtd5 分区镜像与 checksums.txt
├─ docs/                             文档、报告与离线预览
│  ├─ XIL-PACKAGE-FORMAT.md          .xil（XIL1869Y）格式、配置/扩展机制与插件开发规范（含版本递增规则）
│  ├─ NOTES-启动链踩坑记录.md        根因分析、内核地址/调用链、踩坑清单、v6–v10 改造验证记录
│  ├─ TODO-后续待办事项.md           后续待办
│  ├─ resource-layout-report.html    v10 Flash 分区布局、资源占用与 userdata 空间回收检查（单文件离线）
│  ├─ stock-uboot-reverse-report.html stock U-Boot（mtd2）与 zloader 校验链逆向报告（单文件离线）
│  ├─ plugin-web-preview.html        Web 控制台离线预览（单文件，模拟数据与交互，无外链）
│  └─ v10-plugin-report.html         v10 插件包/本地配置/Web 设置与文件管理/WiFi/cache 配额/取消 U 盘/控制台实机验证报告
└─ build/                            构建中间产物（.gitignore；out/、work/ 可重新生成）
```

## 当前 v10 分区布局（8MiB SPI NOR，32K 擦除块；最终布局 6 个分区连续占满）

| MTD | 名称 | 起始 | 大小 | 块数 | 说明 |
|---|---|---|---|---|---|
| mtd0 | zloader | 0x000000 | 32K | 1 | 原厂 zloader + 分区表；第 3 字节（偏移 0x2）= `0x58`（USB 启动窗口），原始 0x5A 版另存 `mtd0_v10_table_orig.bin`；v10 最终把 rootfs 条目改为 `0x408000/0x090000`（576K），userdata 条目改为 `0x498000/0x368000`（3488K/109 块），脚本 `build_v10_images.py` 自动修补 |
| mtd1 | nvrofs | 0x008000 | 32K | 1 | 只读 SquashFS XZ（12,288 B 镜像 + 0xFF 补齐） |
| mtd2 | uboot | 0x010000 | 160K | 5 | 原厂 stock U-Boot（未变） |
| mtd3 | imagefs | 0x038000 | **3904K** | **122** | 37 个原厂文件；JFFS2 2K→4K 节点合并 |
| mtd4 | rootfs | 0x408000 | **576K** | **18** | 只读 SquashFS（v10 **577,536 B / 564.0 KiB / 97.9%**，0xFF 余量 12 KiB / 0.375 块；含 plugin-mgr 108,560 B（自动启动持久化/启用联动）、`web.xil` v9 种子 53,264 B〔内含 webd 96,824 B、自动启动切换 action、新控制台（自动启动与启用列均为滑动开关、标题/登录框/页脚 Luminous 签名、顶部无徽章、导航不换行）与 `panel.js` 通用界面扩展支持〕、个性化 USB 描述符（iProduct=`Luminous R1869Y` 等）、主机名 `luminous-r1869y`、无 `usbdisk.img`） |
| mtd5 | userdata | 0x498000 | **3488K** | **109** | JFFS2 rw（原 3424K/107 块 @0x4A8000 前移 64K 并吞掉间隙；最新离线默认 userdata 镜像已预置 web v9 53,264 B、wifi v4 490,265 B、adb v2 52,029 B、ssh v1 240,653 B 四个默认插件与 `wifi.cfg`，**尚未写入设备**；设备已保留 userdata 仅刷最新 rootfs `9490b0e4…`（web v9 + 自动启动联动 + Luminous 签名）并冷启动验证：`plugins/{ssh,adb,wifi,web}.xil` 为 web v9 53,264 B（MD5 `5702b7a6…`）、wifi v4 490,265 B、adb v2 52,029 B、ssh v1 240,653 B，另有可选 `frpc.xil` v1 72,958 B（已通过新 `autostart frpc 1` 联动启用并运行，`frpc=1:1`、PSS ~136 KiB、`frpc.cfg` 229 B 用户配置保留）+ `wifi.cfg`（125 B，用户网络，MD5 `04ef3086…`）+ `.web.auth`（加盐 SHA-256 登录密码文件，保持设备当前密码）+ `cache/{ssh,adb,wifi,web,frpc}/` + `srv/web` 新控制台三文件 + `srv/.web_seeded`（已自动升级为 `6987124d794fa5dcb6bdead4226ec136`）+ `etc_rw/psnv` NV 状态；无 `srv/packages`、`srv/plugins`、`usbdisk.img`） |

最终镜像在 `release/v10/`，校验值见 `release/v10/checksums.txt`：
- 整片 `flash_v10_full_8MiB.bin` MD5 `7299a92effe4eed46958f919d3d114ae`（mtd4 576K @0x408000 + mtd5 3488K/109 块 @0x498000，分区连续占满 8MiB，无未分配间隙；userdata 预置 ssh/web/wifi/adb 四个默认插件（web v9）与 `wifi.cfg`，无 frpc；最新离线整片尚未刷入设备）
- mtd0 `mtd0_v10_table.bin`（USB 启动窗口 0x58，rootfs 576K + userdata 0x498000/3488K）MD5 `c3df06b2beea016dbe16bb054c52b9c4`；原始 0x5A `mtd0_v10_table_orig.bin` MD5 `56dccfb257e8c2dbaa1c8e0f5c646f2c`
- mtd1 `afbe59981c2c9e075695c0f8d27837b3`；mtd2 `8edf4b305ae84497e3011dc47b4bf257`；mtd3 `b338e268ddb75f8999dcabf4483a8056`
- mtd4 `mtd4_rootfs_clean_576k.bin`（589,824 B = 576K / 18 块）MD5 `9490b0e43e1aadfe74a2993e90544eba`
- mtd5 `mtd5_userdata_default_3488k.bin`（3,571,712 B = 3488K / 109 块；JFFS2 预置 `plugins/{adb,ssh,web,wifi}.xil` v2/v1/v9/v4 + `wifi.cfg`，无 frpc）MD5 `0da0beb1a6fd960f2f24e085f91a4257`

## v10 插件包系统（`.xil` + 同名 `.cfg`）

完整规格见 [docs/XIL-PACKAGE-FORMAT.md](docs/XIL-PACKAGE-FORMAT.md)。

- **自定义 `.xil`（`XIL1869Y` v1）**：128 字节文件头（魔数 `XIL1869Y`、版本、清单长度、文件数、flags、payload 偏移/未压缩长度/存储长度、清单与 payload 双 SHA-256）+ UTF-8 清单（必须 `system=R1869Y`）+ payload。`flags bit0=1` 表示 payload 为 raw DEFLATE 压缩；`payload_sha256` 对未压缩数据计算；单包总大小 ≤2 MiB、解压后 payload ≤2 MiB、≤64 文件。清单支持 `id/name/version/entry/autostart/health_port/cfg/cfg_default/file=...`。
- **压缩**：`tools/xil_pack.py` 默认 raw DEFLATE（`--no-compress` 可关闭）；`plugin-mgr` 内置 zlib 许可的 `puff` 在启用时**内存解压**并校验每文件+整体 SHA-256。预置包（`release/packages/`，当前版本 wifi v4 / web v9 / adb v2 / ssh v1）：`wifi.xil` **490,265 B**（v4，MD5 `24025053358c6c20a8e2ad4af361c7fc`，含 `default.cfg` 251 B、`panel.js` 9,775 B、`ui.html` 20,161 B 与内置服务的 `wifi-manage` 98,568 B，支持静态 IP、冲突自动回退 DHCP 与本机 MAC 显示）、`ssh.xil` 240,653 B（v1）、`adb.xil` **52,029 B**（v2，MD5 `6a8a0fdd2cdefd0352a3fe98f99bca2a`，run.sh 日志包装脚本 883 B）、`web.xil` **53,264 B**（v9，MD5 `5702b7a68e54294e3aacbfedb16bd0b6`，含 webd 96,824 B 与 run.sh）；包体约为原始 payload 的 50–55%。另生成独立可选插件包 `frpc.xil`（v1，**72,958 B**，MD5 `eab421f98e9a431643d43349479d5e08`，含 `frpc` 112,668 B、`ui.html` 14,529 B、`panel.js` 7,518 B、`default.cfg` 401 B、`run.sh` 71 B；**不纳入默认固件/默认 userdata/rootfs**）。
- **存放方式**：
  - 仅本地包：`/mnt/userdata/plugins/<名字>.xil` + 同名 `<名字>.cfg`（Web 上传固定 `<id>.xil`；ID/包名统一小写；同一 ID 多包取版本/修改时间最新）。
  - **旧格式本地目录 `/mnt/userdata/srv/plugins/<ID>/` 兼容已彻底移除**：`plugin-mgr` 不再扫描/创建该目录，`boot` 启动时清理空的遗留 `srv/plugins`；不再使用 `/mnt/userdata/srv/packages`。
  - **不再有 U 盘插件源**：USB 只保留 `rndis,adb`，`plugin-mgr` 已禁用 U 盘扫描，也不再通过 FAT 写入器写回 `.cfg`（`fatw` 调试命令仅保留兼容代码，不参与加载）。
- **启用即加载到内存 + 独立 cache 目录**：`.xil` 解包到 `/tmp/plugins/<ID>/`（tmpfs），同名 `.cfg` 快照到 `/tmp/plugins/<ID>/<名字>.cfg`；进程环境：`PLUGIN_DIR`、`PLUGIN_CFG`（内存快照）、`PLUGIN_CFG_DISK`（本地磁盘 cfg 路径 `/mnt/userdata/plugins/<名字>.cfg`）、`PLUGIN_CACHE`/`PLUGIN_TMPDIR`/`TMPDIR`/`TMP`/`TEMP` = `/mnt/userdata/cache/<ID>`；不再设置 `PLUGIN_DATA`/`PLUGIN_DATA_USB`。每个插件 cache 目录由 `plugin-mgr` 在启用/启动时创建，配额 **128 KiB**，约每 1 秒检查一次，超限时按 mtime 删除最旧文件直至 ≤128 KiB 并记录日志；卸载/移除插件时删除其 cache 目录。之后改磁盘 `.xil`/`.cfg` 不自动生效，只标记 `has_update`（列表显示“磁盘有更新”）。
- **默认 `.cfg` 初始化**：`cfg=1` 且 `.cfg` 缺失时，启用/重载时自动初始化：有 `cfg_default=<包内模板>` 复制模板，否则生成 `# R1869Y plugin <ID> default configuration`；写入本地 `/mnt/userdata/plugins/<名字>.cfg` 后再快照到内存（例如 WiFi 首次启用生成 251 B 模板（含静态 IP/冲突回退注释示例））。
- **Web 重载到最新版**：`POST /api/action`（action=reload&id=）或 `plugin-mgr ctl reload <ID>` 重新读取磁盘最新 `.xil`+`.cfg`，解包/快照并重启；5 秒试用/健康端口失败自动回滚旧版（保持 `has_update`）；普通 `restart` 只重启当前内存快照；禁用后重新 `enable` 会自动加载最新版。
- **自动启动开关与启用联动（web v9 + plugin-mgr）**：列表“自动启动”列与“启用”列均为滑动开关（`role=switch` + `aria-checked`），开启自动启动调用 `POST /api/action`（`action=autostart&id=<ID>&value=0|1`）→ `plugin-mgr ctl AUTOSTART <ID> 0|1`，会**同时启用并立即启动插件**（即使此前已禁用/停止）；手动“启用”也会立即启动插件（即使自动启动关闭）；“禁用”会停止插件并同时关闭自动启动。关闭自动启动后设备开机/异常退出不自动拉起但运行中实例不受影响；设置持久化在 `/mnt/userdata/srv/plugin-mgr.state`（`id=enabled:autostart`），旧禁用记录 `id=0` 自动归一化为自动启动关闭。
- **Luminous 个性化签名（web v9 + 设备标识）**：Web 页面标题为“Luminous · R1869Y 管理控制台”，登录框带 `Luminous` 徽章、页脚带 `by Luminous` 签名（顶部 R1869Y 徽标旁徽章已按要求移除）；USB Gadget 描述符 `iProduct=Luminous R1869Y`、`iManufacturer=Luminous`、`iConfiguration=Luminous R1869Y Composite`（保持 VID/PID `19d2:0581` 与 `iSerial=0123456789ABCDEF` 不变）；Linux 主机名改为 `luminous-r1869y`（`src/init_v3.c` 与 boot 脚本）。Windows 若仍显示旧 `DEMO Mobile Boardband`，为旧 ADB 子设备 `FriendlyName` 缓存，卸载该设备并重新枚举即可刷新。
- **Web 配置管理**：`GET /api/config?id=` 读取 `/mnt/userdata/plugins/<id>.cfg`；`POST /api/config?id=` 原始 cfg 文本（≤8 KiB）流式写 `.cfg.incoming.tmp` → `plugin-mgr ctl SETCFG <id>` 原子替换本地 `<id>.cfg`，保存只置 `has_update=true`，运行快照不变；“保存并重载”再执行 `action=reload` 生效。列表**操作列**与详情弹窗对本地包插件显示齿轮“插件设置”：插件包内含 `ui.html` 时由面板动态加载插件自带设置界面（当前为 `wifi`；面板仅提供通用反向代理 `/api/plugin/<id>/...`，目标为插件本地 HTTP/UNIX socket `/tmp/run/plugin-<id>.sock`，面板前端不含插件专属逻辑）；其他 `cfg=1` 插件打开通用文本编辑器。`wifi` 设置界面由 WIFI 插件提供（`ui.html` + `wifi-manage` 内置服务）：SSID/密码/加密方式/隐藏 SSID 表单，并支持“搜索附近 WiFi”列出周边 AP、点击结果自动填入 SSID 与加密方式；支持 IP 获取方式（自动 DHCP / 静态 IP）、静态 IP 地址、子网掩码、默认网关、DNS 与“静态 IP 冲突时自动改用 DHCP 获取地址”选项，并显示当前连接 IP 与地址来源；连接状态改由插件 `panel.js` 在面板右上角以图标展示，不再占用设置弹窗。
- **Web 文件管理**：顶部“文件管理”选单浏览范围限定 `/mnt/userdata`（可见 `cache`/`etc_rw`/`plugins`/`srv`/`var`），**默认进入 `/mnt/userdata/plugins`**；显示隐藏文件过滤。API：`GET /api/files?path=` 列目录、`GET /api/file?path=` 下载/读取（`Content-Disposition: attachment`）、`POST /api/file?path=[&overwrite=1]` 原始上传/保存（≤2 MiB 原子写）、`POST /api/files/op`（`op=mkdir|delete|rename`）、`GET /api/files/size?path=` 递归计算文件夹大小（文件数/子目录数）、`GET /api/files/usage?path=` 统计当前目录直接子项大小（目录递归求和）。后端拒绝绝对路径、`..`、以 `.` 开头名称、反斜杠与控制字符，目录删除递归且不跟随符号链接，`dst` 仅允许同目录基名。前端：面包屑/上一级、上传（同名弹窗确认覆盖）、下载、新建/重命名/删除确认、文本编辑（≤64 KiB）；文件夹行有计算器图标按钮递归计算并显示大小；顶部两条图：**用户存储（整分区）** 为 statvfs 已用（含全部目录与 JFFS2 开销，文本含 `32/109 块`，块数从 `/api/system` mtd5 `blocks` 动态读取）与 **当前目录占用** 组合条（按大小分段、最多 7 项+其他；悬停/聚焦仅提亮分段并固定浮层显示名称/大小/百分比、列表对应行背景高亮，不改变文字/字宽/条宽；目录分段可点击进入）；`cache`/`etc_rw`/`plugins`/`srv`/`var` 含义与删除风险见下方说明。
- **Web 上传**：`POST /api/upload` 原始 `.xil` ≤2 MiB，`webd` 流式写 `.incoming.tmp` → `plugin-mgr ctl install` 完整校验后存为 `<ID>.xil`。首次安装直接启用；已运行插件返回 `pending=true` + 当前 `loaded_version`，保留运行版等待用户点“重载”。
- **插件运行数据（内存 stage + cache 配额）**：`.xil` 解包/暂存于 `/tmp/plugins/<ID>`（tmpfs，重启清空）；插件临时/缓存目录为 `/mnt/userdata/cache/<ID>`（`TMPDIR`/`PLUGIN_CACHE`/`PLUGIN_TMPDIR`），每插件配额 **128 KiB**，`plugin-mgr` 超限时清理最旧文件，目录在启用/启动时重建，卸载/移除时删除；运行内存按插件自身设计使用（如 SSH/ADB/Web 现有进程 RSS 超过 128 KiB）；日志仍在 `/tmp/log/plugin-<id>.log`；不创建 `/tmp/plugin-data`，不设置 `PLUGIN_DATA`/`PLUGIN_DATA_USB`。
- **插件管理器 `plugin-mgr`（108,560 B，MD5 `1e1985a3c979271c4375442c4866e645`）**：控制 socket `/tmp/run/plugin-mgr.sock`、`ctl` CLI（`list/status/start/stop/restart/reload/enable/disable/autostart <ID> 0|1/scan/install/uninstall/log` 等，自动启动开=启用并启动、禁用同时关自动启动、启用立即启动）、`pkg verify|unpack`、`ctl GETCFG/SETCFG` 本地配置读写（Web 编辑上限 8 KiB）、状态文件 `/mnt/userdata/srv/plugin-mgr.state`（`id=enabled` 或 `id=enabled:autostart`，保存启用与自动启动覆盖）、`/api/list` 字段含 `packaged/format/pkg/pkg_size/cfg/cfg_disk/has_update/mem_kb/procs/files[]`；扫描目录 `/mnt/userdata/plugins`；启用/启动创建 `/mnt/userdata/cache/<id>` 并注入 cache 环境变量，每约 1 秒检查 128 KiB 配额并删除最旧文件；已移除 U 盘扫描、旧本地目录兼容与 U 盘 cfg 写回（`fatw rootwrite` 仅保留调试）。
- **Web 服务 `webd`（96,824 B，MD5 `65c6713295291f84b65a3da4cebf1bb9`，默认端口 80）**：监听 `0.0.0.0:80`；静态页优先 `/mnt/userdata/srv/web`、回退 `/usr/share/web`；API：`GET /api/health`、`/api/list`、`/api/status`、`/api/log`、`/api/system`（含 meminfo 扩展字段、mtd 使用率/剩余空间及 `blocks` 块数字段）、`GET/POST /api/config?id=`（配置读取/保存，≤8 KiB）、`GET /api/files`、`GET /api/files/size`（递归文件夹大小）、`GET /api/files/usage`（当前目录占用组合）、`GET/POST /api/file`、`POST /api/files/op`（文件管理，根 `/mnt/userdata`）、`POST /api/action`（含 `action=autostart&id=<ID>&value=0|1`）、`POST /api/upload`（插件包上传到 `/mnt/userdata/plugins`）、`GET /api/panel/<id>.js`（读取暂存插件根目录 `panel.js`，通用界面扩展脚本）、任意 `/api/plugin/<id>/...`（通用反向代理到 `/tmp/run/plugin-<id>.sock`，用于插件自带设置界面/插件 API）。访问 `http://10.11.11.1/`。
- **web 本地包预置与版本化播种**：rootfs `/usr/share/packages/web.xil`（**53,264 B v9，MD5 `5702b7a6…`**）；`/etc/init.d/boot` 计算 `/usr/share/web/*` 与 `/usr/share/packages/web.xil` 的 MD5 种子 ID 并写入 `/mnt/userdata/srv/.web_seeded`。标记缺失或与 rootfs 种子不一致时自动把 `/usr/share/web/*` 复制到 `/mnt/userdata/srv/web/`、`web.xil` 复制到 `/mnt/userdata/plugins/web.xil`，因此**仅刷 rootfs 即可把旧 userdata 的页面与 web 插件升级到新版**，同时保留 `wifi.cfg`、`.web.auth` 等其他用户数据。实测设备依次仅刷 `16110292…`→`6db3247b…`（web v6）→`7533dd6b…`（web v8）→**本轮最新 rootfs `9490b0e4…`（web v9 + 自动启动联动 + 无顶部徽章/导航修复）并冷启动验证：`ROOTFS_VERIFY_OK`（erase 1920 ms / write 1700 ms），`.web_seeded` 自动从 `4e4a9552…` 升级为 `6987124d794fa5dcb6bdead4226ec136`，`srv/web` 三文件与 `web.xil` 更新到 v9、web v9 running，保留 `wifi.cfg`、`.web.auth`、`frpc`；`ctl autostart frpc 1` 实测直接将禁用状态的 frpc 启用并启动（`frpc=1:1`，running pid 748，PSS ~136 KiB）。** 最新 `release/v10/rootfs`（`9490b0e4…`）已刷入设备，`release/v10` 默认 userdata（`0da0beb1…`，含 web v9 种子）未刷入。`srv/packages` 与 `srv/plugins` 已删除。
- **新版深色“插件控制台”**：`resources/prebuilt/plugin-web.zip` **29,186 B**（MD5 `71a7b25771df3f1f8204653026e6b8ca`）；解压 app.js 50,475（MD5 `d46e52f30277223fd26552535f7b8a4a`，动态读取 mtd5 `blocks`、插件设置 iframe 与 `panel.js` 通用扩展加载，含自动启动开关交互/语义提示与动态状态提示）/ index.html 6,458（MD5 `459414c2676b2cee0b0d4e9f3a57dad5`，含 header-left/header-right/plugins-bar/files-bar/page-top/page-bottom/footer 通用槽位与 Luminous 标题/登录页/页脚签名，顶部仅 R1869Y 无徽章）/ style.css 22,052（MD5 `7d76d23893b4ffd61a70dc52a91563ec`，槽位 `.slot` 与插件 iframe 高度 `min(66vh,500px)`，自动启动复用 `.switch` 滑动开关样式，导航/地址/状态 `white-space:nowrap` 禁止折行，`@media(max-width:940px)` 时头部改为品牌行+导航行两行布局），合计 78,985 B。列表列已改为插件名称/版本/运行状态/PID·内存/包大小/自动启动（与“启用”列一致的滑动开关，关闭前确认）/连续失败/启用/操作， **移除“来源”列与“筛选插件来源”下拉**（详情同步移除“来源”行，全部为本地包）。CPU 保留连续进度条。插件扩展：`panel.js` 通过通用 API `api.mount` 可挂载到命名槽位或任意 CSS 选择器，支持 `api.style`、事件、清理与 `api.openSettings`；WiFi 插件在右上角显示状态图标，悬浮显示连接信息、地址来源与流量。内存外环显示已用、缓存和空闲，内环按各运行插件的内存用量分配，悬停时与插件列表双向高亮。存储环显示已用和可用空间。功能：插件管理/系统监控/**文件管理**三页、上传 `.xil`/拖拽、操作列采用细线图标（设置/启停/日志/重载/详情），可选操作在最左侧、**包大小列**、`PID / 内存` 两行、内存双环图、资源明细、插件详情**左右两栏**（含包大小/**压缩率**/配置文件/暂存目录，右侧 `├─/└─` 目录树）、**插件设置**（包内含 `ui.html` 的插件动态加载自带界面，WiFi 界面含“搜索附近 WiFi”选 SSID；其他 `cfg=1` 插件文本编辑；保存 / 保存并重载）、**文件管理**（默认进入 `/mnt/userdata/plugins`；面包屑/上一级、上传/下载、新建文件夹/重命名/删除、文本编辑；两级进度条=整分区/当前目录占用组合，悬停高亮固定浮层且不改布局；文件夹计算大小）、闪存分区表列=设备/分区/容量（块数）/占总 NAND/使用率/剩余空间（块，1 位小数，不足 1 块显示 `<1块`）/挂载点/权限。
- **内存监控**：`plugin-mgr` 优先汇总 `/proc/<pid>/smaps` 的 **PSS**（共享页按比例计入，不重复统计），无 smaps/Pss 时回退 `/proc/<pid>/stat` RSS；`/api/list` 中每插件返回 `mem_kb`/`procs`/`mem_mode`（`pss` 或 `rss`）。当前设备实测 `mem_mode=pss`：SSH ~212 KiB、web ~184 KiB、wifi ~112 KiB、adb ~507 KiB（含包装 shell 与 adbd 同会话 3 个进程）；`/api/system` 提供 total/free/buffers/cached/avail/used/Swap + `anon/shmem/slab/sreclaim/sunreclaim/kernel_stack/page_tables`。
- **预置包**：`release/packages/{wifi,ssh,adb,web}.xil` + `checksums.txt`（`tools/build/make_plugin_packages.py` 生成；版本：wifi v4 / web v9 / adb v2 / ssh v1）。SSH `run.sh` 使用 `/tmp/run/dropbear.pid`，WIFI 插件清单 `cfg=1` + `cfg_default=default.cfg`，`run.sh` 设置 `WM_WPA`/`WM_UI` 并启动 `wifi-manage`；`wifi-manage`（98,568 B，MD5 `f9ecd1df0b492d5f1677a067c8bb3cff`）启动时对 `/dev/wifi_device` 执行 `ioctl(fd, 1UL, 0)` 创建 `wlan0`/`wlan0-vxd`，读取 `$PLUGIN_CFG` 本地配置（`/mnt/userdata/plugins/wifi.cfg`），配置有效时启动 `wpa_supplicant`（nl80211）；`ip_mode=dhcp`（默认，缺省即 DHCP）启动 `udhcpc`，`ip_mode=static` 首次关联完成后用 AF_PACKET ARP Probe 检测目标 IP 是否已被局域网其他主机占用：无冲突则配置静态 IPv4/掩码/网关/DNS（DNS 留空默认用网关），冲突且 `conflict_fallback=1`（默认）时本次运行自动回退 DHCP，`conflict_fallback=0` 则仍强制静态 IP；`wifi-manage --check` 支持校验静态配置；未配置/配置无效时仍以无 network 的扫描配置保持 `wpa_supplicant` 运行，供 Web 扫描附近 WiFi；内置 HTTP/UNIX socket 服务（`/tmp/run/plugin-wifi.sock`）提供 `ui.html`、`/api/scan`（监听 `CTRL-EVENT-SCAN-RESULTS` 等待扫描完成，双遍扫描合并 + 90 秒最近结果缓存，扫描期间返回 `scanning:true`，完成后返回完整稳定列表）与 `/api/status`（读取 wpa STATUS/SIGNAL_POLL、接口 IP/掩码/网关、进程状态与 `/proc/net/dev` 流量计数，返回 configured/config_ssid/wpa_state/ssid/bssid/freq/signal/ip/gateway/rx_bytes/tx_bytes/rx_packets/tx_packets/wpa_running/udhcpc_running/ip_mode/ip_source/static_ip/static_netmask/static_gateway/static_dns/conflict_fallback/static_conflict/static_fallback_active/mac 等；`mac` 通过 `SIOCGIFHWADDR` 读取 `wlan0-vxd` 本机 MAC）；WIFI 包内另含 `panel.js` 9,775 B（右上角状态图标 + 悬浮连接信息/地址来源/MAC 地址/流量卡片，鼠标可移入驻留）与 `ui.html` 20,161 B（配置表单、静态 IP/冲突回退、当前连接状态与本机 MAC 提示、扫描列表）；WiFi 日志统一合并到 `/tmp/log/plugin-wifi.log`（wifi-manage + wpa_supplicant + udhcpc，面板“日志”可见）。ADB 插件 `run.sh` 为日志包装脚本（883 B）：记录启动、`/dev/android_adb` 状态、USB gadget 状态变化、停止/退出日志到 `/tmp/log/plugin-adb.log`，并把 adbd 自身 `/tmp/adb.log` 软链到该日志（adbd stdout/stderr 静默）；ADB 包内 `LIB/libnvram.so` 为 `src/adb_libnvram_stub.c` 编译的内存版属性桩（2,156 B），替代原厂依赖 NV 服务消息队列的库，解决 adbd 启动阻塞导致的 `offline`；`web.xil` 内 `webd` 96,824 B（MD5 `65c6713295291f84b65a3da4cebf1bb9`）提供配置/文件管理/文件夹大小、目录占用、mtd `blocks`、`/api/panel/<id>.js`、自动启动切换与通用插件 UI 代理 API。

### 可选插件：FRPC 客户端（TCP 反向代理）

- **定位**：独立可选插件（`frpc v1`），**不纳入默认固件**（rootfs / 默认 userdata JFFS2 / v10 整片镜像均不包含，未明确要求的新插件都不写入默认固件）；通过 Web 上传 `release/packages/frpc.xil` 或放入 `/mnt/userdata/plugins/frpc.xil` 后安装/启用，默认生成 401 B `frpc.cfg` 模板。
- **实现**：因官方 frpc 为 Go 静态二进制（约 10MB+）而插件包上限 2 MiB、userdata 仅余约 2.4MB，本插件用 C 实现（`src/frpc/frpc.c`、`frpc_crypto.c`、`frpc_yamux.c`、`frpc.h`；预编译 `resources/prebuilt/frpc` 112,668 B，MD5 `18fb046e92fde276c801776b3daa05ed`，SHA-256 `650fa08e494b4ceacbf3a5c4b7394cd1a8f560fb6cc5b951ae4d7b7ec6c2dca8`），协议对齐 fatedier/frp v0.61–v0.72 的默认 wire protocol v1：
  - Login/LoginResp 明文握手后，控制通道使用 AES-128-CFB（key=PBKDF2-SHA1(token, salt=`frp`, iter=64, 16B)，双向各自随机 16B IV 前缀），`privilege_key=MD5(token+timestamp)`。
  - 支持 `tcp_mux=1`（默认，内置最小 yamux 客户端，兼容 frps 默认 transport.tcpMux=true）与 `tcp_mux=0`（独立 TCP work connection + 30s Ping/90s Pong 心跳）。
  - 仅支持 TCP 代理（最多 8 个映射，INI 风格配置 `[common]` + `[name]` 每节 `type=tcp`、`local_ip`、`local_port`、`remote_port`，以及 `server_addr`、`server_port`、`token`、`tcp_mux`）；自动重连（1s 起指数退避至 30s）；`frpc --check <cfg>` 可离线校验配置。
  - **限制**：使用明文传输，不支持 TLS（配置 `tls_enable=1` 会报错；frps 需保持默认 `transport.tls.force=false`）；不支持 `use_encryption`/`use_compression`、UDP、HTTP/HTTPS vhost、STCP/XTCP 或 visitor 模式。`tcp_mux` 必须与 frps 的 `transport.tcpMux` 一致。
  - 插件内置 UNIX socket 服务（`/tmp/run/plugin-frpc.sock`）提供 `ui.html` 表单设置（服务器/端口/Token、TCPMux、动态 TCP 映射增删、校验、保存/保存并重载）、`/api/status` 与 `/api/health`；`panel.js` 在面板右上角显示 FRP 状态图标与悬浮卡片（服务器、Run ID、活动连接、映射状态/错误）；日志在 `/tmp/log/plugin-frpc.log`。
- **包与校验**：`release/packages/frpc.xil`（v1，**72,958 B**，MD5 `eab421f98e9a431643d43349479d5e08`，SHA-256 `2d65389a58e48ba968f408bd7c8dd9d4d708259ffcf1d194ace74ca98ad7f7ed`；含 `frpc` 112,668 B、`ui.html` 14,529 B、`panel.js` 7,518 B、`default.cfg` 401 B、`run.sh` 71 B），`xil_pack.py verify` 通过。
- **实机验证（2026-12-25）**：使用官方 frp v0.61.1 的 `frps`（源码用 Go 1.22.12 构建，运行于 PC，经 PC 侧 Node TCP 中继转发，设备通过 RNDIS 连接中继）实测：`tcp_mux=1` 与 `tcp_mux=0` 均可登录并注册 TCP 映射；经 frps 远端端口访问设备 `127.0.0.1:80`（返回 `{"ok":true,"service":"webd"}`）与 `127.0.0.1:22`（返回 Dropbear SSH banner）正常；1 MiB 双向回显及 4 路 128 KiB 并发回显全部一致（覆盖 yamux 流控与并发）；重启 frps 后自动重连并恢复映射；`tcp_mux=0` 下等待超过 90 秒仍在线（Ping/Pong 心跳正常）。另通过设备 `plugin-mgr ctl install` 实际安装为可选插件并验证插件列表、`/tmp/run/plugin-frpc.sock` 的 `/ui.html`、`/api/status`、`/api/health`、`plugin-mgr ctl reload frpc` 与日志；测试后曾将 `frpc.cfg` 恢复为 401 B 未配置模板并保留插件运行（`frpc v1` running，PSS 约 132 KiB）；当前设备保留可选 `frpc.xil` v1 并已通过新自动启动联动启用运行（`frpc=1:1`，`frpc.cfg` 229 B 用户配置保留），四个默认插件运行。离线预览 `docs/plugin-web-preview.html` 已加入可选 frpc 演示、自动启动滑动开关/联动与 Luminous 个性化签名（177,088 B，MD5 `d437cbb3cbf68d388e392ecce607ae22`）。

## 软件重启进 BootLoader（19D2:0256，无需短接）

- zloader 第 3 字节 = `0x58`（v10 沿用 v9）使每次冷启动先枚举 `19D2:0256` 约 **8.1 秒**，PC 不接管则自动进入正常 Linux（`19D2:0581`，`http://10.11.11.1/`；USB 描述符 `iProduct=Luminous R1869Y`、`iManufacturer=Luminous`、`iConfiguration=Luminous R1869Y Composite`，主机名 `luminous-r1869y`）。Linux 内核写保护 mtd0/mtd2（EROFS），只能经恢复平台修改。
- 一键进入恢复平台：`cd tools\flash; python .\boot_to_bootloader.py --host 10.11.11.1`（先起监听 → SSH `sync; reboot -f` → 8 秒窗口下载 `openloader.bin`+`u-boot-diag.bin` 到 RAM → Web Failsafe `http://10.11.11.1/`）。`--wait-only` 仅监听；偶发下载后 RNDIS 未枚举时冷插拔重试。
- 恢复无窗口正常启动（可选）：恢复平台下 `python .\zloader_usb_boot.py restore` 写回 `release/v10/mtd0_v10_table_orig.bin`（0x5A）；`enable` 再开启。不要调用恢复平台 `/backup?part=zloader`（会挂起）。

## 恢复平台（R1869Y 专用 Web Failsafe v8）

`tools/flash/u-boot-diag.bin`（**P2：117,608 B，MD5 `fb153c6692bbaf03e48c48d8971d0289`**）由 BootLoader 下载到 RAM 运行，不写 Flash；设备 IP `10.11.11.1`，DHCP 池 `10.11.11.100~200`，RNDIS `0D00:0721`；页面保留固件刷写/备份/闪存分区。PC RNDIS 网卡固定静态 `10.11.11.100/24`（无网关）。

- 已知限制：`/flash_chunk` 幂等缓存只按 `mode/地址/长度` 判断，连续刷写同尺寸 rootfs 会被误判重试；`flash_rootfs_chunk.py` 已改为两遍 multipart：`mode=erase`+`len` → `mode=write`+数据块，并回读 `/backup?part=rootfs` 校验。
- **P2 默认恢复平台**：**117,608 B**（128K 余 **13,464 B**；160K 余 46,744 B），MD5 `fb153c6692bbaf03e48c48d8971d0289`，SHA-256 `c117ef63f7ed73fa45118faac29c4ee9d1db9881364bf25b8d3f41345b751c80`（同 `backup/recovery-p2/u-boot-diag-p2.bin`）；用极简 first-fit 分配器替换 dlmalloc，保留全部 `printf/vprintf` 日志并直写 PL011 `uart1 @ 0x1408000`（沿用 DTS `skip-init`，无额外日志缓冲/Web 日志接口），去掉通用 console/stdio/DM serial 栈、`exports/jumptable` 与 display 初始化；所有 Failsafe 路由/页面不变，`.rel.dyn` 0 字节；已通过 BootLoader 下载到 RAM 实测（Web Failsafe 约 0.5s 就绪、最终 v10 动态分区表、页面 gzip、120 次 GET 无错、只读备份全通过，raw 切片与各分区逐一一致，**未写 Flash**）。P2 刷写路径尚未实测；详见 `docs/NOTES-启动链踩坑记录.md` 11.20、`backup/recovery-p2/build-info.txt`。
- 旧版 P0/P1 候选、旧恢复 U-Boot 备份以及历史版本镜像（v6–v9）已清理，仅保留当前 P2 与 `backup/` 原厂备份。

## 刷机与回滚

- 整片刷写：BootLoader/恢复平台就绪后在 `tools\flash` 执行 `python .\flash_full.py`（默认 `release/v10/flash_v10_full_8MiB.bin`，MD5 `7299a92e…`，最终布局 mtd4 576K + mtd5 3488K/109 块 @0x498000，无间隙），写后彻底拔掉 USB 等 2 秒再插回冷启动（userdata 为预置默认镜像：自带 ssh/web/wifi/adb 四个 `.xil`（web v9）与 `wifi.cfg`；首启自动播种页面与 `/mnt/userdata/plugins/web.xil`，默认四个插件即自动运行）。
- 仅刷 rootfs：恢复平台下 `python .\flash_rootfs_chunk.py`（默认 `release/v10/mtd4_rootfs_clean_576k.bin`，MD5 `9490b0e4…`，589,824 B = 576K）；本轮已用此方式仅刷最新 rootfs 并回读校验通过（`ROOTFS_VERIFY_OK`，erase 1920 ms、write 1700 ms；冷启动 `.web_seeded` 自动升级为 `6987124d794fa5dcb6bdead4226ec136`，web v9、自动启动联动、顶部徽章移除/导航不换行、USB 标识与主机名均生效，userdata 保留），不改分区表/userdata/zloader，写后需冷插拔。**v10 最终分区表**：mtd4 576K/18 块 @0x408000 + mtd5 3488K/109 块 @0x498000（原 64K 间隙并入 userdata）；mtd0 最终表（MD5 `c3df06b2…`）经恢复平台 `/upload zloader` + `/flash_step` 写入（erase 132 ms / write 69 ms），userdata 旧 3424K JFFS2 内容 + 末尾 2 个 cleanmarker 块组成 3,571,712 B 迁移镜像（MD5 `ee9ed162…`），先以 `/flash_chunk part=raw` 在偏移 `0x498000` 擦除并回读校验一致，再写新 mtd0；冷启动 `/proc/mtd` 确认 mtd4=00090000、mtd5=00368000。仅刷 rootfs 时，新 boot 脚本会按版本化种子自动更新 `srv/web` 与 `web.xil`（旧 `.web_seeded` 标记自动升级），保留 `wifi.cfg`/`.web.auth` 等 userdata 数据。
- 原厂回滚：整片刷写 `backup/flash_full_8MiB.bin`（MD5 `f91bf33deebb8aa4d829de8142f9e551`）。
- 历史版本 v6–v9、旧版 576K/3424K 回滚包及旧恢复平台备份已清理；`backup/` 是唯一保留的原厂回滚来源。

## 使用插件与 Web 管理

- **PC 侧网络**：RNDIS 网卡（以太网 7）静态 `10.11.11.100/24`（无网关）；浏览器 `http://10.11.11.1/`（端口 80）；SSH `admin@10.11.11.1`（默认密码 `r1869y`）。
- **Web 管理**：上传 `.xil` 或拖到插件列表首次安装（自动启用）；更新已运行插件（上传/替换 `.xil` 或修改 `.cfg`）后列表显示“磁盘有更新”，点操作列“重载”或详情“重载到最新版”生效，失败自动回滚。
- **Web 插件设置**：列表**操作列**的齿轮“插件设置”按钮（本地包且含 `ui.html` 或 `cfg=1`）或详情弹窗“插件设置”都可打开。带 `ui.html` 的插件（当前为 `wifi`）由面板动态加载插件自带界面：面板通过通用代理 `/api/plugin/<id>/...` 读取插件的 `ui.html` 并反向代理其本地 API（`/tmp/run/plugin-<id>.sock`），新增插件界面无需改动面板服务；WiFi 界面提供 SSID / 密码 / 加密方式 / 隐藏 SSID 与“搜索附近 WiFi”扫描列表，点击 AP 自动填入 SSID 与加密方式；状态卡片已从设置弹窗移除，改由右上角 WiFi 图标悬浮卡片展示。“保存”只写入 `/mnt/userdata/plugins/wifi.cfg` 并标记更新，“保存并重载”立即重启插件应用配置。其他 `cfg=1` 插件显示通用文本编辑器（须保持 `key=value` 文本）。配置只存在设备本地。
- **Web 访问认证与安全**：Web 控制台与 API 需管理密码登录（默认密码 `r1869y`，自动生成加盐 SHA-256 密码文件 `/mnt/userdata/srv/.web.auth`；隐藏文件，不在文件管理显示）；登录后下发 HttpOnly + SameSite=Strict 的 Session Cookie（12 小时，无状态签名，webd 重载/重启后保持登录，改密后旧会话失效）。`/api/health`、`/api/session`、`/api/login`、`/api/logout` 公开，其余 `/api/...` 未登录返回 401 JSON。**登录页在密码仍为默认值时自动预填并提示 `r1869y`（可直接点登录），修改密码后 `/api/session` 返回 `default_password:false`，登录页不再显示/预填默认密码**。头部顶部右上角锁图标提供“修改登录密码”、独立退出图标提供“退出登录”（带确认框，清除 Session Cookie 并回到登录页），帮助窗口同步保留两项入口（`POST /api/password` 校验原密码并轮换 Cookie）；首次启动/忘记密码可在 SSH 删除 `.web.auth` 后重启恢复默认密码。
- **Web 插件热更新体验**：`POST /api/action` 对 `web` 的 `reload`/`restart` 先返回 JSON 再由分离子进程延迟 350ms 触发 `plugin-mgr ctl`，避免响应被自杀截断；前端显示“Web 服务正在重启…”遮罩，每 350ms 轮询公开的 `/api/health`，新 webd 就绪后自动刷新页面，超时 25 秒后给出刷新按钮。
- **Web 文件管理**：顶部“文件管理”选单默认进入 `/mnt/userdata/plugins`（面包屑 `userdata / plugins`），可点 `userdata` 回到根目录管理 `cache`/`etc_rw`/`plugins`/`srv`/`var`；支持面包屑/上一级、上传（≤2 MiB，同名确认覆盖）、下载、新建文件夹、重命名、删除（递归，需确认）、文本编辑（≤64 KiB）和文件夹行计算器图标递归统计大小。顶部两条图：用户存储（整分区，`statvfs` 含全部目录和 JFFS2 开销）与当前目录占用组合（分段悬停/聚焦高亮并固定浮层显示名称/大小/百分比、联动列表行背景高亮且不改布局；目录分段可点击进入）。修改 `plugins/*.xil` 或 `*.cfg` 后插件列表会标记“磁盘有更新”，重载后生效。
- **userdata 目录说明**：`cache` 可清空（启动重建，`cache/<id>` 为插件缓存配额 128 KiB）；`var` 可清空（启动重建）；`etc_rw` 是内核 NV 运行/备份状态（`etc_rw/psnv/rw_work`、`rw_backup` 各 160,544 B 及标志文件），**不要删除**；`srv` 存 `web/` 前端三文件与 `.web_seeded`，可删 `web` 回退只读兜底或删 `.web_seeded` 让下次启动重播种；`plugins` 存插件包与配置，**不要删除**。
- **SSH 命令行**：
  ```sh
  /usr/sbin/plugin-mgr ctl list
  /usr/sbin/plugin-mgr ctl status ssh
  /usr/sbin/plugin-mgr ctl install /mnt/userdata/plugins/ssh.xil
  /usr/sbin/plugin-mgr ctl reload ssh
  /usr/sbin/plugin-mgr ctl restart ssh
  /usr/sbin/plugin-mgr ctl stop|start|disable|enable|scan|uninstall ssh
  /usr/sbin/plugin-mgr ctl log ssh 4096
  /usr/sbin/plugin-mgr pkg verify /tmp/ssh.xil
  /usr/sbin/plugin-mgr pkg unpack /tmp/ssh.xil /tmp/ssh-out
  ```
- **本地插件包**：当前设备已预置 `ssh.xil` / `adb.xil` / `wifi.xil` / `web.xil` + `wifi.cfg` 于 `/mnt/userdata/plugins/`；新设备可经 Web 上传 `.xil`，或 SSH 复制到该目录后 `sync`/重启或 `plugin-mgr ctl scan`。USB 只枚举 RNDIS + ADB，Windows 不再出现 `F:` 盘（无 mass_storage）。
- **WiFi**：连上 WiFi 后，Web 面板右上角（“设备在线”与刷新图标之间）显示 WiFi 状态图标；鼠标悬浮或键盘聚焦弹出详情卡片，显示 SSID、IP、地址来源（静态 IP / DHCP / DHCP 冲突回退）、MAC 地址、网关、信号 `dBm`+百分比、信道/频率、BSSID、实时下行/上行速率与累计收发流量（每 2.5 秒刷新），鼠标可移入浮层驻留/复制信息，移出后延迟关闭；点击图标打开 WiFi 设置。设置界面（`ui.html`）包含 SSID/密码/加密方式/隐藏 SSID 表单、“搜索附近 WiFi”选 SSID、IP 获取方式（自动 DHCP / 静态 IP）及静态 IP 地址/子网掩码/默认网关/DNS（多个用空格分隔，留空默认用网关）、勾选“静态 IP 冲突时自动改用 DHCP 获取地址”（默认勾选）和当前连接 IP/地址来源/本机 MAC 提示。WiFi 插件“日志”面板显示 wifi-manage + wpa_supplicant + udhcpc 合并日志；ADB 插件“日志”面板显示启动/USB 状态/停止日志。`wifi-manage` 自动创建 `wlan0`/`wlan0-vxd` 并监管 `wpa_supplicant`（nl80211）；DHCP 模式监管 `udhcpc`，静态模式首次关联后先做 ARP 冲突探测再配置静态 IPv4，冲突时按 `conflict_fallback` 自动回退 DHCP（本次插件运行期间生效，重载 WiFi 插件或重启后重新探测）；未配置时保留无 network 的扫描用 `wpa_supplicant`（不启动 `udhcpc`），默认模板（251 B）只有注释头与静态 IP 示例。
- **ADB**：PC 侧 `adb devices -l` 显示 `0123456789ABCDEF device`，`adb -s 0123456789ABCDEF shell` 可直接获得 root shell（本地 `adb.xil` 自动加载）。
- **PC 打包**：`python tools\xil_pack.py pack .\myplugin -o myplugin.xil [--cfg --cfg-default default.cfg] [--no-compress]`；`verify/inspect/unpack/list` 见 [docs/XIL-PACKAGE-FORMAT.md](docs/XIL-PACKAGE-FORMAT.md)。

## 重建镜像

```powershell
cd tools\build
# 修改 src/web/ 后重打压缩包（需 Node + Terser、Python minify-html）：
python .\pack_web.py --terser <terser bin>
python .\make_plugin_packages.py     # 重新生成 release\packages\*.xil（含可选 frpc.xil；默认固件仍仅 4 个默认插件）
python .\make_rootfs_v3.py           # 设置 ZIG=zig.exe 会重编 plugin-mgr/webd/init
python .\build_v10_images.py
python .\preview_web.py
```
输出：`make_rootfs_v3.py` 生成中间 rootfs 到 `build/out/`，`make_plugin_packages.py` 生成 `.xil` 到 `release/packages/`，`build_v10_images.py` 生成最终 v10 整片/分区镜像到 `release/v10/`，`preview_web.py` 生成 `docs/plugin-web-preview.html`（当前 177,088 B，MD5 `d437cbb3cbf68d388e392ecce607ae22`，mock 中额外演示可选 frpc 插件、自动启动滑动开关/联动与 Luminous 个性化签名）。重建 v10 所需的基准输入（mtd0 v9 表、mtd1/mtd2/mtd3）存放在 `resources/inputs/v9_base/`，不再依赖 `firmware/v9/`。`make_rootfs_v3.py` 每次运行 `/etc/shadow` 随机 salt 会改变 rootfs md5（密码仍 `r1869y`）；最新离线 rootfs md5 `9490b0e43e1aadfe74a2993e90544eba`（`mtd4_rootfs_clean_576k.bin`，SquashFS 577,536 B / 564.0 KiB / 97.9%，0xFF 余量 12 KiB）。`build_v10_images.py` 把 mtd0 表 rootfs 条目缩为 0x090000、userdata 条目改为 0x498000/0x368000，并通过 `make_userdata_jffs2.py` 生成预置 4 插件 + `wifi.cfg` 的 3488K/109 块 userdata 默认 JFFS2（不包含 frpc；新插件未明确要求不得写入默认固件）。最新离线 `release/v10`（web v9 + wifi v4 版）：rootfs `9490b0e4…`（含版本化 Web 种子同步 boot、plugin-mgr 108,560 B MD5 `1e1985a3…`（自动启动启用联动）、webd 96,824 B、web.xil v9 种子、USB 描述符 `Luminous R1869Y` 等、主机名 `luminous-r1869y`、`init_v3` 38,464 B MD5 `57b0baa5…`）、默认 userdata `0da0beb1…`、整片 `7299a92e…`（userdata 内置 web.xil v9、wifi.xil v4 与 251 B `wifi.cfg` 模板）。设备此前已依次仅刷旧 rootfs `16110292…`/`6db3247b…`（web v6）/`7533dd6b…`（web v8 + Luminous 签名）并冷启动验证通过；**本轮已将最新 rootfs `9490b0e4…` 仅刷入设备并冷启动验证**：mtd4=00090000、`ROOTFS_VERIFY_OK`（erase 1920 ms / write 1700 ms），`.web_seeded` 自动从 `4e4a9552…` 升级为 `6987124d794fa5dcb6bdead4226ec136`，`srv/web` 与 `web.xil` 自动升级到 v9，顶部 Luminous 徽章已移除、导航/状态文字不换行；`plugin-mgr ctl list` 显示 web v9 running、ssh v1 / wifi v4 / adb v2 running；实测 `ctl autostart frpc 1` 将原禁用 frpc 启用并启动（`frpc=1:1`，running pid 748，PSS ~136 KiB）；`hostname=luminous-r1869y`，USB sysfs `iProduct=Luminous R1869Y`、`iManufacturer=Luminous`、`iConfiguration=Luminous R1869Y Composite`，`state=CONFIGURED functions=rndis,adb`；`wifi.cfg` 125 B `04ef3086…`、`.web.auth`（`default_password:false`）与 `frpc.cfg` 229 B 均保留。**最新离线 rootfs `9490b0e4…` 已刷入设备；默认 userdata `0da0beb1…` 与整片 `7299a92e…` 未刷入设备。** 项目目录已精简为标准布局：`src/`（固件 C + `src/frpc/` + `src/web/` + `src/plugins/<id>/` + `src/recovery/`）、`resources/`、`tools/`、`release/`、`backup/`、`docs/`、`build/`（gitignore）；默认插件版本 wifi v4 / web v9 / adb v2 / ssh v1，可选独立插件 frpc v1（不纳入默认固件），版本递增规则见 `docs/XIL-PACKAGE-FORMAT.md` 第 4 节。

## 已知遗留问题

- USB 只保留 `rndis,adb`，Windows 不再出现 U 盘 `F:`；插件包与配置全部通过设备本地 `/mnt/userdata/plugins/` 和 Web 管理；旧 `srv/packages`/`srv/plugins` 已移除（boot 会清理空的遗留 `srv/plugins`）。
- WiFi 仅 STA 模式（2.4GHz，`wpa_supplicant` nl80211 + DHCP/静态 IPv4）；插件设置界面由 WIFI 插件 `ui.html` 提供，覆盖 `ssid/password/key_mgmt/hidden/ip_mode/ip/netmask/gateway/dns/conflict_fallback` 与附近 WiFi 扫描选 SSID，悬浮卡片与设置状态行显示本机 WiFi MAC（`/api/status` 的 `mac`）；静态 IP 冲突探测在插件启动首次关联成功后进行，冲突回退 DHCP 在本次插件运行期间保持，重载 WiFi 插件或重启后重新探测；连接信息/流量由 `panel.js` 通过通用扩展 API 在右上角悬浮展示，复杂配置可直接通过文件管理编辑 `wifi.cfg` 或扩展 `ui.html`/`panel.js`；默认模板 251 B（仅注释与静态 IP 示例）。固件默认 userdata 已预置 `adb.xil`/`ssh.xil`/`web.xil`/`wifi.xil` 与 `wifi.cfg`，首次烧录整片后四个默认插件自动加载，无需手工上传。
- Web 配置编辑上限 8 KiB；保存只标记磁盘更新，需点击“重载/保存并重载”才生效。
- 文件管理范围限定 `/mnt/userdata`（不含 rootfs、`/tmp`、`/etc`）；上传单文件 ≤2 MiB，文本编辑 ≤64 KiB，目录删除递归且不可恢复；Web 控制台与 API 现要求管理密码登录（默认 `r1869y`，可改密/退出；明文 HTTP 仅用于 RNDIS 私有网段）。**不要通过文件管理删除 `etc_rw`、`plugins` 或整个 `srv`**（分别保存 NV 状态、全部插件包、Web 页面/首启标记）。
- 插件临时/缓存目录 `/mnt/userdata/cache/<id>` 配额 128 KiB（每约 1 秒检查，超限删最旧文件）；运行内存不设硬 128 KiB 上限，按插件自身设计使用（当前内存统计优先 PSS，不可用时回退 RSS）。
- 顶部“用户存储”是 mtd5 整分区 `statvfs` 已用（含全部目录、压缩差异与 JFFS2 开销），不等于当前目录文件总和；当前目录占用组合条只统计当前目录（目录递归求和）。
- 设备无 RTC，文件修改时间按设备当前时钟显示（本次运行 UI 显示 1987-11-02 UTC；旧文件为 2000-01-01），仅作参考；上传/编辑/删除等操作不依赖时间。
- 整片刷写写入的 userdata 默认 JFFS2 镜像已包含 `adb/ssh/web/wifi.xil` 与 `wifi.cfg`，首启自动播种 `web.xil`/页面到 `/mnt/userdata/plugins`、`/mnt/userdata/srv/web`；仅刷 rootfs 时保留现有 userdata，但新 boot 脚本会用版本化 MD5 种子标记（`.web_seeded`）对比 rootfs 内的 `/usr/share/web/*` 与 `web.xil`，不同则自动更新它们（不影响 `wifi.cfg`/`.web.auth`）。
- 旧版 U 盘模板（`templates/`）、`make_usbdisk_v3.py` 及相关旧版数据已清理；v10 仅使用本地插件目录 `/mnt/userdata/plugins`。
- `web.xil` 自身重载/重启：webd 先响应再延迟 350ms 重启，前端显示重启遮罩并轮询 `/api/health`，恢复后自动刷新页面；Web 临时文件位于内存 `/tmp`。
- BootLoader 8 秒窗口每次开机存在；关闭需 `zloader_usb_boot.py restore`。
- 恢复平台 `/flash_chunk` 缓存键已包含内容 MD5 + optional nonce（`flash_rootfs_chunk.py` 每次发送随机 nonce）；`/backup?part=zloader` 仍会挂起，不要调用。
- v10 最终布局：mtd4 576K/18 块 @0x408000 + mtd5 3488K/109 块 @0x498000，原 64K 间隙已并入 userdata，6 个分区连续占满 8MiB；旧 3424K userdata 内容 + 末尾 2 个 cleanmarker 块迁移并冷启动验证通过（旧版迁移/回滚包已清理）。mtd3 imagefs 98.9% 已无完整空闲 GC 余量（仅余约 1.3 块），未缩小。

## 安全提示

`backup/` 是原厂固件唯一回滚来源，请勿覆盖或删除。
