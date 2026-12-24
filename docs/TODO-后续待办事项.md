# 后续待办事项（TODO）

> 记录时间：2026-12-25
>
> 当前状态：TODO 列表已全部完成并实机验证，当前没有未完成待办项。
>
> 设备状态：v10 最终分区布局（mtd4 rootfs 576K/18 块 @0x408000、mtd5 userdata 3488K/109 块 @0x498000）；设备当前 rootfs 为已刷入并冷启动验证的 `16110292…`（最新离线 rootfs `687ae155…` 尚未刷入）（旧 `.web_seeded` 标记 `1` 自动升级为 `db3d4a07…`，`srv/web` 与 `web.xil` 自动升级到 v3，保留 `wifi.cfg` 125 B `04ef3086…` 与 `.web.auth`）；最新默认插件版本 `wifi v2` / `web v5` / `adb v2` / `ssh v1`；设备已通过 userdata 热更新部署 web.xil v5 与新版 srv/web 三文件（保留 `wifi.cfg`、`.web.auth` 与旧 rootfs）。最新离线产物在 `release/v10/`（整片 `98fff4a4…`、rootfs `687ae155…`、默认 userdata `721bbe82…`）与 `release/packages/`（wifi `33749406…`、web `971c01de…`、adb `6a8a0fdd…`、ssh `d27745f5…`）；恢复平台 P2 更新为 117,608 B `fb153c66…`（源码 `src/recovery/`，记录 `backup/recovery-p2/`）。
>
> 原“路线 A：设备端自动进入恢复平台（改启动链）”已取消并移除；恢复平台继续作为 PC 辅助救砖/刷机工具保留。

## 1. 待办事项

当前无未完成待办项。

## 2. 本轮已完成（2026-12-25）

- [x] **同步最新离线构建到设备**：先热更新 v2 插件包与 `srv/web`，随后升级 web v5；保留 `wifi.cfg` 与旧 rootfs，实机验证插件版本显示正确。
- [x] **Web API 访问认证/权限控制**：webd 自包含 SHA-256 + 加盐密码文件 `/mnt/userdata/srv/.web.auth`（默认密码 `r1869y`，隐藏文件）+ 12 小时无状态 HttpOnly/SameSite=Strict Cookie；除 `/api/health`、`/api/session`、`/api/login`、`/api/logout` 外所有 `/api/...` 未登录返回 401；前端新增登录遮罩、“修改密码/退出登录”入口与 `POST /api/password`（改密后轮换 Cookie、旧会话失效）。实机验证未登录 401、默认密码登录、错误密码 401、改密、旧密码失效、退出登录全部通过（测试后已恢复默认密码）。
- [x] **web 插件页面内热更新体验**：webd 对 `web` 的 `reload`/`restart` 先返回 JSON，再由分离子进程延迟 350ms 触发 `plugin-mgr ctl`；前端显示“Web 服务正在重启…”遮罩并轮询 `/api/health`，就绪后自动刷新页面（25 秒超时给手动刷新按钮）；实机重载 web 成功自动恢复，webd 新进程运行、版本 v3、登录 Cookie 重载后保持有效。
- [x] **旧 userdata 升级机制**：`/etc/init.d/boot` 用 `/mnt/userdata/srv/.web_seeded` 保存 rootfs `/usr/share/web/*` + `/usr/share/packages/web.xil` 的 MD5 种子 ID；标记缺失或变化时自动更新 `srv/web` 与 `plugins/web.xil`，保留 `wifi.cfg`/`.web.auth` 等 userdata。实机只刷新 rootfs 后冷启动验证：标记 `1`→`db3d4a07252ba28fe0e151d9a326de9a`，`srv/web` 三文件与 `web.xil` v5 自动更新，WiFi 自动重连 `Luminous Temporary`。
- [x] **恢复平台 `/flash_chunk` 幂等缓存改进**：`src/recovery/failsafe/failsafe.c` 缓存键改为 `mode/地址/长度 + 内容 MD5 + optional nonce`；`tools/flash/flash_rootfs_chunk.py` 每次操作发送随机 nonce。重编 P2 恢复平台为 **117,608 B，MD5 `fb153c6692bbaf03e48c48d8971d0289`**（entry `0x21DF0000`，`.rel.dyn` 0 字节，128K 分区余 13,464 B），已替换 `tools/flash/u-boot-diag.bin` 与 `backup/recovery-p2/u-boot-diag-p2.bin`。实机通过 BootLoader 加载新 P2 到 RAM，Web Failsafe 就绪，用 `flash_rootfs_chunk.py` 只刷 rootfs 并回读校验 `ROOTFS_VERIFY_OK`（erase 1,907 ms / write 1,700 ms）。
- [x] **每插件内存统计精度（PSS）**：`plugin-mgr` 优先读取 `/proc/<pid>/smaps` 的 Pss 汇总，无 smaps/Pss 时回退 `/proc/<pid>/stat` RSS，`/api/list` 新增 `mem_mode`（`pss`/`rss`）；实机新 rootfs 冷启动后四个插件均为 `mem_mode=pss`（SSH 212 / web 184 / wifi 112 / adb 507 KiB，adb 3 进程）。
- [x] **登录页默认密码与修改密码入口**：登录页在 `/api/session` 返回 `default_password:true` 时自动预填并提示默认密码 `r1869y`（可直接点登录）；修改密码后返回 `false`，登录页不再显示/预填默认密码；顶部右上角新增锁图标“修改登录密码”与独立退出图标“退出登录”（确认后清除会话回登录页），帮助窗口保留两项入口。web 插件升至 v4（53,166 B，MD5 `971c01de…`），已实机热更新并验证默认预填、锁图标弹窗、UI 改密/恢复默认、改密后隐藏默认密码，最后恢复默认密码 `r1869y`。
- [x] **退出登录功能**：顶部右上角新增独立退出图标按钮（锁图标右侧，title/aria-label“退出登录”），点击弹出“退出登录？”确认框（取消/确认退出），确认后调用 `POST /api/logout` 清除 Cookie 并回到登录页；帮助窗口保留退出登录入口。web 插件升至 v5（53,166 B，MD5 `971c01de…`），已热更新设备并实机验证按钮、确认弹窗、退出后回登录页且默认密码 `r1869y` 预填提示正常。
- [x] **插件版本与规范**：本次修改的 `web` 插件提升为 v3（`release/packages/web.xil` 53,166 B，MD5 `971c01de…`）；强制版本递增规则与目录布局规范持续生效（wifi v2 / web v5 / adb v2 / ssh v1）。

## 3. 已完成基线（备查）

- [x] v10 最终分区布局与镜像：mtd0 表 `c3df06b2…`、mtd1/mtd2/mtd3 原厂基线、mtd4 576K rootfs、mtd5 3488K userdata；整片/分区镜像在 `release/v10/`，校验值见 `release/v10/checksums.txt`。
- [x] 自定义 `.xil` 插件系统（XIL1869Y + raw DEFLATE/puff 内存解压/双 SHA-256/本地 `.cfg` 快照与默认初始化/5 秒试用与失败回滚）；本地包目录 `/mnt/userdata/plugins`，cache 目录 `/mnt/userdata/cache/<id>` 每插件 128 KiB 配额；U 盘 mass_storage 已彻底取消，USB 仅 `rndis,adb`。
- [x] Web 控制台三页（插件管理/系统监控/文件管理）：动态插件设置 `ui.html`、通用 `panel.js` 界面扩展（`/api/panel/<id>.js` + 挂载槽位/任意选择器/事件/清理）、WiFi 右上角状态图标与悬浮连接信息/实时与累计流量卡片（鼠标可驻留）、文件管理默认 `/mnt/userdata/plugins`、目录占用组合条/文件夹大小/文本编辑、闪存分区表；离线预览在 `docs/plugin-web-preview.html`。
- [x] WiFi：`wifi-manage` 创建 `wlan0`/`wlan0-vxd`，扫描 API（ATTACH 等待完成 + 双遍合并 + 90 秒缓存）、状态/流量 API（`/api/status`），WiFi/ADB 日志统一到 `/tmp/log/`，ADB `run.sh` 日志包装器 + 内存版 `libnvram.so` 桩。
- [x] 恢复平台 P2（默认）：117,608 B，MD5 `fb153c6692bbaf03e48c48d8971d0289`，源码 `src/recovery/`，保留记录 `backup/recovery-p2/`。
- [x] 项目目录精简：源码统一在 `src/`（固件 C、`src/web/`、`src/plugins/<id>/`、`src/recovery/`），构建资源在 `resources/`，工具在 `tools/`，全部产物在 `release/`（`v10/` + `packages/`），原厂备份与保留记录在 `backup/`，文档在 `docs/`，中间产物在 `build/`（已 gitignore）。
