# 后续待办事项（TODO）

> 当前主线：v10 已完成离线构建与 rootfs 刷写（自定义 `.xil` 插件包 + 本地 `.cfg` 与 Web 配置/重载 + 取消 U 盘 mass_storage + 插件目录 `/mnt/userdata/plugins` + cache 128 KiB 配额 + WiFi/ADB/SSH 可用 + Web 控制台重做（双环图/操作列设置/文件管理默认 plugins/整分区与目录占用条+高亮/文件夹算大小/闪存分区新列）+ mtd4 缩为 576K/18 块、64K 间隙并入 userdata（mtd5 3488K/109 块 @0x498000，分区连续占满 8MiB）并改 mtd0 分区表）；**路线 A（设备端自动进入恢复平台/改启动链）暂缓**，需要重启此方向时从这里继续。
> 记录时间：2026-12-24
> 2026-12-24 更新：面板改为通用插件设置界面机制——插件包根目录含 `ui.html` 即动态显示“插件设置”，面板只提供 `/api/plugin/<id>/...` → `/tmp/run/plugin-<id>.sock` 通用反向代理并由 iframe 加载插件自带界面；WiFi 设置表单与“搜索附近 WiFi 选 SSID”全部移入 `plugins/wifi/ui.html`，`wifi-manage` 内置 HTTP/UNIX socket 服务（`/ui.html` + `/api/scan`），未配置时保留扫描用 `wpa_supplicant`；离线构建、插件包/预览、设备 RAM 实测与 userdata 热更新实机验证均通过（未刷 rootfs/分区表/整片）。扫描刷新稳定性修复：`wifi-manage` 用 `ATTACH` 等待 `CTRL-EVENT-SCAN-RESULTS`（避免拿到半截结果）+ 双遍扫描合并 + 90 秒最近结果缓存；`wifi.xil` 468,486 B（MD5 `e9f66cfa686c492a00712c5d22cec45f`）已热更新并验证。
> 2026-12-24 更新 2：面板移除“来源”列/“筛选插件来源”下拉/详情“来源”行（全部本地包）；新增 `tools/build/make_userdata_jffs2.py`，把 `adb/ssh/web/wifi.xil` + `wifi.cfg` 预置进 v10 默认 userdata JFFS2（`mtd5_userdata_default_3488k.bin`，MD5 `b2f07d9f…`），整片镜像 MD5 `96aa8e36…`、rootfs MD5 `aefe2f45…`；设备内核 jffs2 为 MTD-only，/tmp loop 挂载不可用（EINVAL）；已整片刷入新 release/v10 并冷启动验证 JFFS2 正常挂载、四默认插件自动 running、新面板与 WiFi 扫描正常。
> 2026-12-24 更新 3：WiFi 设置界面新增连接状态卡片 + `/api/status`（wpa STATUS/SIGNAL_POLL + 接口 IP/掩码/网关/进程状态）；WiFi 日志合并到 `/tmp/log/plugin-wifi.log`；ADB `run.sh` 日志包装脚本记录启动/USB 状态/停止并软链 `/tmp/adb.log`。新包 wifi.xil 482,624 B（`407decb6…`）、adb.xil 52,029 B（`d47820ad…`），面板 style.css `bfee0512…`；已热更新设备 userdata 并重载 wifi/adb（保留 wifi.cfg/rootfs）；release/v10 离线重建（rootfs `76b4c09e…`、默认 userdata `e00217c2…`、整片 `50450615…`）尚未刷入设备。
> 2026-12-24 更新 4：新增通用插件界面扩展：插件包根目录 `panel.js` 经 `GET /api/panel/<id>.js`（webd 直接读暂存文件）由面板以通用 API 执行，支持挂载 `header-left/header-right/plugins-bar/files-bar/page-top/page-bottom/footer` 槽位或任意 CSS 选择器、注入样式/监听事件/清理/打开设置；后续插件均沿用此方式，面板不含插件专属逻辑。WiFi 新增 `panel.js`：连上后在右上角显示图标，悬浮卡片展示 SSID/IP/网关/信号/信道/BSSID/实时速率/累计流量且鼠标可移入驻留，点击打开设置；WiFi 设置 `ui.html` 移除状态卡片；`/api/status` 增加 `/proc/net/dev` 的 `rx_bytes/tx_bytes/rx_packets/tx_packets`。新包 wifi.xil 484,160 B（`168a47ce…`，wifi-manage 89,488 B `18036a84…`、panel.js 9,350 B、ui.html 14,062 B）、web.xil 47,449 B（`d5d3b4a4…`，webd 86,292 B `0ecbf4d9…`）、adb.xil 52,029 B 不变；plugin-web.zip 26,477 B（`1d503649…`）；离线预览 130,973 B（`a42fa934…`）。release/v10 离线重建：rootfs `0a0b6200…`、默认 userdata `1730f9ba…`、整片 `bb8db569…`（尚未刷入设备）。已通过 ADB 热更新设备 userdata：`wifi.xil`（484,160 B，`168a47ce…`）、`web.xil`（47,449 B，`d5d3b4a4…`）与 `/mnt/userdata/srv/web/{app.js,index.html,style.css}`，保留 `wifi.cfg`（125 B，`04ef3086…`）与旧 rootfs；重载 web/wifi 后实机验证右上角 WiFi 图标、悬浮卡片驻留/连接信息/实时速率与累计流量、点击打开设置及无状态卡片的设置弹窗均正常，控制台 0 错误。
> 2026-12-25 更新 5：项目目录整理为标准开发布局——`src/`（固件 C 源码与 `web/`、`plugins/` 子目录）、`src/web/`（控制台前端）、`src/plugins/<小写 id>/`（wifi/web/ssh/adb）、`resources/`（vendor/prebuilt/inputs/overlay/sqfs-ng）、`recovery/`（恢复平台源码）、`tools/{build,flash}/`、`release/packages/`（`.xil` 产物）、`build/`（已 gitignore 的中间产物）、`release/v10/`（发布镜像）、`backup/`（分析产物）；旧 `tools/build/{src,web,vendor,prebuilt,inputs,overlay_v3,recovery-src,sqfs-ng,out,work}` 与 `plugins/{WIFI,SSH,ADB,packages}` 路径已全部迁移并更新脚本。插件开发规范新增强制版本规则：**每次修改插件必须提升 `PLUGIN.CFG` 的 `version=`，不得长期保持 v1**（见 `docs/XIL-PACKAGE-FORMAT.md` 第 4 节）；本次提升 wifi v2、web v2、adb v2（ssh 未改保持 v1）。重建产物：`release/packages` wifi.xil 484,160 B（`33749406…`）/ web.xil 47,449 B（`c4b3024f…`）/ adb.xil 52,029 B（`6a8a0fdd…`）/ ssh.xil 240,653 B；`resources/prebuilt/plugin-web.zip` 26,477 B（`1d503649…`）；离线预览 131,054 B（`b923285e…`）；`release/v10`：rootfs `51c16b9d…`、默认 userdata `822f4f7b…`、整片 `1ae8f95c…`（均未刷入设备；设备仍为上一轮热更新版本，保留 wifi.cfg/旧 rootfs）。
> 2026-12-25 更新 6：进一步精简顶层目录——全部发布产物统一收进 `release/`（`release/v10/` 发布镜像、`release/packages/` 的 `.xil` 包）；恢复平台源码从 `recovery/` 迁入 `src/recovery/`；分析/恢复记录从 `docs/artifacts/` 迁入 `backup/recovery-p2` 与 `backup/stock-uboot-re`（原厂备份文件保持不变）；顶层仅保留 `src/ resources/ tools/ release/ backup/ docs/ build/`。构建脚本与刷机默认路径同步更新：`build_v10_images.py` 直接输出 `release/v10/`，`make_plugin_packages.py` 直接输出 `release/packages/`，`flash_full.py`/`flash_rootfs_chunk.py`/`zloader_usb_boot.py` 默认使用 `release/v10/`。产物哈希保持不变：wifi v2 `33749406…`、web v2 `c4b3024f…`、adb v2 `6a8a0fdd…`、ssh v1 `d27745f5…`；rootfs `51c16b9d…`、默认 userdata `822f4f7b…`、整片 `1ae8f95c…`（尚未刷入设备）。
> 清理说明（2026-12-24）：firmware/v6–v9、旧版 out/rollback/work、tools/flash/legacy、旧版报告及旧恢复平台候选（P0/P1）已移除，仅保留 v10、backup/ 与默认 P2；下文涉及的旧路径均为历史记录。

## 1. 路线 A：设备端自动加载恢复平台（改启动链）【暂缓】

### 目标

不依赖 PC 后台守护或外接 USB Host，设备自身启动链在触发条件满足时，自动把恢复平台 `tools/flash/u-boot-diag.bin` 加载到 DDR `0x21DF0000` 并运行，进入 Web Failsafe（`http://10.11.11.1`）。尽量保留正常 Linux 启动能力，做成“正常启动 + 可触发进入恢复”的双启动；或明确接受一台专用恢复测试机。

### 已确认的结论与约束

- `19D2:0256` 是 BootROM 的 USB 下载模式：只等待 USB 主机发送 `openloader.bin` + `u-boot-diag.bin`，**不会执行或读取 Flash 里的代码**。把恢复包写进 Flash 不能实现“进入 19D2:0256 后设备自己加载”；该模式要自动化只能靠 PC/外接 USB Host 推送（路线 B/C，暂不选）。
- 设备端自动加载只能改正常启动链：`BootROM → mtd0 zloader (32K) → mtd2 stock U-Boot 2011.09 (160K) → Linux/v8`，即在 zloader / stock U-Boot 增加恢复分支，或重写一级加载器。
- 当前恢复平台：默认 `tools/flash/u-boot-diag.bin` 为 **P2：117,096 B**，MD5 `672b956964cb95ef737dd44a70364f93`（旧 P1 129,200 B `6b99f680…` 存 `tools/flash/legacy/u-boot-diag-129200-p1.bin` 与 `out/recovery-p1/`，旧 v8 172,472 B `cff88bfe…` 存 `tools/flash/legacy/u-boot-diag-172472-v8.bin`，P0 155,784 B 候选存 `out/recovery-p0/`）；裸 ARM 二进制，链接地址 `CONFIG_TEXT_BASE=0x21DF0000`，`_start` 位于偏移 0 的向量表；裁掉了 bootm/内核启动、CLI/命令、env、GMAC、通用 console/stdio/serial 栈等，P2 用极简分配器替换 dlmalloc 并保留 `printf → UART1(0x1408000)` 直写日志，原位运行后直接进 `failsafe_main()`（Web Failsafe）。
- 当前原厂 mtd2 stock U-Boot（160K）不是裸 U-Boot：文件前部含专有头部/封装（从偏移 `0x7c` 开始有非零专有数据，非标准 `u-boot.bin` 头），其加载格式、校验/解压/加密、加载与跳转地址均需逆向确认。
- zloader（32K）与原厂 stock U-Boot 均无源码；zloader 为原厂闭源二进制，mtd0 中同时含 v8 ZTE 动态分区表。
- v10 最终 8MiB 布局已排满，没有空闲分区：zloader 32K + nvrofs 32K SquashFS + uboot 160K + imagefs 3904K（122 块，JFFS2 合并节点）+ rootfs 576K（18 块）+ userdata 3488K（109 块，@0x498000）= 8192K，无未分配间隙。P1 恢复平台 129,200 B 可放入 **128K（4 个 32K 块：131,072 B，余 1,872 B）**；**P2 恢复平台 117,096 B 放入 128K 余 13,976 B**（160K 余 46,744 B），保守可留 160K/192K/256K。候选来源是再缩 userdata：3488K（109 块）→ 3360K（105 块）腾出 128K（recovery @0x7E0000–0x7FFFFF），或 → 3328K（104 块）腾出 160K（@0x7D8000–0x7FFFFF）、→ 3296K（103 块）腾出 192K（@0x7D0000–0x7FFFFF）、→ 3232K（101 块）腾出 256K（@0x7C0000–0x7FFFFF），需同步更新分区表、备份迁移 userdata 并验证插件/Web。
- 当前恢复 U-Boot 不支持启动 Linux；若 zloader 无条件启动恢复平台，设备会失去正常功能，只能当恢复专用机。
- BootROM pin2 短接进入 `19D2:0256` 是 SoC 固化通路，只要它保留，改启动链失败仍可用 BootLoader 重新刷写救砖（但每次写 Flash/分区/NV 前仍必须用 question 向用户确认）。

### 后续待办清单

- [x] **恢复平台 P0 去重定位离线精简 + RAM 实测（2026-12-24）**：去掉 `.rel.dyn`（16,496 B）并采用原位运行（`CONFIG_SKIP_RELOCATE=y` + `CONFIG_SYS_MALLOC_LEN=0x100000`）；源码改动已同步 `recovery/`；候选 `build/out/recovery-p0/u-boot-diag-p0.bin` 为 **155,784 B**（160K 余 8,056 B），MD5 `9418e9527c9002c5a9a87c0e9007c757`，`.rel.dyn` 0 字节且无重定位。已通过现有 BootLoader 下载到 RAM 实测（**未写 Flash**）：Web Failsafe 1 秒就绪、`/get_partitions` 返回最终 v10 表（rootfs 576K@0x408000 + userdata 3488K@0x498000）、页面 gzip/只读备份全通过。关键坑：32MB DDR 下原 4MB 堆覆盖原位镜像致首轮失败，缩为 1MB 堆并在 failsafe 限制上传窗口到镜像下方后通过；详见 NOTES 11.18 与 `out/recovery-p0/build-info.txt`。
- [x] **恢复平台 P1 精简 + RAM 实测（2026-12-24）**：在 P0 基础上禁用 GMAC、LMB、REGEX、OF_TRANSLATE；去掉 CLI/命令与 main_loop（`failsafe_main()` 直接启动并保留升级后复位）；环境子系统改为 ~80B 桩并移除 env callback；RNDIS 连接超时固定 60s；修复 `eth_set_current()` 无 env 时清空 usb_ether 的问题。候选 `build/out/recovery-p1/u-boot-diag-p1.bin` **129,200 B**（较 P0 -26,584 B；160K 余 34,640 B；**128K 余 1,872 B**），MD5 `6b99f680acc60668e5c2f816315641dd`，`.rel.dyn` 0 字节且无重定位；源码快照已更新 P1；RAM 实测通过（Web Failsafe 0.5s 就绪、最终 v10 动态分区表、页面 gzip/只读备份全通过），**未写 Flash**；详见 NOTES 11.19 与 `out/recovery-p1/build-info.txt`。
- [x] **恢复平台 P2 精简 + RAM 实测（2026-12-24）**：在 P1 基础上用 `common/mini_malloc.c` 极简 first-fit 分配器替换 dlmalloc；保留全部 `printf` 日志，底层改为 `common/silent_console.c` 直写 PL011 UART1（0x1408000，沿用 `skip-init`，无额外日志缓冲/Web 日志接口）；去掉通用 console/stdio/DM serial/PL01x 驱动栈、`exports.o`/`jumptable_init`、`display_options` 与 board_f/r 相应显示/串口初始化；所有 Failsafe 路由/页面/只读备份不变。候选 `backup/recovery-p2/u-boot-diag-p2.bin` **117,096 B**（较 P1 -12,104 B；较 v8 -55,376 B；**128K 余 13,976 B**；160K 余 46,744 B；低于 120.1 KB 估算），MD5 `672b956964cb95ef737dd44a70364f93`，SHA-256 `f7ac3e72ae5b90a2a110050dca4d219d48b1f9678990ee0904cf514576726e60`，`.rel.dyn` 0 字节/无重定位，entry `0x21DF0000`；源码快照 `recovery-src/` 已更新为 P2 候选；RAM 实测通过（Web 0.5s、最终 v10 动态表、页面 gzip、120 次 GET 无错、只读备份全通过，raw 切片与各分区一致；1MB 处偶发 IncompleteRead 重试成功；**未写 Flash**）；详见 NOTES 11.20 与 `out/recovery-p2/build-info.txt`。
- [ ] **P1/P2 后续与 Flash 决策**：已按用户确认将 P2 替换为默认 `tools/flash/u-boot-diag.bin`（117,096 B，`672b9569…`，旧 P1 129,200 B `6b99f680…` 备份到 `legacy/u-boot-diag-129200-p1.bin`，旧 v8 存 `legacy/`，`checksums.txt` 已同步；设备 Flash 未写）；P1/P2 均尚未实测刷写路径。P2 已可放 128K/4 块 recovery 分区（userdata 3488K/109 → 3360K/105 块，recovery @0x7E0000–0x800000，余 13,976 B）；160K（userdata 104 块 @0x7D8000）余 46,744 B。下一步测试写路径/规划 recovery 分区/改启动链前仍需逐次确认后再动 Flash。
- [ ] **P0 后续与 Flash 决策**：P0 候选保留 `build/out/recovery-p0/u-boot-diag-p0.bin`（155,784 B，非默认）；未写设备 Flash；P0 尚未实测刷写路径。若采用 P0，可规划 160K recovery 分区（userdata 3488K/109 块 → 3328K/104 块，recovery 160K/5 块 @0x7D8000–0x800000），或保守 192K/256K；新增分区/改启动链前仍需逐次 question 确认。
- [ ] **确认目标形态**（动手前必须和用户确认）：
  - A1 专用恢复/测试机：每次上电自动进入 Web Failsafe，不再正常启动 Linux；
  - A2 正常启动 Linux，按住硬件按键/组合键才进入恢复（需确认硬件按键 GPIO 与原理图；`hardware/` 已移除，需重新取得资料）；
  - A3 其他触发：Flash 标志位、连续启动失败计数、超时回退等（需定义写入/清除/防误触/断电恢复方式）。
- [ ] **只读分析 zloader（mtd0 前 32K，原厂备份 `backup/mtd0_zloader.bin`）**：入口、DRAM 初始化、读取分区表方式、加载 mtd2 的目标地址/格式/校验/解压/加密流程；判断能否在 32K 内打补丁，或需要自写小一级加载器（保留 BootROM 下载兼容性与分区表）。
- [ ] **只读分析 stock U-Boot（`backup/mtd2_uboot.bin`，160K）**：确认 0x7c 起的头部/封装格式、是否压缩/加密/校验、zloader 期望的加载与跳转地址；评估是否能通过 env/bootcmd 注入恢复入口，或只能被替换/链式加载。
- [ ] **评估直接替换 mtd2 的可行性**：把恢复平台封成 zloader 可加载的镜像；P2 已缩至 117,096 B（<160K 且 <128K），体积不再超 mtd2 160K 分区；仍需明确该方案是否只接受“每次开机进恢复”；若需保留正常启动，则 stock U-Boot 需另找位置存放。
- [ ] **设计新分区布局与构建产物**（不要覆盖现有 `firmware/v8/`、`firmware/v7/`、`firmware/v6/` 与 `backup/`）：
  - 为 recovery 分区选位置/大小（≥192K，建议评估 256K 余量）及触发标志存放区（若 A3）；
  - 给出各分区新偏移/大小、对 userdata/imagefs/rootfs 的影响、分区表更新方式；
  - 在 `tools/build/` 增加独立构建脚本/输出目录，生成新的可回滚布局与 checksums；
  - 如需缩减 userdata，给出数据迁移/重建与掉电安全方案，并验证 U 盘 `R1869Y` 及插件（WIFI/SSH/ADB）可用。
- [ ] **实现加载/双启动逻辑**：
  - 方案 1：改 zloader，使其按按键/标志选择加载 recovery 分区（加载到 `0x21DF0000` 并跳转）或原 stock U-Boot；
  - 方案 2：保留 zloader，替换/封装 mtd2 为一个小型自定义引导（先尝试加载 recovery 或按超时/按键回退 stock/Linux）；需处理原厂封装与 DRAM/栈/重定位；
  - 若恢复 U-Boot 需要承担正常启动回退，需恢复 bootm/内核加载能力并设计超时/菜单（工作量明显增大）。
- [ ] **专用测试机验证（每一步写 Flash 前先用 question 确认）**：
  - 先完整备份现有 Flash（含 mtd0 分区表、mtd2、userdata）；
  - 验证正常上电、按键/标志触发、无意触发不会进恢复、掉电重启状态保持、回退 stock 启动；
  - 验证失败时仍能用 pin2 `19D2:0256` 救回；
  - 记录二进制对比、加载地址、时序与踩坑到 `docs/NOTES-启动链踩坑记录.md`，更新 README 与 `tools/flash/`。

### 风险与注意事项

- 修改 zloader 或分区表属于高风险改动；没有源码，先做只读逆向与离线模拟，不要直接在设备上试错。
- 每次改 NV、USB 模式、刷机、写分区前必须用 `question` 与用户确认；不要覆盖 `backup/` 原厂备份。
- 当前设备已刷入并冷启动验证 v10 最终态（**v10 最终分区布局**：mtd1 nvrofs 32K + mtd2 uboot 160K + mtd3 imagefs 3904K/122 块 + **mtd4 rootfs 576K/18 块 @0x408000** + **mtd5 userdata 3488K/109 块 @0x498000**，原 64K 间隙已并入，6 个分区连续占满 8MiB；mtd0 `mtd0_v10_table.bin` 最终同时修改 rootfs 条目 0x0A0000→0x090000 与 userdata 条目 0x4A8000/0x358000→0x498000/0x368000，0x58 USB 窗口，MD5 `c3df06b2beea016dbe16bb054c52b9c4`，原始 0x5A 表 MD5 `56dccfb257e8c2dbaa1c8e0f5c646f2c`）；mtd4 `mtd4_rootfs_clean_576k.bin` 589,824 B，SquashFS 565,248 B / 552.0 KiB（占分区 95.8%，0xFF 24 KiB），MD5 `17e31a9f08946f122ce48e3351b0229d`；mtd5 空白 `mtd5_userdata_blank_3488k.bin` MD5 `89431c44f8144d392627af1b58e38302`；整片 `fa4d9f9549840fa406bcd7c2371fe945`；含 plugin-mgr 106,904 B、webd 84,340 B（封装在 web.xil 46,649 B 中，端口 80）、control 页 66,286 B（app.js 41,149 / index.html 5,299 / style.css 19,838；双环图、操作列设置按钮、文件管理默认 `/mnt/userdata/plugins`、整分区+当前目录占用组合条与高亮/浮层、文件夹计算大小、整分区条块数动态读取 mtd5 blocks 显示 `32/109 块`、闪存分区容量（块数）+占总 NAND+剩余空间（块）列（1 位小数，`<1块`））、cache 临时目录 `/mnt/userdata/cache/<id>` 每插件 128 KiB 配额、本地包在 `/mnt/userdata/plugins/`：`ssh.xil` 240,653 / `adb.xil` 51,647 / `wifi.xil` 456,223 / `web.xil` 46,649 + `wifi.cfg` 124 B，无 `srv/packages`/`srv/plugins`/`usbdisk.img`；userdata 已用约 **1004 KiB / 可用 2,484 KiB（28.8%）**，JFFS2 实时 1004–1012 KiB 波动。迁移：先备份当前 userdata 3424K（3,506,176 B MD5 `579ddf29db22d60c428d093ff0d6c0c6`）到 `build/out/rollback_576k_userdata_3424k/`；迁移镜像 = 旧 JFFS2 + 末尾 2 个 cleanmarker 块 = 3,571,712 B MD5 `ee9ed16256fb3c5390d278a9f9db7296`；恢复平台 `/flash_chunk part=raw` 在 0x498000 擦除（erase 11,611 ms）+ 分块写入（约 16.5 s）并回读切片 MD5 一致（全片 raw `dbbc423f…`），再写最终 mtd0（erase 132 ms / write 69 ms），冷启动确认 `/proc/mtd` mtd4=00090000、mtd5=00368000；最终 576K rootfs 刷写 `ROOTFS_VERIFY_OK`（erase 1,891 ms / write 1,622 ms）并冷启动验证插件/WiFi/ADB/SSH/Web/文件管理（32/109 块 28.8%）/cache 正常。恢复平台 v8（172,472 B，MD5 `cff88bfe…`）动态读取 mtd0 表。
- 之前讨论但未选的替代路线（仅作记录）：
  - 路线 B：设备旁挂 USB Host 小设备（树莓派/ESP32 等）自动推送，不动 Flash 启动链；
  - 路线 C：PC 后台监听 `19D2:0256` 自动调用 `zx_usb_download.py`。

## 2. 其他已知待办（不阻塞主线）

- WiFi：已完成。`wifi-manage` 启动时对 `/dev/wifi_device` 执行 `ioctl(fd, 1UL, 0)` 创建 `wlan0`/`wlan0-vxd`；清单 `cfg=1`/`cfg_default=default.cfg`，读取本地 `$PLUGIN_CFG`，配置有效时启动 `wpa_supplicant -Dnl80211` + `udhcpc`（实测扫描到周边 AP，Web 表单保存+重载验证通过）。
- ADB：已完成。原因：vendor `libnvram.so` 的 `cfg_get_item` 阻塞在缺失 NV 服务消息队列；ADB 包已换为 2,156 B 内存版 `libnvram.so` 桩，`adb devices` 显示 `0123456789ABCDEF device`、`adb shell` root 正常。
- v10 插件包（XIL1869Y + raw DEFLATE/puff）、本地 cfg 快照/默认初始化/Web 配置编辑与重载、取消 U 盘 mass_storage、WiFi/ADB/SSH 可用、Web 上传、web 本地包 80 端口、文件管理（根 `/mnt/userdata` 默认 plugins、目录占用组合/高亮/浮层、文件夹计算大小、删除/上传等）、cache 128 KiB 配额、操作列设置按钮、控制台双环图、取消旧本地目录兼容、mtd4 缩为 576K、64K 间隙并入 userdata（mtd5 3488K/109 块）并更新 mtd0 分区表、BootLoader 软件窗口已完成（详见 README、`docs/XIL-PACKAGE-FORMAT.md`、`docs/v10-plugin-report.html`、`docs/plugin-web-preview.html`、`docs/NOTES-启动链踩坑记录.md` 11.5–11.20 节）；后续可选增强：
  - [x] Web 页面上传 `.xil` 插件包并安装/更新（`POST /api/upload`，原始请求体 ≤2 MiB，流式落盘；已运行插件上传后保留当前版并提示重载）；
  - [ ] Web API 访问认证/权限控制（当前仅面向 RNDIS 私有网段 `10.11.11.1` 端口 80 明文 HTTP）；
  - [ ] `web` 插件自身在页面内热更新时的延迟重启/自动恢复体验（当前重载 web 会断开连接，前端 1.4s 后重连）；
  - [x] 如需恢复已卸载的默认 web 插件：安装 `release/packages/web.xil` 为本地包（或 rootfs `/usr/share/packages/web.xil` 首启播种）；
  - [ ] 旧 userdata 升级：仅刷 rootfs 不会重播 `/mnt/userdata/srv/web` 与 `web.xil`（`.web_seeded` 已存在）；可考虑给标记加版本/哈希，或在升级说明中要求热更新/整片刷写；
  - [x] 彻底取消 U 盘 mass_storage（USB 仅 `rndis,adb`）：`usb-gadget` 移除 LUN、`boot` 不再创建 `usbdisk.img`、rootfs 不含 `/etc/usbdisk.img`、`plugin-mgr` 禁用 U 盘扫描/FAT cfg 写回；
  - [x] 插件目录/配置管理：统一 `/mnt/userdata/plugins/{ssh,adb,wifi,web}.xil + wifi.cfg`；移除旧 `/mnt/userdata/srv/plugins` 兼容；Web 插件设置（操作列齿轮+详情弹窗，WiFi 结构化表单+通用文本编辑）、保存仅置 `has_update`、保存并重载；
  - [x] 插件 cache 临时目录 `/mnt/userdata/cache/<id>`（`TMPDIR`/`PLUGIN_CACHE`/`PLUGIN_TMPDIR`），每插件 128 KiB 配额，约每 1 秒检查并删除最旧文件，卸载删除；运行内存按插件设计使用；
  - [x] Web 文件管理选单：根 `/mnt/userdata`、默认进入 `/mnt/userdata/plugins`，面包屑/上传/下载/新建文件夹/重命名/递归删除/文本编辑（≤64 KiB）；整分区存储条 + 当前目录占用组合条（悬停分段高亮+固定浮层+列表行联动、零布局变动）；文件夹计算大小；后端防路径穿越；已实机与离线预览验证；
  - [x] 系统监控闪存分区表：容量（块数）、占总 NAND、剩余空间（块，1 位小数，不足 1 块显示 `<1块`），`/api/system` mtd[] 新增 `blocks`；
  - [x] 缩小 mtd4 并并入 64K 间隙：640K/20 块→**576K/18 块**，再将 0x498000–0x4A8000 的 64K 间隙并入 userdata（mtd5 3424K/107 块 @0x4A8000 → **3488K/109 块 @0x498000**，mtd0 userdata 条目 0x498000/0x368000）；旧 userdata 备份（3,506,176 B `579ddf29…`）+ 迁移镜像（3,571,712 B `ee9ed162…`）用 `/flash_chunk part=raw` 写入 0x498000 并回读一致，最终 mtd0 `c3df06b2…`（erase 132 ms / write 69 ms）、最终 rootfs `17e31a9f…` 刷写 `ROOTFS_VERIFY_OK`（erase 1,891 ms / write 1,622 ms）；冷启动 `/proc/mtd` mtd4=0x90000、mtd5=0x368000 验证通过；
  - [x] 整片刷写 userdata 预置默认插件：`make_userdata_jffs2.py` 生成 JFFS2 默认 userdata（`adb/ssh/web/wifi.xil` + `wifi.cfg`），首启仍播种 `srv/web` 与 `web.xil`；rootfs 仅保留 `web.xil` 种子与页面（rootfs 余量有限，插件包放 userdata 镜像）；已整片刷入新固件并冷启动验证四默认插件自动运行；
  - [x] 64K 间隙已并入 userdata（mtd5 3488K/109 块 @0x498000，6 个分区连续占满 8MiB，无未分配间隙）；旧布局备份与回滚文件在 `build/out/rollback_576k_userdata_3424k/`；mtd3 imagefs 98.9% 仅余约 1.3 块、无完整空闲 GC 余量，未缩小；
  - [ ] 文件管理/Web 配置 API 暂无认证（同 Web 管理），且文件管理不覆盖 rootfs、`/tmp`、`/etc`；如需扩展目录或权限需另行设计；
  - [ ] 恢复平台 U-Boot `failsafe.c` 的 `/flash_chunk` 幂等缓存仅按 `mode/addr/len` 判断，建议重编时加入内容哈希/随机号；目前用 `flash_rootfs_chunk.py` 两遍 multipart（erase+write）规避；
  - [x] ADB 插件完成：adb.xil 51,647 B 已部署本地 `/mnt/userdata/plugins/`，vendor libnvram 阻塞问题由内存版 `libnvram.so` 桩解决；冷启动后 `adb devices -l` 为 `0123456789ABCDEF device`、`adb shell` root 正常；
  - [x] 插件 ID/包名统一小写（web/ssh/adb/wifi）；插件详情新增压缩率显示（如 adb 48.8%、wifi 45.6%、web 44.6%）；
  - [x] Web 控制台重做与文件管理增强：双环图/设置按钮入操作列/文件管理默认 plugins/目录占用组合条高亮/文件夹大小/闪存分区新列/整分区条块数动态读取 mtd5 blocks（修复 32/107→32/109）；最终 `plugin-mgr` 106,904 B、`webd` 84,340 B、`web.xil` 46,649 B、`plugin-web.zip` 25,232 B（66,286 B，app.js 41,149 B `810b32d0…`），rootfs `mtd4_rootfs_clean_576k.bin` MD5 `17e31a9f…`，mtd0 最终 `c3df06b2…`，已刷最终 mtd0+userdata 3488K/109 块+576K mtd4 并冷启动验证；
  - [ ] 每插件内存为 `/proc/<pid>/stat` RSS 汇总（共享页会重复计入），如需更精确可读 `/proc/<pid>/smaps` 的 PSS（低端设备开销较大，按需评估）；
  - [ ] BootLoader 软件窗口的取舍：当前 zloader 0x58 使每次开机多约 8 秒 19D2:0256 等待；Linux 内核写保护 mtd0/mtd2（EROFS）无法设备内切换，如需关闭/开启只能在恢复平台执行 `tools/flash/zloader_usb_boot.py restore` / `enable`（或整片重刷）；不要调用恢复平台 `/backup?part=zloader`（会挂起）。
  - [x] 闪存分区使用率/剩余空间/块数/占比：`/api/system` `mtd[]` 含 `used_kb/free_kb/use_pct/blocks`；前端显示容量（块数）、占总 NAND、剩余空间（块，1 位小数，`<1块`）。
