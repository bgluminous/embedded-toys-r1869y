# 后续待办事项（TODO）

> 记录时间：2026-12-25
>
> 当前状态：v10 最终分区布局已定稿（6 个分区连续占满 8MiB：mtd4 rootfs 576K/18 块 @0x408000 + mtd5 userdata 3488K/109 块 @0x498000）；项目已改为精简标准布局（`src/`、`resources/`、`tools/`、`release/`、`backup/`、`docs/`、`build/`）；默认插件版本为 `wifi v2`、`web v2`、`adb v2`、`ssh v1`；最新离线产物在 `release/v10/`（整片 MD5 `1ae8f95c…`，rootfs `51c16b9d…`，默认 userdata `822f4f7b…`）与 `release/packages/`（wifi `33749406…`、web `c4b3024f…`、adb `6a8a0fdd…`、ssh `d27745f5…`）。设备当前仍为上一轮热更新状态（旧 rootfs，`wifi.xil` `168a47ce…`、`web.xil` `d5d3b4a4…`，保留用户 `wifi.cfg` 125 B `04ef3086…`）。
>
> 原“路线 A：设备端自动进入恢复平台（改启动链）”已取消并移除；恢复平台继续作为 PC 辅助救砖/刷机工具保留（默认 P2：`tools/flash/u-boot-diag.bin`，117,096 B，MD5 `672b956964cb95ef737dd44a70364f93`；源码在 `src/recovery/`，构建记录在 `backup/recovery-p2/`）。

## 1. 待办事项

- [ ] **同步最新 v2 离线构建到设备**（写 Flash 前先 `question` 确认）：
  - 方案 1（推荐）：热更新 `/mnt/userdata/plugins/{wifi,web,adb}.xil`、`/mnt/userdata/srv/web/{app.js,index.html,style.css}`，保留现有 `wifi.cfg` 与 rootfs；
  - 方案 2：整片刷写 `release/v10/flash_v10_full_8MiB.bin`（MD5 `1ae8f95c…`，会覆盖 userdata 和 `wifi.cfg` 用户配置）；
  - 完成后实机验证插件版本显示 v2、Web 控制台、WiFi 右上角图标/悬浮信息与流量。
- [ ] **Web API 访问认证/权限控制**：当前 Web 管理、配置 API、文件管理 API 仅面向 RNDIS 私有网段 `10.11.11.1` 明文 HTTP，无登录/权限校验；文件管理目前仅限 `/mnt/userdata`，如需扩展目录或区分只读/管理权限需另行设计。
- [ ] **web 插件页面内热更新体验**：当前重载 `web` 会断开连接，前端约 1.4 秒后自动重连；可考虑延迟重启、加载遮罩或自动恢复提示。
- [ ] **旧 userdata 升级机制**：仅刷 rootfs 不会重播 `/mnt/userdata/srv/web` 与 `/mnt/userdata/plugins/web.xil`（`.web_seeded` 已存在）；可给播种标记加版本/哈希，或在升级说明中要求热更新/整片刷写。
- [ ] **恢复平台 `/flash_chunk` 幂等缓存改进**：`src/recovery/failsafe/failsafe.c` 目前仅按 `mode/address/length` 判断，连续刷同尺寸 rootfs 可能误判重试；建议加入内容哈希/随机号（当前由 `tools/flash/flash_rootfs_chunk.py` 两遍 multipart erase+write 规避）。
- [ ] **每插件内存统计精度（可选）**：当前用 `/proc/<pid>/stat` RSS 汇总，共享页会重复计入；如需更精确可读取 `/proc/<pid>/smaps` 的 PSS（低端设备开销较大，按需评估）。
- [ ] **BootLoader 软件窗口取舍**：当前 zloader 第 3 字节 `0x58` 使每次冷启动多约 8 秒 `19D2:0256` 等待；Linux 内 mtd0/mtd2 写保护，只能进恢复平台后用 `tools/flash/zloader_usb_boot.py restore` / `enable` 切换（或重写 mtd0）；不要调用恢复平台 `/backup?part=zloader`（会挂起）。

## 2. 已完成摘要（备查）

- [x] v10 最终分区布局与镜像：mtd0 表 `c3df06b2…`、mtd1/mtd2/mtd3 原厂基线、mtd4 576K rootfs、mtd5 3488K userdata；整片/分区镜像在 `release/v10/`，校验值见 `release/v10/checksums.txt`。
- [x] 自定义 `.xil` 插件系统（XIL1869Y + raw DEFLATE/puff 内存解压/双 SHA-256/本地 `.cfg` 快照与默认初始化/5 秒试用与失败回滚）；本地包目录 `/mnt/userdata/plugins`，cache 目录 `/mnt/userdata/cache/<id>` 每插件 128 KiB 配额；U 盘 mass_storage 已彻底取消，USB 仅 `rndis,adb`。
- [x] 四个默认插件可用（wifi/web/ssh/adb），版本 `wifi v2`、`web v2`、`adb v2`、`ssh v1`；插件开发规范与强制版本递增规则见 `docs/XIL-PACKAGE-FORMAT.md` 第 4 节。
- [x] Web 控制台三页（插件管理/系统监控/文件管理）：动态插件设置 `ui.html`、通用 `panel.js` 界面扩展（`/api/panel/<id>.js` + 挂载槽位/任意选择器/事件/清理）、WiFi 右上角状态图标与悬浮连接信息/实时与累计流量卡片（鼠标可驻留）、文件管理默认 `/mnt/userdata/plugins`、目录占用组合条/文件夹大小/文本编辑、闪存分区表；离线预览在 `docs/plugin-web-preview.html`。
- [x] WiFi：`wifi-manage` 创建 `wlan0`/`wlan0-vxd`，扫描 API（ATTACH 等待完成 + 双遍合并 + 90 秒缓存）、状态/流量 API（`/api/status`），WiFi/ADB 日志统一到 `/tmp/log/`，ADB `run.sh` 日志包装器 + 内存版 `libnvram.so` 桩。
- [x] 恢复平台 P2（默认）：117,096 B，MD5 `672b956964cb95ef737dd44a70364f93`，128K 分区余 13,976 B；源码 `src/recovery/`，保留记录 `backup/recovery-p2/`（P0/P1 与旧版已清理，仅保留当前默认 P2）。
- [x] 项目目录精简：源码统一在 `src/`（固件 C、`src/web/`、`src/plugins/<id>/`、`src/recovery/`），构建资源在 `resources/`，工具在 `tools/`，全部产物在 `release/`（`v10/` + `packages/`），原厂备份与保留记录在 `backup/`，文档在 `docs/`，中间产物在 `build/`（已 gitignore）。
