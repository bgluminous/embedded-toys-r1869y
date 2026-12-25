# 刷机工具（tools/flash）

本目录的 `u-boot-diag.bin` 是 **R1869Y 专用精简 Web Failsafe v8 恢复平台**（读取 mtd0 动态分区表；v10 最终表为 rootfs 576K/18 块 @0x408000、userdata 3488K/109 块 @0x498000，6 个分区连续占满 8MiB）：
只支持 `XM25QU64C 8MB SPI NOR`（v8/v9 640K rootfs 与 v10 576K rootfs 均可由动态分区表识别），默认设备 IP `10.11.11.1`（与正常 Linux 统一），内置 DHCP 池 `10.11.11.100~200`；USB RNDIS `0D00:0721`。PC 侧 RNDIS 网卡固定设静态 `10.11.11.100/24`（无网关）即可在正常 Linux（`19D2:0581`）与恢复平台（`0D00:0721`）之间通用。
页面只保留“固件刷写 / 备份导出 / 闪存分区”，已移除 Flash Profile、NAND、Bootargs、diag/memtest/reboot 等功能。
本目录默认 `u-boot-diag.bin` 为 **P2**：**117,608 B**，MD5 `fb153c6692bbaf03e48c48d8971d0289`，128K 余 **13,464 B**（160K 余 46,744 B）；极简 first-fit 分配器替换 dlmalloc，保留全部 `printf` 日志并直写 PL011 `uart1 @ 0x1408000`（`skip-init`，无额外日志缓冲/Web 接口），去掉通用 console/stdio/DM serial 栈与 `exports/jumptable`/display 初始化；已下载到 RAM 实测通过（Web Failsafe、最终 v10 动态分区表、页面 gzip、只读备份），**未写 Flash，写路径尚未实测**。旧 P0/P1 候选及旧版恢复 U-Boot 备份已清理。

恢复平台已多次实测：`/version` 返回 `U-Boot 2027.01 [R1869Y Web Failsafe v8]`；`/get_partitions` 返回 7 项分区（zloader 32K @0x0、nvrofs 32K @0x8000、uboot 160K @0x10000、imagefs 3904K @0x38000、**v10 rootfs 576K @0x408000**、userdata 3488K/109 块 @0x498000、raw 8192K；v8/v9 旧表仍显示 rootfs 640K/userdata 3424K；此前 576K 布局已实测 `/get_partitions` 显示 rootfs 576 KB，最终 mtd0 表已由冷启动 `/proc/mtd` 确认 mtd4=00090000/mtd5=00368000）；`/`、`/style.css`、`/main.js`、`/flashing.html`、`/fail.html` 均 200 gzip。
v10 分区调整刷写（均先经 question 确认）：① 缩 mtd4 640K→576K：先写中间 mtd0（MD5 `5dcc2ad94f6002b32234cef70853c290`，erase 132 ms / write 68 ms，保留 0x58 USB 窗口），冷启动 `/proc/mtd` mtd4=0x90000，0x498000–0x4A8000 暂留 64K 间隙；② 将 64K 间隙并入 userdata：先 `/backup?part=userdata` 备份 3,506,176 B（MD5 `579ddf29db22d60c428d093ff0d6c0c6`），迁移镜像 = 旧 JFFS2 原样 + 末尾 2 个正确 cleanmarker 块 = 3,571,712 B（MD5 `ee9ed16256fb3c5390d278a9f9db7296`），用 `/flash_chunk part=raw` 在 raw 偏移 `0x498000` 擦除（erase 11,611 ms）+ 256K 分块写入（约 16.5 s），`/backup?part=raw` 回读切片 MD5 完全一致；再 `/upload zloader` + `/flash_step` 写最终 mtd0（MD5 `c3df06b2beea016dbe16bb054c52b9c4`，rootfs 576K + userdata `0x498000/0x368000`，erase 132 ms / write 69 ms）；冷启动 `/proc/mtd` 确认 mtd4=00090000（18 块）、mtd5=00368000（3488K/109 块），userdata 内容与四插件/缓存/文件管理/WiFi/ADB/SSH/Web 正常。随后仅刷最终 576K rootfs（589,824 B，SquashFS 565,248 B / 552.0 KiB / 95.8%，MD5 `17e31a9f08946f122ce48e3351b0229d`），两遍 `erase` 1,891 ms + `write` 1,622 ms，`/backup?part=rootfs` 回读 MD5 一致（`ROOTFS_VERIFY_OK`）。最终 6 个分区连续占满 8MiB，无未分配间隙。

> 重要：恢复平台 `/flash_chunk` 的幂等重试缓存只按 `mode + 地址 + 长度` 判断，不校验内容。对同一分区、同偏移、同长度连续刷写两个不同镜像（例如两次 576K rootfs）时，第二次会被误判为“重试”而跳过写入并返回上次缓存结果。`flash_rootfs_chunk.py` 已改为两遍 multipart 请求：`mode=erase` + `len` → `mode=write` + 数据块，两个请求的 mode 不同，不会命中上次缓存；同时 U-Boot httpd 只解析 `multipart/form-data`（普通 urlencoded 会 400）。后续重编恢复平台 U-Boot 时建议把内容哈希/随机号加入缓存 key。

## 文件说明

| 文件 | 说明 |
|---|---|
| `openloader.bin` | BootLoader 第一阶段加载器 |
| `u-boot-diag.bin` | R1869Y 专用 Web Failsafe v8 恢复平台 U-Boot，**P2 默认：117,608 B，MD5 `fb153c6692bbaf03e48c48d8971d0289`**（极简 first-fit 分配器 + 保留 printf 日志直写 PL011 UART1 + 去 console/stdio/DM serial 栈；启动时读取 mtd0 动态分区表，可识别 v10 576K rootfs 布局；静态默认表仍为 640K 仅作无表兜底） |
| `zx_usb_download.py` | BootLoader `19D2:0256` 两阶段下载脚本 |
| `boot_to_bootloader.py` | 一键：启动 `19D2:0256` 监听 → SSH 重启设备（`--host` 默认 `10.11.11.1`）→ 捕获 BootLoader 并下载 `openloader.bin` + `u-boot-diag.bin` → 等待 Web Failsafe；`--wait-only` 仅监听 |
| `zloader_usb_boot.py` | 恢复平台下切换 zloader USB 启动窗口（默认用 release/v10 的 `mtd0_v10_table.bin` / `mtd0_v10_table_orig.bin`），`--image` 可写指定 32KB mtd0 镜像：`restore` 写 0x5A（关闭 8s 窗口），`enable` 写 0x58（开启） |
| `flash_full.py` | 整片 8MiB 刷写（默认 `release/v10/flash_v10_full_8MiB.bin`，含 USB 启动窗口 zloader） |
| `flash_rootfs_chunk.py` | 恢复平台运行时分块仅刷 rootfs（默认 `release/v10/mtd4_rootfs_clean_576k.bin` 576K；两遍 multipart erase+write 并回读校验；分区大小须与当前 mtd0 表一致） |
| `libusb-1.0.dll` | Windows 下 pyusb 使用的 libusb 后端 |
| `checksums.txt` | 本目录二进制与脚本校验值 |

## BootLoader 模式

- **软件方式（默认启用，无需短接）**：`release/v10/mtd0_v10_table.bin`（及当前设备 mtd0）第 3 字节为 `0x58`，且 v10 表 rootfs 条目 size=0x090000（576K）。设备每次复位/冷启动会先枚举 `19D2:0256` 约 **8.1 秒**；PC 不接管则自动继续正常启动。设备正常运行时，在 `tools\flash` 目录执行：
  ```powershell
  python .\boot_to_bootloader.py --host 10.11.11.1
  ```
  脚本先启动 `zx_usb_download.py` 监听，再通过 SSH（`admin/r1869y`）执行 `sync; reboot -f`；实测约 3.7 s 捕获 19D2:0256、4.6 s 完成两阶段下载，随后 Web Failsafe `http://10.11.11.1/` 就绪。若 SSH 不可用，可用 `--wait-only` 后手动重启/上电。偶发下载成功但恢复平台 RNDIS 未枚举（停在 19D2:0256）时冷插拔重试。
- **关闭窗口（恢复快速正常启动）**：在恢复平台运行时执行 `python .\zloader_usb_boot.py restore`，写回原始 0x5A zloader（`release/v10/mtd0_v10_table_orig.bin`，MD5 `56dccfb257e8c2dbaa1c8e0f5c646f2c`，同样已把 rootfs 条目缩为 576K、userdata 条目改为 0x498000/3488K）；`python .\zloader_usb_boot.py enable` 重新开启。注意 Linux 内核下 mtd0(zloader)/mtd2(uboot) 写入返回 EROFS，无法在设备内 Linux 里切换；恢复平台 `/backup?part=zloader` 会挂起，不要调用。
- **物理方式（始终可用）**：彻底拔掉 USB 等约 2 秒，短接 XMC flash pin2（DO/IO1）到 GND，保持短接的同时插回 USB，约 1 秒后松开；Windows 出现 `USB\VID_19D2&PID_0256`。

## 加载恢复平台（Web Failsafe 10.11.11.1）

PowerShell（手动方式）：

```powershell
cd C:\Users\Luminous\Desktop\R1869Y\tools\flash
$env:PATH = "$PWD;$env:PATH"      # 让 pyusb 找到 libusb-1.0.dll
$env:PYTHONIOENCODING = "utf-8"   # 避免 GBK 控制台打印 ✓ 抛异常
python .\zx_usb_download.py -e -1 .\openloader.bin -2 .\u-boot-diag.bin
```

成功后出现 RNDIS `0D00:0721`，PC 网卡静态 `10.11.11.100/24`（无网关）访问 `http://10.11.11.1`。若 `19D2:0256` 仍在但下载同步超时，通常是设备停在失败的 BootLoader 会话/未彻底断电，需冷插拔重来；如果冷插拔时没有 PC 监听器，8 秒窗口会自动回到正常 Linux。

> 注意：通过 BootLoader 下载的 U-Boot 只运行在设备 RAM 中，不写 Flash；断电后恢复 Flash 中正常启动链（mtd2 原厂 stock U-Boot）。

## 整片刷写 v10

```powershell
python .\flash_full.py
# 等价于：python .\flash_full.py ..\..\release\v10\flash_v10_full_8MiB.bin
```

写完整片后设备停止响应/进入待机，需彻底拔掉 USB 等 2 秒再插回冷启动。v10 整片会重写分区表并写入预置默认 userdata JFFS2（含 `adb.xil`/`ssh.xil`/`web.xil`/`wifi.xil` 与 `wifi.cfg`，不再创建 `usbdisk.img`）；首启仍自动播种 `srv/web` 新控制台与 `web.xil`，`/etc_rw/psnv` 由首次启动重建，四个默认插件自动运行，无需手工上传（可选独立插件 `frpc.xil` 不包含在默认固件/整片镜像中，如需使用请另行上传/安装）。mtd0 为 USB 启动窗口版 0x58 且 rootfs 576K + userdata 0x498000/3488K；整片 mtd5 默认镜像 3,571,712 B（3488K/109 块，`mtd5_userdata_default_3488k.bin`，MD5 `0da0beb1a6fd960f2f24e085f91a4257`），6 个分区连续占满 8MiB、无间隙；正常 Linux 的 USB 只枚举 `rndis,adb`（iProduct `Luminous R1869Y`、iManufacturer `Luminous`、iConfiguration `Luminous R1869Y Composite`），Windows 不再出现 `F:` 盘。当前整片 md5 `7299a92effe4eed46958f919d3d114ae`、默认 userdata MD5 `0da0beb1a6fd960f2f24e085f91a4257`（web v9 + wifi v4 版离线整片：wifi v4 / web v9 / adb v2 / ssh v1；**最新整片尚未整片刷入设备**）。设备已仅刷最新 rootfs `9490b0e4…`（web v9 + 自动启动联动 + Luminous 签名）并冷启动验证通过，保留 wifi.cfg/.web.auth 与 frpc 配置，frpc 已启用运行。

## 仅刷 rootfs

在恢复平台运行时：

```powershell
python .\flash_rootfs_chunk.py
# 等价于：python .\flash_rootfs_chunk.py ..\..\release\v10\mtd4_rootfs_clean_576k.bin
```

v10 当前离线 rootfs 576K（md5 `9490b0e43e1aadfe74a2993e90544eba`，589,824 B；SquashFS 577,536 B / 564.0 KiB / 97.9%；0xFF 余量 12 KiB；含 `functions=rndis,adb` 的 usb-gadget（`iProduct=Luminous R1869Y`、`iManufacturer=Luminous`、`iConfiguration=Luminous R1869Y Composite`）、主机名 `luminous-r1869y`、无 `/etc/usbdisk.img`、`plugin-mgr` 108,560 B（PSS 内存统计 + 自动启动启用联动）、`webd` 96,824 B（登录认证/会话/热重载延迟响应/自动启动 action）封装在 `web.xil` 53,264 B v9 中、版本化 Web 种子同步 boot 脚本、新面板含通用槽位与 `panel.js` 扩展加载器、自动启动/启用列滑动开关及联动、顶部无 Luminous 徽章/导航不换行、Luminous 标题/登录框/页脚签名、已移除“来源”列与来源筛选）。**本轮已用此方式仅刷最新 rootfs `9490b0e4…`（web v9 + 自动启动联动 + Luminous 签名）并冷启动验证：`ROOTFS_VERIFY_OK`（erase 1920 ms / write 1700 ms），`/mnt/userdata/srv/.web_seeded` 自动从 `4e4a9552…` 升级为 `6987124d794fa5dcb6bdead4226ec136`，自动更新 `srv/web` 与 `web.xil` 到 v9，web v9 running，主机名/USB 描述符生效，`ctl autostart frpc 1` 联动启用并运行 frpc（`frpc=1:1`），并保留 `wifi.cfg`/`.web.auth`/`frpc.cfg`；最新离线 rootfs `9490b0e4…` 已刷入设备，默认 userdata `0da0beb1…` 与整片 `7299a92e…` 尚未刷入。**脚本先 multipart `mode=erase` 再 `mode=write`（带每次随机 nonce；恢复平台 `/flash_chunk` 缓存键含内容 MD5+nonce），回读 `/backup?part=rootfs` 比对 MD5；不会自动复位，刷后需冷插拔重启。

## 回滚

历史版本 v6–v9、旧版 576K/3424K 回滚包及旧恢复平台备份已清理；仅保留原厂备份作为回滚来源：

- 回滚原厂：

```powershell
python .\flash_full.py ..\..\backup\flash_full_8MiB.bin
```

注意：本地 HTTP 访问需绕过系统代理（脚本已设置 `trust_env=False`；curl 需 `--noproxy '*'`）。
恢复平台源码改动快照与重建方法见 `..\build\recovery-src\README.md`。
