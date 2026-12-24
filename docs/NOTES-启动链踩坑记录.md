# r1869y（ZX297520V3）v3/v4/v5/v6 启动链踩坑记录

> 适用对象：`R1869Y` 项目的 `tools/build` 最小固定只读基座（SquashFS）+ U 盘 `R1869Y` 插件方案。
> 这些结论来自真实冷启动、Flash 回读、内核/原厂 U-Boot 静态分析与 BootLoader 诊断，修改相关脚本/分区前请先读一遍。

## 1. 只读 SquashFS 必须预建挂载点目录/符号链接

- `/mnt/userdata`、`/mnt/nvrofs`、`/mnt/imagefs` 必须存在于 SquashFS 中。
  - v3 早期缺 `/mnt/userdata`，`boot` 脚本里 `mkdir -p /mnt/userdata` 在只读根上返回 `Read-only file system`，导致 JFFS2 挂载、tmpfs 回退、`usbdisk.img` 创建、USB gadget 全部失败，表现为完全无 USB 枚举。
- 必须保留原厂 rootfs 的符号链接（均指向可写 userdata）：
  - `/etc_rw -> /mnt/userdata/etc_rw`
  - `/var -> /mnt/userdata/var`
  - `/cache -> /mnt/userdata/cache`
- 仅把 `mtd4` 刷成只读 SquashFS 时，这些目录/链接不会自动出现，必须在构建脚本（`build/make_rootfs_v3.py`）里显式创建。

## 2. 约 76 秒周期性静默复位的根因：SysEntry 没被唤醒

- 原厂 `/etc/rc` 在挂载 `imagefs`、`fs_check "normal"`（挂 `userdata`/`nvrofs`）、开启 zram 之后执行：
  ```sh
  echo 1 > /proc/sys/kernel/sysentry
  ```
- 内核中 `/proc/sys/kernel/sysentry` 的自定义处理函数 `0xc005d6c0` 在写入内容以字符 `1` 开头时调用 `up(&c0602f14)`。
- `ZTEMainThread`（PID 571）在 `0xc0244cc8` 中初始化 `c0602f14` 后阻塞在 `down_interruptible()`（`0xc0069c84`）等待这个信号量，因此未写入 sysctl 时它一直处于 `D` 状态，永远不会进入 `SysEntry`（`0xc0244db8`）。
- 只有 `SysEntry` 末尾 `0xc0245274` 调用 `run_init2()`（`0xc00f7a44`），才会执行注册在 `init2` 链上的 `zx_soft_wdt` 初始化（`0xc01677cd`），注册 misc minor 49 并启动喂狗/软看门狗线程。
- 未初始化 `zx_soft_wdt` 时，系统无任何 panic/oom 日志，约 76.0 秒精确周期被硬件看门狗复位；这是**硬件级复位**（SoC/PS/AP watchdog），不是内核主动 `reboot`。
- U-Boot `drivers/wdt/wdt.c` 中可见 `AP/PS/PHY/RPM watchdog` 相关逻辑与 `wdt_get_reboot_reason()`；`zx_soft_wdt` 未启动时无人处理看门狗。
- 结论：基座启动脚本必须在满足前置挂载条件后写一次 `echo 1 > /proc/sys/kernel/sysentry`。

## 3. 触发 SysEntry 前必须满足 NV/Init 依赖，否则会 `modem panic` 挂死

`SysEntry` 里的 `NV_Init`（`0xc024b16c`）及后续代码强依赖以下路径：

| 路径 | 要求 | 说明 |
|---|---|---|
| `/mnt/imagefs/nvrwall.bin` | 已挂载只读 JFFS2 | NV 初始化复制 `rw_work`/`rw_backup` 的源文件 |
| `/mnt/imagefs/nvrwall.hash` | 同上 | NV 校验 |
| `/mnt/imagefs/nvrwoall.bin` | 同上 | 其他 NV/固件路径 |
| `/mnt/nvrofs/nvroall.bin` | 已挂载 JFFS2 | 三个 NV 文件必须存在；缺失会尝试重新挂载/写入失败 |
| `/mnt/nvrofs/nvrowall.bin` | 同上 | |
| `/mnt/nvrofs/nvroc0wall.bin` | 同上 | |
| `/etc_rw/psnv` | 可写目录 | 必须指向 `/mnt/userdata/etc_rw/psnv`，启动时先 `mkdir -p` |

- 这些文件/目录缺失或只读时，`NV_Init` 内部的错误路径会调用 `c024add0`，进而跳到 `c04a4acc`，打印：
  ```
  *******************modem panic information start*******************
  ```
  随后系统挂死（CPU 不再响应、USB 可能仍保持枚举但网络断、无 SSH），最终被硬件看门狗复位。
- 错误示例（v4/v5 踩过的坑）：
  1. `/mnt/nvrofs` 未挂载就触发 sysentry：`NV_Init` 找 `nvroall.bin` 失败 → 尝试 `sys_mount("mtd:nvrofs", ..., MS_REMOUNT)` 失败 → 断言挂死。
  2. `/etc_rw` 符号链接缺失或 `/etc_rw/psnv` 不存在/不可写：复制 `nvrwall.bin` 失败 → 断言挂死。
- 原厂 rootfs 的启动顺序（可对照 `r1869y/vendorfs/etc/rc` 与 `fs_check`）：
  1. 挂载 `proc/sysfs/dev/tmp/devpts`
  2. `mount -t jffs2 -o ro mtd:imagefs /mnt/imagefs`
  3. `mdev -s`
  4. `fs_check "normal"`：挂载 `/mnt/userdata`（jffs2 rw）与 `/mnt/nvrofs`（jffs2 ro），并准备 `/etc_rw/psnv` 等
  5. zram swap
  6. `echo 1 > /proc/sys/kernel/sysentry`
- 我们的最小基座用 `boot` 脚本复刻上述必要步骤。**若挂载失败，应跳过 sysentry 触发并继续启动 USB/SSH 以便诊断**，避免直接进入 modem panic。

## 4. JFFS2 分区最小大小：至少 5 个擦除块（不是 2/3/4 块）

- 内核 `jffs2` 挂载检查（反汇编 `0xc00c73f0` 附近）：
  ```c
  r2 = erasesize + erasesize * 4; // 5 * erasesize
  if (mtd_size < r2) {
      printk("<3>jffs2: Too few erase blocks (%d)\n", nr_blocks);
      return -EINVAL;
  }
  ```
- 本设备 `erasesize = 32K (0x8000)`，所以 JFFS2 分区最小为 `5 * 32K = 160K`。
- 实测：
  - v4 `nvrofs 64K`（2 块）→ 内核打印 `jffs2: Too few erase blocks (2)`，无法挂载。
  - v5 `nvrofs 128K`（4 块）→ 内核打印 `jffs2: Too few erase blocks (4)`，仍然无法挂载。
  - v6 改为 `nvrofs 160K`（5 块）以满足内核下限；如后续需要更多余量可改回原厂 `224K`（7 块）。
- 不能只看自定义 `jffs2_scan.py` 能否解析节点，还必须满足内核的最小块数检查。
- 分区起点/大小都必须是 `0x8000` 对齐；`mtdparts` 由 U-Boot 根据 `mtd0` 里的分区表动态生成。

## 5. 诊断顺序/可观测性坑

- **不要在 USB gadget 启动前触发 sysentry**（除非已确认 SysEntry 一定成功）：一旦 SysEntry 触发断言挂死，USB 不会枚举，主机完全看不到设备，无法判断是 U-Boot 失败还是内核挂死。诊断版已把 gadget/RNDIS 提前到 sysentry 之前。
- 当前诊断 rootfs 的进度码（`bootmark` 写 rootfs 偏移 `0x98000`、`flashlog` 写 `0x88000`，均相对 mtd4 分区起始）：
  - `0x2000` 伪文件系统挂载完成，`0x2002` mdev 完成，`0x2003` boot 脚本开始
  - `0x2010` 脚本开始，`0x2011` zram 完成，`0x2012` userdata 挂载成功，`0x1F12/0x1F22/0x1F23` userdata 回退路径
  - `0x2013/0x1F13` usbdisk.img 创建成功/失败，`0x2014` 已存在
  - `0x2018/0x1F18` imagefs 只读挂载成功/失败
  - `0x2019/0x1F19` nvrofs 只读挂载成功/失败
  - `0x2015` gadget 启动后，`0x2016/0x1F16` br0 成功/失败，`0x2017` boot 脚本完成
  - `0x2020` sysentry 触发前，`0x2021` sysentry 触发并 sleep 2s 后，`0x2022` 全部完成
- 回读方法：设备进入 BootLoader 后加载 `loader/run/u-boot-diag.bin`，访问 `http://10.11.11.1/backup?part=rootfs` 下载整个 mtd4 分区，检查偏移 `0x88000`（magic `FLOG` / `0x474F4C46`）和 `0x98000`（magic `LBMK` / `0x4B4D424C`）。
  - 注意 Diag U-Boot 的 `/diag_log` 端点硬编码读取 Flash `0x3C0000`（旧布局），不适用于 v5/v6 rootfs 新偏移；用 `/backup?part=rootfs` 最通用。
  - 诊断块会擦除 rootfs 分区最后一个/尾部擦除块，只适用于 rootfs 使用量 < 0x88000（v6 rootfs 约 468K=0x75000，满足）。
- 正式发布前必须移除 `bootmark`/`flashlog` 调用与对应二进制，并移除脚本中的诊断标记（保留挂载与 sysentry 必要逻辑即可）。

## 6. 禁止用 `/dev/mem` 读外设寄存器

- 之前用 `peek` 读取 `0xf8305420`（SysEntry 进度寄存器候选）导致设备总线挂死、USB 掉线，只能冷插拔恢复。
- `SysEntry` 自己会写 `0xf8305420/0xf8305424`（`c02456e4` 的进度标记）以及 `0xf84010f0`、`0xf8305650` 等外设寄存器；用户态不要通过 `/dev/mem` 探测这些外设地址。
- 只读 RAM（`/dev/mem` 读 0x20000000 之后内存）在需要取证时是安全的，但要避免触碰外设区间。

## 7. Windows 刷机/工具坑

- 进入 BootLoader 需要上电瞬间 SPI 毛刺（XMC flash pin2 DO/IO1 短 GND 约 1 秒），成功时 Windows 出现 `USB\VID_19D2&PID_0256`。
- `zx_usb_download.py` 依赖 `pyusb` + `libusb-1.0.dll`：
  - Python 3.8+ 不再从当前目录搜索 DLL；必须让 `libusb-1.0.dll` 所在目录（本项目 `tools\flash`）出现在 `PATH` 中，否则 `usb.core.find()` 找不到设备（报 `NoBackendError` 或一直 Scanning）。
  - 设置 `PYTHONIOENCODING=utf-8` 可避免脚本在跳转 U-Boot 后打印 `✓` 时因 Windows GBK 控制台抛 `UnicodeEncodeError`（实际跳转已成功，只是收尾打印崩溃）。
- 整片刷写流程：BootLoader `19D2:0256` → 下载 `openloader.bin` + `u-boot-diag.bin` → 出现 RNDIS `0D00:0721` / `http://10.11.11.1`（PC 自动获得 `10.11.11.100`）→ `flash_full.py <image>` 上传并 erase/write → 设备自动 `do_reset` 进入 PMIC 待机 → 冷插拔启动。
- 只刷 rootfs：Diag U-Boot 下用 `/flash_chunk`（`part=rootfs&offset=0`），不会自动复位；仍需冷插拔启动。
- 访问设备/Diag 本地 HTTP 需绕过系统代理（`curl.exe --noproxy '*'` 或 Python `requests.Session().trust_env = False`）。

## 8. 分区布局演进摘要

| 版本 | nvrofs | uboot | imagefs | rootfs | userdata | 结果 |
|---|---|---|---|---|---|---|
| v3 | 64K (2块) @0x8000 | 160K @0x18000 | 3072K @0x40000 | 640K @0x340000 | 4224K @0x3E0000 | 基座能启动，因未写 sysentry 76s 复位；当时未挂 nvrofs |
| v4 | 64K (2块) @0x8000 | 160K @0x18000 | 4096K @0x40000 | 640K @0x440000 | 3200K @0x4E0000 | 仍 76s 复位；nvrofs 仅 2 块无法挂载 |
| v5 | 128K (4块) @0x8000 | 160K @0x28000 | 4096K @0x50000 | 640K @0x450000 | 3136K @0x4F0000 | 能进 init；nvrofs 4 块仍低于 5 块下限，挂载失败；diag2 跳过 sysentry 可正常启动 |
| v6 | 160K (5块) @0x8000 | 160K @0x30000 | 4096K @0x58000 | 640K @0x458000 | 3104K @0x4F8000 | **已验证通过**：nvrofs 挂载成功，`zx_soft_wdt` 注册，跨越 76s 无复位，`reboot`/`reboot -f` 均正常 |

## 9. 最终 v6 验证结果（干净正式版）

- 最终镜像目录：`firmware/v6/`（新项目只保留最新 v6 一套镜像；原厂备份在 `backup/`）
  - `mtd0_v6_table.bin` md5 `7bae1a65323d1ec41c431e77ffecc3fe`
  - `mtd1_nvrofs_160k.bin` md5 `49aded03f79067e0fe38458e4d8d1e76`
  - `mtd2_uboot_stock_160k.bin` md5 `8edf4b305ae84497e3011dc47b4bf257`
  - `mtd3_imagefs_full_4096k.bin` md5 `700c5db01060119a7ecf33b835323fb0`
  - `mtd4_rootfs_clean_640k.bin` md5 `3bf5a2e1cea9f673847551df17272c29`（SquashFS 实际 464.0KB）
  - `mtd5_userdata_blank_3104k.bin` md5 `de7cda482e2e54a6d5abffd0c9ecf083`
  - `flash_v6_full_8MiB.bin` md5 `718c6b025e322cca2ee6403e041e50a8`
- 干净 rootfs 已去掉 `bootmark`/`flashlog` 及所有诊断写 flash 逻辑，仅保留必要的挂载、`/etc_rw/psnv` 准备和 sysentry 触发。
- 冷启动验证：
  - `/proc/mtd`：zloader 32K、nvrofs 160K、uboot 160K、imagefs 4M、rootfs 640K、userdata 3104K。
  - `/proc/mounts`：`/mnt/userdata`（jffs2 rw）、`/mnt/imagefs`（jffs2 ro）、`/mnt/nvrofs`（jffs2 ro）全部挂载。
  - `/proc/misc`：出现 `49 zx_soft_wdt`；`/dev/zx_soft_wdt`（10,49）存在；`ps` 可见 `[zx_wdt_thread]`。
  - dmesg：`[zx soft wdt]: zx_wdt_init Success!!!`（前面有一条 `g_wdt_nv_priority=0 invalid!`，但初始化仍成功）。
  - uptime 连续跨过 76s（干净版实测到 82s+；诊断版曾到 240s+），周期性静默复位消失。
  - `/sbin/reboot`（非 -f）与 `reboot -f` 均能重启，重启后 zx_soft_wdt、挂载、R1869Y U 盘、三插件均自动恢复。
- 插件验证：
  - `F:\PLUGINS\{SSH,WIFI,ADB}` 持久化在 U 盘 FAT，重启后 plugin-mgr 自动校验加载，dropbear/wifi-manage/adbd 均运行。
  - SSH `admin/r1869y` 正常；WIFI.TXT 热更新可被 wifi-manage 检测并生成 `/tmp/wifi/wpa_supplicant.conf`、保存 `/mnt/userdata/srv/wifi.conf`；测试后已恢复模板。
- 已知独立问题（不阻塞启动/复位修复）：
  - **WiFi 硬件接口未创建**：AIC SDIO 驱动启动时识别到 `mmc0:9f95` SDIO 卡并打印 `wifi dev register`，但系统没有 `wlan0` / `wlan0-vxd` netdev，因此 wpa_supplicant/udhcpc 会退出。wifi-manage 自身解析/热更新/配置生成已验证正常；后续需补 AIC 用户态初始化（原厂由 zte_ufi 等通过 `/dev/wifi_device` ioctl 完成）或在插件里实现该 ioctl 流程。
  - **ADB offline**：adbd 运行、Windows 绑定 MI_03，但 `adb devices` 显示 `0123456789ABCDEF offline`；未定位，可能与 vendor adbd/协议握手或驱动有关。
- 另一个已修复的坑：busybox 非 `-f` 的 `/sbin/reboot`、`poweroff`、`halt` 只给 PID1 发信号，旧 `init_v3.c` 收到 SIGTERM 仅 sync 不重启，导致普通 `reboot` 无效。现 `init_v3.c` 处理 SIGTERM→`RB_AUTOBOOT`、SIGUSR1→`RB_HALT_SYSTEM`、SIGUSR2→`RB_POWER_OFF`。

## 10. 关键调试记录与时间线（供后续复查）

1. **现象确认（v3/v4）**
   - 真实冷启动链 zloader → 原厂 U-Boot → Linux 3.4.110-rt140 → `init_v3` 已跑通，USB `19D2:0581`（RNDIS + mass_storage + adb）、`R1869Y` U 盘、SSH、插件都能工作。
   - 但系统精确约每 **76.0 秒**静默复位；`/proc/kmsg` 无 panic/soft wdt 日志；`ps` 里 PID 571 `[ZTEMainThread]` 始终为 `D` 状态；`/proc/misc` 没有 49，`/dev/zx_soft_wdt` 不存在。
   - 删掉 WIFI/ADB 插件只保留 SSH 仍 76s 复位，排除插件/ squashfs 空间/看门狗喂狗用户进程问题。

2. **内核取证与静态反汇编**
   - 只读 RAM dump（`/dev/mem` 读物理 0x20000000 起的 RAM，安全）确认内核虚拟地址与物理地址偏移 `0x9fc00000`，匹配 `kernel_full.bin` 反汇编。
   - `/proc/sys/kernel/sysentry` 的 sysctl 表项 data=0xc0602ec8，自定义 handler 在 `0xc005d6c0`：写入首字节 `'1'` 时调用 `up(&c0602f14)`；`ZTEMainThread` 入口 `0xc0244cc8` 初始化该信号量后循环 `down_interruptible()`（`0xc0069c84`），因此未写 sysctl 就一直睡在 D 状态。
   - `SysEntry` 位于 `0xc0244db8`，末尾 `0xc0245274` 调 `run_init2()`（`0xc00f7a44`）；init2 回调表中包含 `zx_soft_wdt` 初始化（`0xc01677cd`，misc minor 49 + `zx_wdt_thread`）。
   - 原厂 U-Boot `drivers/wdt/wdt.c` 含 AP/PS/PHY/RPM watchdog 及 `wdt_get_reboot_reason()`，进一步说明 76s 复位来自硬件看门狗，而非 Linux panic。

3. **手动触发 sysentry 暴露第二层坑**
   - 在 v4（未挂载 imagefs/nvrofs、无 /etc_rw 符号链接）直接 `echo 1 > /proc/sys/kernel/sysentry`：网络立刻断、USB 保留但无响应，等看门狗复位。
   - 反汇编 `NV_Init`（`0xc024b16c`）发现它读写 `/mnt/nvrofs/nvro{all,rowall,c0wall}.bin`、`/mnt/imagefs/nvrwall.bin|nvrwall.hash`、`/etc_rw/psnv/*`；错误路径调用 `c024add0` → `c04a4acc`，会打印 `*******************modem panic information start*******************` 后挂死。
   - 对照原厂 rootfs（`backup/mtd4_rootfs.bin`）确认 `/etc_rw -> /mnt/userdata/etc_rw`、`/var`、`/cache` 是原厂已有符号链接；原厂 `/etc/rc` 与 `fs_check "normal"` 先挂 imagefs、userdata、nvrofs 再写 sysentry。

4. **v5 逐步定位：JFFS2 最小 5 块**
   - 构建 diag2 rootfs：加入 bootmark 进度码（rootfs 偏移 0x98000）与 flashlog（0x88000），把 gadget 放到 sysentry 之前，并在挂载失败时跳过 sysentry。
   - 回读 bootmark 见 `0x2000,0x2002,0x2003,0x2010,0x2011,0x2012,0x2013`，证实内核已进 init_v3 并走到 usbdisk.img 创建，挂在触发 sysentry 之后。
   - diag2 完整启动日志：`imagefs mounted ro` 成功、`WARN: nvrofs mount failed`；手动挂载后 kmsg 打印 `jffs2: Too few erase blocks (4)`（v4 64K 为 `(2)`）。
   - 反汇编内核 jffs2 mount 检查（`0xc00c73f0`）：`r2 = erasesize * 5; cmp mtd_size, r2; 不足则 EINVAL`。所以 v5 的 128K(4 块) 仍不够，v6 改为 160K=5 块后挂载成功。

5. **v6 最终验证与诊断清理**
   - v6 冷启动：imagefs/nvrofs 均挂载；`/proc/misc` 出现 49；`/dev/zx_soft_wdt` (10,49) 存在；`zx_wdt_thread` 运行；kmsg `[zx soft wdt]: zx_wdt_init Success!!!`；uptime 跨过 76s 并稳定持续。
   - 普通 `/sbin/reboot` 与 `reboot -f` 均重启成功；重启后挂载、R1869Y、插件、zx_soft_wdt 自动恢复。
   - 测试 WIFI.TXT 热更新（写入 `TestAP_R1869Y`）：wifi-manage 生成 wpa 配置并尝试启动 wpa_supplicant/udhcpc；因系统无 `wlan0`/`wlan0-vxd` netdev 而退出（独立问题）；测试后已恢复模板并删除测试产生的 `/mnt/userdata/srv/wifi.conf`。
   - 正式 rootfs 移除 bootmark/flashlog 及所有诊断写 flash 逻辑并重新刷写；新项目只保留 v6 最终镜像与 docs 调试记录，旧 v3/v4/v5 镜像、回读/试验文件、构建缓存不迁移。
   - 原厂固件备份完整保留在新项目 `backup/`（含 `flash_full_8MiB.bin` md5 `f91bf33deebb8aa4d829de8142f9e551`、`flash_dump_20261222_uboot_failsafe.bin` md5 `888bec7d1d2219b86cccdf577cb35583` 及 mtd0–mtd5）。

## 11. 恢复平台（Web Failsafe U-Boot）专用精简与重建（2026-12-23）

- 目标：把通过 BootLoader `19D2:0256` 加载到设备 RAM 的自编恢复 U-Boot 固定为 R1869Y 专用版本，去掉无关/危险入口并缩小体积。
- 删减内容：
  - 前端：删除 4 个 Flash Profile 覆盖按钮（128M/64M NAND、强制 16MB/8MB）、Bootargs 页签及 OpenWrt/MF761W/AM206 预设，以及 `switchFlashProfile`/`loadBootargs`/`applyPreset`/`saveBootargs`/分块上传/`rebootDevice` 等 JS；只保留“固件刷写 / 备份导出 / 闪存分区”3 个页签，上传上限 8MB。
  - 后端：`failsafe.c` 删除 `diag_*`、`stock_boot`、`reboot_handler`、`set_flash_profile_handler`、`memtest_handler`、`get/set_bootargs_handler`、`/booting.html` 路由及 upgrade 特判；`version_handler` 固定输出 `U-Boot ... [R1869Y Web Failsafe v6]` / `Flash: XM25QU64C 8MB SPI NOR`。
  - 驱动：`zx_flash.c/.h` 改为 NOR-only：删除 NAND/BBM/坏块 API、profile 覆盖、16MB/NAND 分区表、`mtdparts` 生成、逻辑分区换算、uboot-mirr；只保留 `XM25QU64C 8MB (0x20 0x41 0x17)` 与 v6 六分区默认表。
  - 板级：`board_late_init` 直接注册 RNDIS + `zx_flash_init()` + `run_command("httpd")`，不再检查复位键/构造 bootargs/走 stock boot；不再编译 `zx_stock_boot.c`。
  - 配置：禁用 BOOTSTD/BOOTM*/CMD_BOOT*/CMD_ELF/CMD_GO/CMD_RUN/CMD_*ENV/CMD_NET/CMD_BOOTP/CMD_TFTPBOOT/CMD_MEMORY/LZMA/ZLIB/TOOLS_FIT/HASH/AUTOBOOT 等。
- 网络：恢复平台默认 IP 由 `192.168.72.1` 改为 `10.11.11.1`（静态默认、DHCP 回退、启动打印、页面展示、刷机脚本与文档统一；DHCP 池 `10.11.11.100~200`，PC 获得 `10.11.11.100+`）。
- 界面：重做为深色现代控制台风格（深色玻璃拟态卡片 + 靛蓝/青色渐变强调色 + 左侧设备信息栏 + 右侧分段标签），纯内嵌 CSS/JS 无外链；`index.html` 6,866B、`style.css` 8,905B、`main.js` 6,522B、`flashing.html` 3,080B、`fail.html` 631B、`404.html` 458B，gzip 合计 10,647B（原 15,937B，-33.2%）；`booting.html` 及其 gz/o 已移除。离线预览 `docs/recovery-ui-preview.html` 已在 in-app 浏览器验证三页签且无 console error。
- 体积：`u-boot.bin` 308,760B → 175,024B（-133,736B，-43.3%），md5 `9a42d33650fc3261f9cfe9a43807adc3`；旧版备份在 `tools/flash/legacy/`，新版已更新到 `tools/flash/u-boot-diag.bin`（`tools/flash/checksums.txt` 同步）。新版 `u-boot.bin` 字符串检查：`10.11.11.1` 存在，`192.168.72.1`、`NAND`、`/flash_profile`、`/get_bootargs`、`/memtest`、`/diag`、`/reboot`、`/booting.html` 均为 0；符号仅保留 `flash_chunk_handler`/`flash_step_handler`/`version_handler`/`zx_flash_poll` 等必要入口。
- 重建坑（配置依赖）：
  - 禁用 `CONFIG_USB` 会导致 `failsafe/failsafe.o: undefined reference to dm_usb_gadget_handle_interrupts`；必须保留 `CONFIG_USB=y` 及 `CONFIG_DM_USB`/`CONFIG_DM_USB_GADGET`/`CONFIG_USB_GADGET`/`CONFIG_USB_GADGET_DWC2_OTG`/`CONFIG_USB_ETHER`/`CONFIG_USB_ETH_RNDIS`。
  - 禁用 `CONFIG_CMD_MEMORY` 后，`CONFIG_CMD_RANDOM`（依赖 `CMD_MEMORY && (LIB_RAND || LIB_HW_RAND)`）和 `LIB_RAND` 被 syncconfig 丢掉，`net/mtk_httpd.o` 报 `undefined reference to rand`；原代码仅用 `rand()` 生成上传 ID，已把 `net/mtk_httpd.c` 改为单调非零 `upload_id_seq`，无需恢复随机库；`configs/zx297520v3_defconfig` 中残留的 `CONFIG_LIB_RAND=y` 也已清除。
  - 清理死代码后 `spifc_write_fifo` 未使用告警消除；剩余 `-z norelro ignored`（ld）与 `CONFIG_OF_EMBED` 提示为无害原有告警。
- 构建环境：arm-none-eabi-gcc 13.3.1、make 4.4.1、zig cc 0.14.1 经 `tools/ubtools/hcc.sh` 作为 HOSTCC；PATH 顺序与命令见 `tools/build/recovery-src/README.md`。完整源码树在临时目录 `...\loader\src_uboot\7520v3-u-boot-main`，修改前备份在同级 `orig_backup/`，改动文件快照已复制到项目 `tools/build/recovery-src/`。
- 验证状态：新版已完成编译/静态核对与离线页面预览，**尚未替换设备 RAM 中的旧 Diag U-Boot**；设备当前仍运行旧版恢复平台（`192.168.72.1`，USB RNDIS `0D00:0721` 在线），Flash 中为已验证的 v6 干净固件。要实测新版需上电瞬间短接 XMC flash pin2 重新进入 `19D2:0256`，再执行 `zx_usb_download.py -e -1 openloader.bin -2 u-boot-diag.bin`，然后在 `http://10.11.11.1` 验证页面/分区表/备份（真正刷写前仍需确认）。

### 11.1 界面二次重做与复查修正（2026-12-23）

- 另一 Agent 将界面重做为浅色工业工具风：浅灰底 + 白色卡片、单一蓝色强调（`#245ff2`）、系统无衬线字体 + 等宽数字、内联 SVG PCB 装饰、步骤编号（1 选择刷写目标 / 2 选择固件文件 / 3 核对 MD5 和刷写目标）、“设备详情”和“操作指南”弹窗；仍只保留固件刷写/备份导出/闪存分区 3 个页签，适配 R1869Y + XM25QU64C 8MB + v6。新增 `tools/build/preview_recovery.py`（生成单文件离线预览）与 `tools/build/pack_recovery.py`（minify-html 0.18.1 + zopfli 0.4.3 网页压缩）；构建时用 `WEB_GZIP=python .../pack_recovery.py`。该版产物 173,472B、md5 `e5f224b9c0e3e88b29c1887d45f873d9`、六资源 gzip 合计 9,096B，已备份为 `tools/flash/legacy/u-boot-diag-173472.bin`。
- 复查发现并修复的 4 个问题：
  1. **预览弹窗无法关闭**：in-app 浏览器使用未授予 `allow-forms` 的沙箱 iframe，`<form method="dialog"><button>关闭</button></form>` 提交被拦（console: `Blocked form submission ... allow-forms`）。已将两个弹窗改为 `<button onclick="this.closest('dialog').close()">关闭</button>`，真实页面与预览均可关闭，不再依赖表单提交。
  2. **预览 `alert()` 被忽略**：同一沙箱未授予 `allow-modals`，备份按钮/校验提示无反馈（console: `Ignored call to 'alert()'`）。已在 `main.js` 增加 `notify()` 页面内 toast（`#toast`，2.8s 自动隐藏），替换 6 处 `alert()`；`preview_recovery.py` 的模拟提示也改用 `notify()`。
  3. **预览成功页按钮偏左**：`button` 默认 `display:flex` 使“返回预览”未居中；增加 `.result>button{margin:auto}` 后居中（仅预览追加按钮受影响）。
  4. **完整源码树仍为旧 UI**：项目 `recovery-src` 快照已更新，但 Temp 完整源码树 `...\7520v3-u-boot-main\failsafe\fsdata` 还是旧深色页面；已把快照同步回完整源码树并重新构建，避免后续 make 回退旧界面。构建工具 `make.zip`/`zig.zip` 曾解压到 `tools\bin`、`tools\zig-x86_64-windows-0.14.1` 后又不存在，重新解压后构建成功；`minify-html`/`zopfli` 用 `pip install --target ...\pydeps` 临时目录 + `PYTHONPATH` 验证，未污染全局 Python。
- 最终产物（已替换 `tools/flash/u-boot-diag.bin` 并更新 `checksums.txt`）：**173,664B**，md5 `23c4edc4fb8c8483ee4f3d116d0f6a5d`；六资源 gzip 合计 **9,278B**（index 2,733 / main.js 3,153 / style.css 2,458 / flashing 403 / fail 311 / 404 220），默认 gzip 回退 9,894B。六个 gzip 流与 `pack_recovery.py` 对项目源文件的输出逐字节一致。
- 复查验证：
  - 离线预览（file://）在 in-app 浏览器通过：设备详情/操作指南弹窗开关、备份 toast、空文件 toast、选择文件/上传模拟/确认刷写/成功页返回按钮居中，三页签正常，console 无错误。
  - 从最终 `u-boot-diag.bin` 解压出六个压缩资源，经本地 Python mock HTTP 服务（/version、/get_flash_info、/get_partitions、/upload、/flash_step）实测**压缩后的真实页面代码**：分区表 7 行、上传 549B 文件返回真实 MD5 `4b922de0d9c2822c44ef2f94329088a3`、确认后跳转 `/flashing.html`、erase(0→183→366)→write(0→275) 轮询到“刷写与回读校验成功”；console 仅 `favicon.ico` 404，无 JS 错误。
  - Edge CDP 移动视口 390×844、360×800、320×720 下 `scrollWidth == innerWidth`，无横向溢出；桌面 1024×768 布局正常。
  - 二进制字符串检查仍为：`10.11.11.1` 存在，`192.168.72.1`/`NAND`/`/flash_profile`/`/get_bootargs`/`/memtest`/`/diag`/`/reboot`/`/booting.html` 均为 0；`firmware/v6`、`backup`、`tools/flash` checksums 全部 ALL_OK。
- **上机验证（2026-12-23）**：设备进入 BootLoader `19D2:0256` 后，用 `zx_usb_download.py -e -1 openloader.bin -2 u-boot-diag.bin` 将 173,664B 新版下载到 DDR `0x21DF0000` 并运行，RNDIS `0D00:0721` 枚举成功；`/version` 返回 `U-Boot 2027.01 [R1869Y Web Failsafe v6]` / `Board: R1869Y...` / `Flash: XM25QU64C 8MB SPI NOR` / `Version: U-Boot 2027.01-rc1 (Dec 23 2026 - 11:34:31 +0800)`。
- 上机验证细节：
  - DHCP 服务器：用 UDP 68→67 发送 DISCOVER 探测，设备返回 OFFER `10.11.11.100`（server 10.11.11.1 / mask 255.255.255.0 / gw 10.11.11.1 / lease 3600s）；但 Windows RNDIS 网卡（以太网 6，MAC DE-AD-BE-EF-00-00）未自动续租，保持 169.254.62.92，`ipconfig /renew` 挂起；最终通过管理员 UAC 执行 `netsh interface ipv4 set address name="以太网 6" static 10.11.11.100 255.255.255.0` 后访问成功（PC 网卡静态 IP 仍保留，恢复 DHCP 用 `netsh interface ipv4 set address name="以太网 6" source=dhcp`）。
  - HTTP 只读验证：`/`、`/style.css`、`/main.js`、`/flashing.html`、`/fail.html` 均 200 且 `Content-Encoding: gzip`；`/404.html` 返回 404；`/get_flash_info` 返回 `XM25QU64C 8MB | ID: 0x204117 | ... | Quad SPI ... | QE set, self-test OK (SR2=0x02) ...`；`/get_partitions` 返回 7 项（zloader/nvrofs/uboot/imagefs/rootfs/userdata/raw，v6 偏移/大小正确）。
  - 旧路由 `/flash_profile`、`/get_bootargs`、`/set_bootargs`、`/memtest`、`/diag`、`/reboot`、`/booting.html` 全部 404。
  - 备份：`/backup?part=rootfs` 返回 655,360B，`Content-Disposition: attachment; filename="r1869y_rootfs_backup.bin"`，md5 `3bf5a2e1cea9f673847551df17272c29` 与 v6 干净 rootfs 完全一致；`/backup?part=full` 返回 8,388,608B（因 userdata 为 rw 运行态，整片 md5 与干净整片镜像不同属正常）。
  - 页面（in-app 浏览器实测 `http://10.11.11.1/`）：标题/版本/型号/恢复模式/分区表 7 行正常；设备详情与操作指南弹窗可开可关；备份页 6 个分区按钮正常；分区表点 rootfs“刷入”联动回刷写页并选中 rootfs；空文件点击上传提示 toast“请选择有效的固件文件”；console 仅 `favicon.ico` 404。
  - **未在设备上执行 `/upload`、`/flash_step` 或任何 Flash 写入**；上传/擦除/写入流程仅由本地 mock 验证，设备 Flash 中仍是已验证 v6 固件。

### 11.2 172,488B 版本重建与上机验证（2026-12-23 16:xx）

- 本轮用户改动：前端重排页签/布局稳定性（`#toast` 固定节点、`syncTarget()`、`loadParts()` 保留状态、上传校验完成仅当刷写面板可见时滚动、CSS 固定容器高度/预留给滚动条）；`failsafe.c` 改为路由表 + 统一 `file_handler()`（仅注册路由可访问资源，空路由返回 404 页面）；`board_late_init` 与 `start_web_failsafe` 去除重复 USB/RNDIS 初始化；`pack_recovery.py` 增加可选 `--terser` 步骤（保留 `$`/`backup`/`loadParts` 全局名），zopfli 迭代提高到 80。
- 重新编译：同步项目 `recovery-src` 的 `failsafe.c`、`zx297520v3.c`、`fsdata/*` 到 Temp 完整源码树；临时下载 Node 22.11.0 便携版到 `tools\node-v22.11.0-win-x64`，`npm install --prefix %TEMP%\r1869y-web-tools terser@5.44.1`，用 `WEB_GZIP=python .../pack_recovery.py --terser .../terser` 构建（Python 依赖 `minify-html 0.18.1` + `zopfli 0.4.3` 在 `tools\pydeps` + `PYTHONPATH`）。
  - 构建产物：**172,488 B**，md5 `2ed8eaa5f860b455e27777b4a736029c`，版本串 `U-Boot 2027.01-rc1 (Dec 23 2026 - 16:03:59 +0800)`。
  - 与项目发布产物 `tools/flash/u-boot-diag.bin`（172,488 B，md5 `755ac1e1a7dca31536db78dc2c6813e1`，版本串 `15:55:29 +0800`）逐字节对比：仅 4 个字节不同，位于 `0x2468b..0x24690` 的构建时间字符串；六个内嵌 gzip 资源与对项目源码运行 `pack_recovery.py --terser` 的输出逐字节一致（220 / 311 / 403 / 2,741 / 2,932 / 2,511，合计 9,118 B）。只出现原有 `-z norelro ignored` 链接告警。结论：现有发布产物与本轮重建等价，保留现有产物（md5 755ac…）写入设备。
- 上机踩坑（BootLoader 会话过期/假在线）：设备显示 `19D2:0256`，但直接运行 `zx_usb_download.py` 连续两次在 `BootROM Sync` 60s 超时；用 pyusb 探测发现写 EP `0x01`（OUT）`0x5A` 直接 `USBTimeoutError`，设备端并未消费端点。原因不是脚本或新版固件，而是设备此前停在 BootLoader 但未彻底断电，CPU 并未真正重新进入可下载的 BootROM 状态。按“彻底拔掉 USB 等 2 秒 → 短接 XMC flash pin2 到 GND → 保持短接插回 USB 约 1 秒后松开”操作后，BootROM/Openloader 同步均为 0.00s，下载 172,488B 到 DDR `0x21DF0000` 成功。
- 上机实测（加载发布产物 `755ac1e1a7dca31536db78dc2c6813e1`，PC RNDIS 静态 IP `10.11.11.100/24`）：
  - `GET /version` → 200：`U-Boot 2027.01 [R1869Y Web Failsafe v6]` / `Board: R1869Y (Sanechip ZX297520V3, Cortex-A53 32-bit AArch32)` / `Flash: XM25QU64C 8MB SPI NOR` / `Version: U-Boot 2027.01-rc1 (Dec 23 2026 - 15:55:29 +0800)`。
  - `GET /get_flash_info` → 200：`XM25QU64C 8MB | ID: 0x204117 | Size: 8 MB | Quad SPI ... QE set, self-test OK (SR2=0x02) ...`；`GET /get_partitions` → 7 项 v6 分区（zloader 32K / nvrofs 160K / uboot 160K / imagefs 4096K / rootfs 640K / userdata 3104K / raw 8192K）。
  - 页面：`/`、`/index.html`（5,655B gzip）、`/style.css`（7,234B）、`/main.js`（5,948B，`application/javascript`）、`/flashing.html`（540B）、`/fail.html`（342B）均 200 + `Content-Encoding: gzip`；`/404.html` 与 `/favicon.ico`、旧路由 `/flash_profile` `/get_bootargs` `/set_bootargs` `/memtest` `/diag` `/reboot` `/booting.html` `/no_such_route` 均 404（返回 404 页面）。
  - 备份：`/backup?part=rootfs` 返回 655,360B，`Content-Disposition: attachment; filename="r1869y_rootfs_backup.bin"`，md5 `3bf5a2e1cea9f673847551df17272c29` 与 v6 干净 rootfs 完全一致。
  - 页面（in-app 浏览器 `http://10.11.11.1/`）：3 个页签切换时 header/aside/article/nav/footer 的 getBoundingClientRect 完全一致（位移 0）；设备详情/操作指南弹窗可开可关；空文件上传 toast 正常；自定义分区下拉选 rootfs → target=rootfs/640KB，输入 raw → 下拉自动同步 raw/8MB；分区表点 rootfs“刷入”联动选中 rootfs；备份页 6 个按钮正常；console 仅 `favicon.ico` 404。
  - Edge CDP 移动视口 390×844 / 360×800 / 320×720：`scrollWidth == innerWidth`（390/360/320），分区表 7 行渲染正常，无横向溢出。
  - 未在设备上执行 `/upload`、`/flash_step` 或任何擦除/写入；设备 Flash 仍是已验证的 v6 干净固件。PC RNDIS 网卡（以太网 6）当前仍为静态 `10.11.11.100/24`，恢复 DHCP 用管理员执行 `netsh interface ipv4 set address name="以太网 6" source=dhcp`。

### 11.3 v7：nvrofs 改 32K SquashFS、释放 128K 并入 userdata（2026-12-23 17:xx）

- 背景分析：mtd0 仅 1 个 32K 擦除块，无法再缩；mtd1（nvrofs，原 160K/5 块）内容为 3 个 NV 文件（`nvroall.bin` 1,572,864 B、`nvrowall.bin` 32,768 B、`nvroc0wall.bin` 4,096 B），原厂 JFFS2 有 595 节点（587 inode，68B 头共 39,916 B，占 inode 字节 67.4%；压缩载荷 19,270 B），v6 已重排到 5 块（2 块用、3 块空闲）。内核 JFFS2 要求分区 ≥5 擦除块（160K），所以保持 JFFS2 无法缩分区；但 3 个 NV 文件解出后用 xz 压仅约 5.4 KB，打 32K 块 SquashFS 镜像仅 12,288 B，可放进 1 块 32K。正常运行时 mtd1 本就只读挂载（`-o ro`），运行期 NV 写入在 userdata 的 `/etc_rw/psnv`，因此改只读 SquashFS 不影响运行期写入。
- v7 布局（8MiB/256 块）：mtd0 zloader 32K @0x000000；mtd1 nvrofs **32K** @0x008000（SquashFS XZ，12,288 B + 0xFF 补齐）；mtd2 uboot 160K @0x010000；mtd3 imagefs 4096K @0x038000；mtd4 rootfs 640K @0x438000；mtd5 userdata **3232K/101 块** @0x4D8000。mtd0 表仍 8 项，与 v6 表仅 6 字节不同、与原厂备份仅 11 字节不同；zloader 头与代码未动。
- 源码/构建：
  - `overlay_v3/etc/init.d/boot`：nvrofs 挂载改为优先 `mount -t squashfs -o ro /dev/mtdblock1 /mnt/nvrofs`，失败自动回退 `jffs2 -o ro`，同一 rootfs 兼容 v6/v7；重编 rootfs bytes_used 475,136 B，MD5 `d521dcbb5c11a1cae23752e816f51d29`。
  - 新增 `tools/build/build_v7_images.py`：从 `backup/mtd1.bin` 解 JFFS2（LZMA 固定 props lc=0/lp=0/pb=0/dict=8192 + 4 个 NONE 节点，逐节点校验 data CRC），重建 3 个 NV 文件（MD5 `4b4093…`/`3df7b3…`/`e705cc…`），用 gensquashfs `-c xz -X level=6 -b 32768` 生成 12,288 B SquashFS 并补 0xFF 到 32K；按 `build_v6` 同一方式重打包 imagefs（MD5 保持 `700c5db0…`）；生成 101 块空白 userdata（101 cleanmarker）、v7 mtd0 表与整片镜像到 `tools/build/out/v7/`。整片 MD5 `7aa2dfae7a2c56df3696851f2ad4d4a3`；nvrofs 32K 镜像 MD5 `afbe59981c2c9e075695c0f8d27837b3`；userdata 3232K 空白镜像 MD5 `0a1a6162…`。
  - 恢复平台源码按 v7 更新：`zx_flash.c` scan_addrs/默认分区/回退偏移、`zx297520v3.c`/`failsafe.c` 版本串与 `fsdata` 页面（footer/布局 v7/占位 `0x438000`/mock 分区），重编产物 **172,472 B**、MD5 `cd160ab675562bc3c20bc04cb4ed5667`，6 个 gzip 资源合计 9,115 B；旧版 172,488 B 存 `tools/flash/legacy/u-boot-diag-172488-v6.bin`。`preview_recovery.py` 同步 v7 并重生成 `docs/recovery-ui-preview.html`。
- 刷入与设备验证（经用户 question 确认后执行）：
  - 刷前导出当时设备 8MiB Flash 到 `tools/build/out/v7/rollback_v6_flash_before_v7.bin`，MD5 `e8899116e45d36fd6e3a51c85d323677`（mtd0–mtd4 与 v6 干净镜像一致，仅 mtd5 因运行后数据不同）。
  - 用 RAM 中旧恢复平台执行 `flash_full.py out/v7/flash_v7_full_8MiB.bin`，erase/write 两阶段均 `done=1`；写完后设备进入待机/停止响应，冷插拔后正常启动 v7。
  - 冷启动验证：USB 枚举 `19D2:0581`（RNDIS+mass storage+adb），U 盘 `R1869Y`（F:）出现；PC RNDIS 网卡 `以太网 7` 设静态 `192.168.7.2/24` 可 ping/SSH `192.168.7.1`（为只读检查，按正常插件流程把 `plugins/SSH` 复制到 `F:\\PLUGINS\\SSH`，dropbear 自动启动）。
  - `/proc/mtd`：`zloader 00008000 / nvrofs 00008000 / uboot 00028000 / imagefs 00400000 / rootfs 000a0000 / userdata 00328000`，erasesize 均 `00008000`。
  - `/proc/mounts`：`/dev/mtdblock5 /mnt/userdata jffs2 rw`、`/dev/mtdblock3 /mnt/imagefs jffs2 ro`、`/dev/mtdblock1 /mnt/nvrofs squashfs ro`；`/tmp/log/boot.log` 记录 `nvrofs mounted ro (squashfs)`、`mounts: img=1 nv=1`、`sysentry triggered`。
  - `/mnt/nvrofs` 三文件 MD5 `4b4093…`/`e705cc…`/`3df7b3…` 与 SquashFS 镜像一致；`/etc_rw/psnv` 已由 NV_Init 写入 `rw_work/rw_backup/work_flag/backup_flag/fac_flag/nvrwall.hash`；`df -k /mnt/userdata`：总量 3232K，初始已用 516K、可用 2716K。
- v7 恢复平台上机（经提问确认后重新短接 pin2 进入 `19D2:0256`，下载 `out/v7/u-boot-diag-v7.bin` 172,472 B 到 RAM）：`/version` 返回 `U-Boot 2027.01 [R1869Y Web Failsafe v7]` / `Dec 23 2026 - 17:34:58 +0800`；`/get_flash_info` 正常；`/get_partitions` 返回 7 项 v7 分区；页面/资源均 200 gzip、旧路由 404；只读备份 `nvrofs` 32768 B（MD5 `afbe5998…` 与 SquashFS 镜像一致）、`rootfs` 655360 B（MD5 `d521dcbb…`）、`imagefs` 4194304 B（MD5 `700c5db0…`）、`uboot` 163840 B（MD5 `8edf4b30…`）均一致；页面显示 v7 布局、7 行分区表、占位 `0x438000`，console 仅 `favicon.ico` 404。未在恢复平台中执行上传、擦除或写入。
- 回滚：整片刷 `firmware/v6/flash_v6_full_8MiB.bin`（MD5 `718c6b025e322cca2ee6403e041e50a8`）；原厂回滚仍用 `backup/flash_full_8MiB.bin`。注意 v7 整片会清空 userdata（首次启动由模板与 NV_Init 重建）。

### 11.4 v8：mtd3 imagefs 裁剪空块 + JFFS2 2K->4K 节点合并（2026-12-23 18:xx）

- mtd3 分析：v7 imagefs 4096K/128 块，37 个原厂文件、2,228 节点（37 dirent + 2,191 inode）；inode 中 2,005 个 `compr=0`、186 个 LZMA；1,933 个节点 dsize 恰为 2,048 B；1,933 个 2K 块头开销 68 B×2,191=148,988 B；前 124 块有数据，后 4 块全 0xFF。文件本身是原厂 stock 产物（cpuap/cpuphy 已 LZMA、nvr* 已 LZMA、evb_cpurpm 等），未重编，仅可优化容器。
- v8 做法：
  - 只对 32 个纯 `compr=0` 文件（cpuap/cpuphy 等）合并节点：按 4,000 B 数据块 + 68 B inode 头重建（4,068 B/节点；8 个/32K 块=32,544 B，块尾余 224 B）。**关键坑**：若用 4,096 B 数据块，68+4096=4,164 B，每 32K 块只能放 7 个，块尾浪费 ~3.6KB/块，合并后反而只能装 127 块；改用 4,000 B 后 122 块装下。
  - 5 个含 LZMA 节点文件（nvrwall.bin、nvrwoall.bin、evb_cpurpm.img、fotaflag、simflag/hash 相关）保留 189 个原厂节点字节/版本/CRC 不动；37 个 dirent 原字节不动。
  - 合并后 inode 节点 2,191→1,170（981 合并 + 189 原厂），总节点字节 4,038,220→3,968,792，加 dirent 1,956，imagefs 共 122 块（3904K，3,997,696 B），MD5 `b338e268ddb75f8999dcabf4483a8056`。离线解码验证 37 个文件名称/内容/权限/大小/uid/gid 与 v7 逐字节一致，全部节点 CRC 通过。
  - 布局 v8：mtd0 zloader 32K @0x0；mtd1 nvrofs 32K @0x8000（沿用 v7 SquashFS）；mtd2 uboot 160K @0x10000；mtd3 imagefs **3904K/122块** @0x38000（ends 0x408000）；mtd4 rootfs 640K @0x408000；mtd5 userdata **3424K/107块** @0x4A8000（v7 101 块 + imagefs 释放 6 块=192K）。mtd0 表仍 8 项；整片 8MiB MD5 `a8fec43d2407560dd2b3288dee977c0b`；空白 userdata MD5 `4268a44cf64ca2d19a568d25f0e80efd`。新增 `tools/build/build_v8_images.py`，输出 `out/v8/` 并提升到 `firmware/v8/`；rootfs/nvrofs/uboot 内容沿用 v7。
  - 恢复平台源码同步 v8（zx_flash 默认分区/scan_addrs/回退偏移、版本串、页面/footer/占位符 `0x408000`/mock imagefs 3904K、userdata 3424K），重编 **172,472 B**、MD5 `cff88bfeb1199958a8594edc54f67b5b`，gzip 资源合计 9,114 B；旧 v7 存 `legacy/u-boot-diag-172472-v7.bin`；`preview_recovery.py` 重生成 v8 预览。
- 刷入与验证（经 question 确认）：
  - 刷前备份当前 v7 Flash 到 `tools/build/out/v8/rollback_v7_flash_before_v8.bin`（MD5 `94a606e186f3155a45a35b709ef4be6a`），再用 RAM 恢复平台刷 `out/v8/flash_v8_full_8MiB.bin`（erase/write 均 done=1），冷插拔启动。
  - 冷启动实测：`/proc/mtd` 为 zloader 32K / nvrofs 32K / uboot 160K / imagefs `0x003d0000`（3904K）/ rootfs 640K / userdata `0x00358000`（3424K）；`/proc/mounts` 中 `/mnt/imagefs jffs2 ro`、`/mnt/nvrofs squashfs ro`、`/mnt/userdata jffs2 rw`；`/tmp/log/boot.log` 有 `imagefs mounted ro`、`nvrofs mounted ro (squashfs)`、`sysentry triggered`。
  - `/mnt/imagefs` 37 个文件全部可读且大小正确（stock U-Boot 与内核均成功解析合并后的 4,000B 节点，未出现 JFFS2 读取错误）；`/etc_rw/psnv` 正常写入；`df -k /mnt/userdata` 3424K（已用 516K、可用 2908K）。重新把 `plugins/SSH` 放 U 盘 F:\PLUGINS\SSH 用于 SSH 只读验证。
  - v8 恢复平台重新进入 BootLoader（19D2:0256）下载 RAM 实测：`/version` 返回 `U-Boot 2027.01 [R1869Y Web Failsafe v8]` / `Dec 23 2026 - 18:12:15 +0800`；`/get_partitions` 返回 imagefs 3904K@0x38000、rootfs 640K@0x408000、userdata 3424K@0x4A8000 等 7 项；只读备份 imagefs 3,997,696 B（MD5 `b338e268…` 与镜像一致）、nvrofs 32768 B、rootfs 655360 B、uboot 163840 B 均一致；页面显示 v8 布局与 7 行分区表、占位 0x408000，console 仅 favicon.ico 404；未执行写入。
- 回滚：`firmware/v7/flash_v7_full_8MiB.bin`（MD5 `7aa2dfae7a2c56df3696851f2ad4d4a3`）或 `firmware/v6/flash_v6_full_8MiB.bin`。


### 11.5 v9：plugin-mgr 动态控制接口、Web 管理页与系统资源监控（2026-12-23 19:xx）

- 目标与范围：在 v8 布局（mtd0..mtd5 完全不变）基础上仅更新 mtd4 rootfs，提供插件动态加载/卸载/更新、状态查询/启停/启用禁用/日志、Web 管理页面与系统资源监控；U 盘插件机制保留，本地源 `/mnt/userdata/srv/plugins/<id>/` 同名优先。
- plugin-mgr（70,384 B，Zig `arm-linux-musleabi -Os -static -s`）：
  - 新增 `/tmp/run/plugin-mgr.sock`（0600）与内置 `plugin-mgr ctl` CLI：`list`、`status/info`、`start`、`stop`、`restart`、`enable`、`disable`、`scan/reload/update`、`uninstall/remove`、`log`；单行 JSON，失败 `ok:false` 且 CLI rc=1（无参数 rc=2）。
  - 状态文件 `/mnt/userdata/srv/plugin-mgr.state`（`ID=0/1`，先写 `.tmp` 再 rename 原子替换）；`STOP` 只设运行期 `manual_stop`，`DISABLE` 持久写 0，`enable/start/restart` 写 1。
  - 本地源扫描：`local_tree_sig` 用文件名/大小/mtime/ino/mode 签名；U 盘源保留原 FAT 轮询，U 盘镜像瞬时打不开时保留已有 U 盘插件（不误停）；cfg 解析失败/正在写时保留旧版；U 盘插件与本地插件冲突时本地优先；`uninstall` 大小写不敏感（按已加载 id 定位目录），只删本地源，U 盘插件提示在 PC 删除；本地插件被删后自动回退加载 U 盘同名插件。
  - 回滚：新版本启动后 5 秒试用（`has_old` 或 `health_port>0`）；`health_port` 到期 TCP 连接 `127.0.0.1:port` 失败 → 停止新版、恢复 `.old` 目录与元数据、重启旧版并记录 `failed_sig`；5 秒内进程退出同理；SHA-256 校验/入口不存在等校验失败时恢复旧版并记录 `failed_sig`；同一坏签名不重复尝试，直到源内容签名变化；`STOP/DISABLE` 取消试用时清理 `.old` 副本释放 tmpfs。
  - **踩坑 1（实测发现并修复）**：`ctl start/restart/scan` 启动常驻插件时 CLI 一直等不到 EOF 挂起。原因：`spawn_plugin` fork 后子进程继承了 `serve_ctl_client` 的已连接 socket `cfd`（以及监听 socket/镜像 fd），服务端 `close(cfd)` 后子进程仍持有副本，客户端 read 等不到 EOF。修复：子进程在 `execl` 前关闭 fd 3..1023（stdin/out/err 已 dup2），`cfd` 与监听 socket 设 `FD_CLOEXEC`，响应写改为循环写。修复后 `start/restart/enable/disable/scan` 立即返回。
  - **踩坑 2（测试现象，非 bug）**：本地测试用两次独立写入 `PLUGIN.CFG` 再写 `run.sh`，2 秒轮询可能抓到“新 CFG + 旧脚本”或“新脚本 + 旧 CFG”的中间签名，触发额外一次 apply（日志可见两次 v4 apply）。规避：更新本地插件先替换除 `PLUGIN.CFG` 外的文件（带 `sha256=` 清单），最后写入 `PLUGIN.CFG`；若不完整会被校验拒绝并保留旧版。新版/旧版备份在 `/tmp/plugins/.old/<id>`。
- Web 管理页（`webd` + 页面）：
  - `src/webd.c` → `prebuilt/webd` 68,196 B 静态 musl ARM、无依赖。监听 `0.0.0.0:8080`，单线程、IPv4、`Connection: close`，静态文件优先 `/mnt/userdata/srv/web`，缺失回退只读 `/usr/share/web`（防止用户删页面后失联）；`/api/*` 直连 `/tmp/run/plugin-mgr.sock`（不 fork ctl 进程）。
  - 路由：`GET /api/health`、`GET /api/system`、`GET /api/list`、`GET /api/status?id=`、`GET /api/log?id=&bytes=1..8192`、`POST /api/action`（表单 `action=start|stop|restart|enable|disable|scan|uninstall&id=`）；id 限 `[A-Za-z0-9_-]{1,20}`，bytes 限 1..8192，非法 400；静态路径拒绝 `..` 与 `\`；未知 API 404、未知方法 405、只接受 HEAD/GET/POST。
  - 页面源文件 `tools/build/web/{index.html,style.css,app.js}`：中文单页，无外链无字体/图标 CDN；插件统计卡 + 系统资源面板 + 插件卡片（状态徽章/版本/来源/PID/健康端口/试用/保留旧版/失败次数/暂存目录）+ 操作按钮（日志、启动/停止/重启/启用/禁用/卸载；U 盘插件卸载按钮禁用并提示在 PC 删除）+ 日志弹窗（8 KB 尾日志，2 秒刷新，Esc 关闭）+ toast + 2.5 秒列表刷新。对 `WEB` 自身停止/禁用/卸载/重启弹出强提示（前两者本页断开，重启 1~2 秒恢复）。
  - **系统资源监控（后补需求）**：`GET /api/system` 解析 `/proc/stat`（整体 CPU 两次采样差值，首次调用 `usleep(120ms)`，后续用上次缓存）、`/proc/meminfo`（total/free/buffers/cached/可用/swap；本内核无 MemAvailable 时用 free+buffers+cached）、`/proc/uptime`、`/proc/loadavg`（负载与 running/procs）、`/proc/mtd`（6 分区名称/大小/挂载/读写）、`statvfs("/mnt/userdata")`（总量/已用/可用/百分比）；本内核 tmpfs `/tmp` 的 `statfs` 返回 0 块，改为递归统计 `/tmp` 普通文件占用与数量（含插件暂存）。页面 3 秒刷新，进度条阈值 ≥78% 琥珀、≥92% 红；注意本机 `/proc/loadavg` 启动后会从 38 左右缓慢回落（内核原始值，照实显示），字段单位均为 KiB。
  - **首启播种**：`make_rootfs_v3.py` 打包 `/usr/share/web/*`、`/usr/share/web-plugin/{PLUGIN.CFG,run.sh,webd}`；`overlay_v3/etc/init.d/boot` 在 `/mnt/userdata/srv/.web_seeded` 不存在时复制到 `/mnt/userdata/srv/plugins/WEB/` 与 `/mnt/userdata/srv/web/`，chmod、写标记、sync。标记存在后不再覆盖（卸载 WEB 可持久生效）；手动删除页面文件仍由 rootfs 回退兜底。WEB 插件 `PLUGIN.CFG` 含 `health_port=8080`，由 plugin-mgr 自身试用/监管。
  - 离线预览：`tools/build/preview_web.py` 把 `web/*` 与 mock `fetch()`（模拟 4 个插件、/api/system 数据、启停/禁用/卸载/日志）内联成单文件 `docs/plugin-web-preview.html`（约 38 KB，无外链），真实浏览器打开验证渲染与交互无错误。
- 实机验证（经用户 question 确认后仅刷 mtd4，未动分区表/userdata；完整矩阵见 `docs/v9-plugin-report.html`）：
  - 最终 rootfs `firmware/v9/mtd4_rootfs_clean_640k.bin` 655,360 B，MD5 `f37880f0f04e269d2442e3c1002c734b`，SquashFS bytes_used 507,904 B（496.0 KB，77.5%，0xFF 余量 144 KB）；整片 MD5 `ae04f3aa69dc7a749e6c6609cbe5a1bf`。
  - 恢复平台 v8（172,472 B，RAM）`/flash_chunk` 刷 rootfs：擦除 2,145 ms、写入 1,653 ms，回读 655,360 B MD5 一致（`ROOTFS_VERIFY_OK`）；冷启动 `/proc/mtd` 与 v8 布局一致、`sysentry triggered`。
  - 清空 `/mnt/userdata/srv` 后最终冷启动：boot.log 出现 `seeding WEB plugin and /mnt/userdata/srv/web` / `WEB seeded: PLUGIN.CFG run.sh webd`；`srv/plugins/WEB/webd` MD5 `f61924ca6c5e68a9bf72ab806f671ec1`（68,196 B）、`srv/web` 三文件 MD5 `1b70a16f…` / `fdc7e370…` / `e830118c…` 与构建一致；`ctl list` 显示 SSH（usb，pid 677）与 WEB（local，health_port 8080，pid 678）running，`WEB v1 stable after update`；`df -k /mnt/userdata` 已用 572K / 可用 2,852K。
  - plugin-mgr 功能实机验证（最终 rootfs 之前一版同源 plugin-mgr 70384 B 完成，后续仅加 webd 监控逻辑未改 plugin-mgr）：本地 DEMO 动态加载/scan/status/info/log/stop/start/restart/disable/enable；错误 id/命令 rc=1、无参数 rc=2；本地 HLTH（dropbear 监听 2222）v1→v2 健康更新稳定、v3 不监听 2222 健康检查失败回滚 v2 并抑制重试、v4 正常、v5 258 ms 退出回滚 v4、v6 错 SHA-256 保留 v4 且不重试、v7 正确 SHA-256 稳定；U 盘 UTST v1 加载、本地 UTST v9 覆盖且 U 盘不反覆盖、`uninstall ssh` 被拒保留 SSH、`uninstall utst` 小写删除本地回退 U 盘 v1、U 盘 v2 热更新、v3 崩溃回滚 v2、v4 错 hash 保留 v2、删除 U 盘目录自动停止；冷重启后 `DEMO=0` 保持禁用、被手动 stop 的 HLTH v7 自动恢复（2222 端口 5 秒后开放）、`enable DEMO` 写 1 并运行；测试插件随后清理（`/mnt/userdata/srv` 保留默认 WEB 种子/页面）。设备 busybox ash 关闭了 `$((...))` 算术支持，测试脚本改用无算术循环；dropbear 可用于制造真实 TCP 监听 `health_port`。
  - Web 实机验证：静态页面与大小/哈希一致；`/api/health`、`/api/system`、`/api/list`、`/api/status`（含小写）、`/api/log` 正常；`../etc` 非法 id 400、bytes=99999 400、`/api/nope` 与 `/nope.txt` 404、`/..%2Fetc%2Fpasswd` 400、HEAD 200 无 body、PUT 405；POST `/api/action` 经 HTTP 驱动本地 DEMO2 scan/stop/start/restart/disable/enable/log/uninstall 全流程成功，`uninstall SSH` 返回 `plugin is in U-disk PLUGINS; remove it on PC`，bogus action 400；真实浏览器（in-app Chromium）打开实机页面：系统面板/插件卡片渲染正常、扫描 toast、SSH 日志弹窗与 Esc 关闭正常，控制台 0 错误；最终 `/api/system` 实测 CPU 0.3%、load [21.51, 5.86, 1.99]、uptime 51 s、procs 84/running 1、mem 10,684 / 22,160 KiB（47.9%）、avail 11,476 KiB、缓存/缓冲 3,972 KiB、Swap 0 / 12,284 KiB、userdata 572 / 3,424 KiB（16.7%）、tmp 512 KiB / 17 文件、mtd 6 项。
  - 文档与预览：`docs/v9-plugin-report.html`（单文件，内嵌实机截图，无外链）、`docs/plugin-web-preview.html`（单文件 mock 预览）、`docs/resource-layout-report.html` 更新为 v9（496.0 KB rootfs、572K userdata、保留恢复平台 172,472 B 组成与功能占用）；`tools/flash/flash_full.py` 与 `flash_rootfs_chunk.py` 默认路径改指 `firmware/v9/`，`tools/flash/checksums.txt` 同步更新。
- 后续可选：Web 页面上传插件包（zip/tar，本地源安装/更新）、`WEB` 自身热更新流程、WiFi/ADB 遗留问题、路线 A 自动恢复平台（仍暂缓，见 TODO）。

### 11.6 v9 最终态：新控制台、统一网关 10.11.11.1、软件重启进 BootLoader 与闪存分区使用率（2026-12-23 21:xx）

- 另一 Agent 的新版 Web 控制台已并入 v9：深色“插件控制台”（插件管理 / 系统监控双页、筛选搜索、资源趋势、实时日志、诊断快照导出），源文件 `tools/build/web/`，新增 `tools/build/pack_web.py` 生成 `prebuilt/plugin-web.zip`（压缩包 13,347 B，解压 app.js 15,156 / index.html 3,630 / style.css 12,247 B = 31,033 B）；`make_rootfs_v3.py` 优先用 `pack_web.assets()`（ZIP 注释指纹与源码匹配时）写入 `/usr/share/web/`，不匹配则直接用源码。重打包命令（本机可用临时工具链）：`PATH` 加 `%TEMP%\opencode\tools\node-v22.11.0-win-x64`，`PYTHONPATH` 加 `%TEMP%\opencode\pydeps`（minify-html 0.18.1 / zopfli 0.4.3），`--terser %TEMP%\r1869y-web-tools\node_modules\terser\bin\terser`。
- 网关统一为 BootLoader 同地址 `10.11.11.1`：`overlay_v3/etc/init.d/boot` 的 `ifconfig br0 10.11.11.1 netmask 255.255.255.0 up`；`overlay_v3/etc/udhcpd.conf` 改为 `start 10.11.11.100 / end 10.11.11.200`（仍不提供 router/DNS 选项，PC 保留默认路由）。PC 侧 RNDIS 网卡（以太网 7）从 `192.168.7.2/24` 改为静态 `10.11.11.100/24`（无网关）；普通权限终端无权限修改（拒绝访问），最终用 `Start-Process powershell -Verb RunAs` 提权脚本改成。SSH `admin@10.11.11.1`、Web `http://10.11.11.1:8080/`。
- **软件重启进 BootLoader 调研与实测**：
  - 官方内核文档（Documentation/arch/arm/zte/zx297520v3.rst）：BootROM USB 下载模式（19D2:0256）可由 Boot PIN 短接 GND 或 **zloader 第 3 字节（偏移 0x2）改成非 0x5A** 进入；进入后若几秒内没有 USB 下载命令，会自动继续正常启动。可永久启用。
  - Linux 内直接写 mtd0 被内核拒绝：`mtdflash write /tmp/mtd0_bl.bin /dev/mtd0` 的 `MEMERASE` 返回 EROFS；mtdchar 16 字节写入（0x5A→0x58）返回 EROFS；`/dev/mtdblock0` pwrite 成功但底层不落盘。对比 mtd1/mtd2/mtd3/mtd4 同值 16 字节写入：mtd1/mtd3/mtd4 成功，mtd2(uboot) 同样 EROFS → **vendor 内核只读保护 mtd0(zloader) 与 mtd2(uboot)**（两者 `flags=0xc00`、`MEMISLOCKED=0`，非硬件锁；`MEMUNLOCK` EINVAL）。
  - 改用恢复平台写 mtd0：`POST /upload` 字段 `zloader`（32,768 B，MD5 `c36180eb827eb75a1ca0a4de0bf69e73`）→ `GET /flash_step?mode=erase`（erase_ms=133）→ `mode=write`（write_ms=68）。注意：随后尝试 `GET /backup?part=zloader` 导致恢复平台断连/挂起（不要用该接口读 zloader）。
  - 冷插拔实测（zloader 0x58）：Windows PnP 时间线显示 `VID_19D2&PID_0256` 出现约 **8.1 秒**后消失，约 3 秒后 `VID_19D2&PID_0581` 正常 Linux 枚举；Linux 自动启动正常，`/usr/sbin/mtdflash dump` 读回 mtd0 MD5 仍为 `c36180eb…`（0x58）。
  - 正常 Linux → BootLoader：PC 先运行 `zx_usb_download.py -e -1 openloader.bin -2 u-boot-diag.bin` 监听，再 SSH 执行 `sync; reboot -f`；实测约 3.7 s 捕获 19D2:0256、0.0 s/0.03 s 同步、4.6 s 完成 openloader+u-boot-diag 下载并跳转、9.8 s 恢复平台 `http://10.11.11.1/` 就绪（无需短接）。已固化为 `tools/flash/boot_to_bootloader.py`（默认 `--host 10.11.11.1`，`--wait-only` 仅监听）；`tools/flash/zloader_usb_boot.py restore|enable` 用于恢复平台下写回原始 0x5A（`firmware/v9/mtd0_v9_table_orig.bin`，MD5 `044d735c…`）或再次开启。一次软重启测试曾出现下载成功但恢复平台未枚举、设备停在 19D2:0256 无响应（需冷插拔；随后重试成功）——若遇此情况冷插拔并在 8 秒窗口监听即可。
- **闪存分区使用率/剩余空间（新需求）**：
  - `src/webd.c` `/api/system` 的 `mtd[]` 增加 `used_kb/free_kb/use_pct`：userdata 实时 `statvfs`；其余分区首次统计 `/dev/mtdX` 中非 0xFF 字节并缓存（静态分区，首次 `/api/system` 约 0.85 s，后续约 0.03 s）。数值：mtd0 12/20 KiB 37.0%（zloader 修改版非 FF 12,130 B）、mtd1 12/20 KiB 37.3%、mtd2 145/15 KiB 90.6%、mtd3 3861/42 KiB 98.9%、mtd4 498/142 KiB 77.8%、mtd5 16.8%（statvfs）。webd 从 68,196 B 增至 **69,004 B**（MD5 `59fd18c6cdaaa082c7203486f1cba7bb`）。
  - 新版控制台 `index.html` 表头加“使用率/剩余空间”，`app.js` mtd 行输出 `use_pct.toFixed(1)+'%'` 与 `kb(free_kb)`（使用率单元格 title 显示 used/size）。重新执行 `pack_web.py` 得新 ZIP（13,347 B，app.js 15,156 / index.html 3,630 / style.css 12,247；MD5 分别 `502c9f49843bf77599fb81c236586e99` / `1c6c354d117c6648427c6cad36f52570` / `bc8d8e33449cc44b9dd8f89e5f102cf7`）；`preview_web.py` 离线预览同步更新并验证无外链、表格列/数据与 0 控制台错误。
  - 实际部署：先热更新设备 userdata（WEB/webd + srv/web 三文件）实机验证 API 与浏览器表格；随后重建 rootfs（SquashFS 512,000 B / 500.0 KiB / 78.1%，MD5 `1bf67307957d06a1f7b7230c76998c98`）与完整 v9 镜像（整片 MD5 `816bddac933312039d8bb2f6bf9c0d10`）；`build_v9_images.py` 现把 mtd0 第 3 字节由 0x5A 改 0x58 并另存 `mtd0_v9_table_orig.bin`，固件 v9 整片与当前设备 mtd0/mtd4 一致。
  - 用 `boot_to_bootloader.py` 软件进入恢复平台 → `flash_rootfs_chunk.py out/v9/mtd4_rootfs_clean_640k.bin` 写入并回读校验 `ROOTFS_VERIFY_OK`（erase 2,140 ms、write 1,660 ms）→ 冷插拔后最终验证：br0 `10.11.11.1`、`/usr/share/web` 与 `/mnt/userdata/srv/web` 三文件 MD5 一致、WEB/webd 与 `srv/plugins/WEB/webd` MD5 `59fd18c6…` 一致、plugin-mgr ctl list 显示 SSH(usb) + WEB(local, health_port 8080) running、mtd0 dump MD5 `c36180eb…`、userdata 已用 580K / 可用 2844K（16.9%）、`/api/system` 返回 mtd 使用率/剩余空间全字段、真实浏览器 `#monitor` 页新表列显示正确、控制台 0 错误。
- 资料同步：`firmware/v9/` 更新为新 mtd0/mtd4/full + `mtd0_v9_table_orig.bin`；`tools/build/README.md`、`tools/flash/README.md`、`README.md`、`docs/TODO-后续待办事项.md`、`docs/resource-layout-report.html`、`docs/v9-plugin-report.html`、`docs/plugin-web-preview.html`、`tools/flash/checksums.txt`（新增两个脚本哈希）全部同步。

### 11.7 v10：自定义 `.xil` 插件包（XIL1869Y）、同名 `.cfg` 快照/重载、内存监控与恢复平台刷写坑（2026-12-23）

- **自定义 `.xil` 包格式**：不复用 ZIP/TAR，定义 `XIL1869Y` v1：128 字节小端文件头（魔数 `XIL1869Y`、版本 1、头长 128、manifest 长度、文件数、flags、payload_offset、payload_size、manifest_sha256、payload_sha256、24 字节保留 0）+ UTF-8 清单 + 顺序 payload。清单要求 `format=1`、`system=R1869Y`、`id`、`entry`，可选 `name/version/autostart/health_port/cfg/cfg_default`，`file=<path>,<mode>,<size>,<sha256>` 1..64 行；路径限相对、≤63 字节、≤4 段、禁止 `..`/反斜杠/逗号/`PLUGIN.CFG`；mode 仅 0644/0755；payload ≤2 MiB；入口必须可执行；整包大小严格等于 128+manifest+payload。其他项目的 `.xil` 会因魔数或 `system` 不符被拒绝（C 端报 `bad magic (not a .xil package for R1869Y)` / `package is not for system R1869Y` / `missing system=R1869Y`）。PC 工具 `tools/xil_pack.py`（pack/inspect/verify/unpack/list）纯标准库；`tools/build/make_plugin_packages.py` 生成 `plugins/packages/{WIFI-1,SSH-1,ADB-1,WEB-1}.xil`（WEB 由 `web-plugin/` + `prebuilt/webd` 临时拼装）。
- **同名 `.cfg` 与内存快照语义**：本地插件存放 `/mnt/userdata/srv/packages/<名字>.xil` + 同名 `<名字>.cfg`（Web 上传固定 `<ID>.xil`，同 ID 更新保留已有 `<ID>.cfg`）。`plugin-mgr` 启用/重载时解包 `.xil` 到 `/tmp/plugins/<ID>/`，同时把 `.cfg` 快照到 `/tmp/plugins/<ID>/<名字>.cfg`，进程环境变量 `PLUGIN_CFG=<快照路径>`、`PLUGIN_CFG_DISK=<磁盘 cfg 路径>`、`PLUGIN_DIR=<stage>`。`cfg=1` 且磁盘 cfg 缺失时在启用/重载时初始化默认 cfg：有 `cfg_default=<包内模板>` 则复制模板字节，否则写入 `# R1869Y plugin <ID> default configuration\n`；默认内容 SHA-256 在扫描时用于预测候选签名（`pkg_disk_candidate_sig`），保证 cfg 创建前后签名一致、不会反复触发“磁盘有更新”。
- **磁盘更新不自动影响已启用版本**：`plugin_should_apply()` 对已加载插件（`loaded=1`）只比较组合签名（包内容签名 FNV(manifest_sha,payload_sha) + 同名 cfg 内容 SHA-256），不同则仅置 `has_update=1, disk_sig=cand.sig` 并记录日志，不停止/不替换 stage；相同则清除 `has_update`。`scan_and_apply()` 仅对未加载插件自动 apply；U 盘/本地目录同样遵守（原 U 盘目录热更新行为改为需重载）。删除磁盘源仍会在扫描后停止插件；显式 `uninstall` 同时删除本地 `<ID>.xil` 与同名 `.cfg`（`remove_local_pkgs_for_id`）。
- **Web 重载/重启到最新版**：`plugin-mgr ctl reload <ID>`（`webd` `POST /api/action action=reload&id=`）用全局 `g_reload_id/g_reload_result` 让本次 `scan_and_apply()` 强制重读磁盘最高优先级候选并 `apply_plugin`（旋转旧 stage→`.old`、重新解包/快照 cfg、重启、5 秒试用与健康检查），成功清 `has_update`，失败恢复旧 stage/旧 cfg 元数据并保持 `has_update=1`；试用期失败（`reap_plugins`/`supervise` 回滚）也设置 `has_update=1, disk_sig=bad_sig` 以便 Web 显示可重试。`restart` 仍只重启当前内存快照；`ENABLE` 若 `has_update=1` 先强制重载再启动；`START` 使用已加载快照。`apply_plugin` 生成失败/启动失败回滚分支返回 -1，`plugin_apply_result()` 统一记录 `failed_sig` 与 reload 结果。
- **Web 上传 `.xil`**：`webd` 新增 `POST /api/upload`（原始请求体，≤2 MiB；改 `handle_client` 先解析路径再按上传/普通请求分别限制 Content-Length，流式 8K 写 `/mnt/userdata/srv/packages/.incoming.tmp` 不占大内存）；先校验 8 字节魔数 `XIL1869Y`，再 `ctl_cmd_timeout("INSTALL",15s)`；`plugin-mgr` `install_package()` 完整校验（头/清单/每文件+整体 SHA-256）后原子 rename 为 `<ID>.xil` 并 `scan_and_apply()`：首次安装/未加载→直接启用返回 `pending=false`；已加载→只标记 pending 并返回 `pending=true, loaded_version=<当前版本>`，保留当前运行版，等待用户重载。`webd` 静态文件/其他 API 不变；`/api/system` meminfo 扩展 `shmem_kb/slab_kb/sreclaim_kb/sunreclaim_kb/kernel_stack_kb/page_tables_kb/anon_kb`。
- **每插件内存统计**：`plugin-mgr` 在 `ctl_add_plugin_obj()` 调用 `plugin_mem_scan()`：读 `/proc/<pid>/stat`，`strrchr(')')` 后按 token 取 pgrp(idx2)/session(idx3)/rss 页数(idx21，field 24)，累加 `pid==target || pgrp==target || session==target` 的进程 RSS（`sysconf(_SC_PAGESIZE)/1024` 换算 KiB）与进程数；未运行返回 0。`/api/list` 每插件新增 `mem_kb/procs`，另加 `packaged/format/pkg/cfg/cfg_disk/has_update`。实测设备 webd(pid 669) pgrp/session=669、stat rss=33 页，dropbear(pid 667) rss=53 页（内核统计值，RSS 为共享页重复计数，界面标注 RSS 合计）。
- **新版控制台 UI（按用户反馈迭代）**：操作列仅保留图标（日志/停止或启动/重载/更多，title/aria-label 提示）；PID 列改为两行 `PID / 内存`（内存值按插件高亮色）；“内存使用率”顶部卡改为组成条，与 CPU/存储卡同样的右侧指标槽（同位置 15px 高）：顺序为 系统 → 缓存 → 空闲 → 各运行中插件（插件段全部排在条的最末尾，按内存降序，颜色：WEB 薄荷绿、SSH 青蓝、WIFI 黄绿、ADB 紫，其他插件哈希取色；非插件段灰/蓝灰/深灰弱化）；悬停段即时显示 `#memtip` 浮层（名称/数值/百分比），其余段渐隐、当前段提亮加描边，同时高亮表格中对应插件行与内存文字；`资源明细` 标题补 `flex` 与 `mem` 图标，统一与“资源趋势/闪存分区”一致；资源明细新增 系统内存/插件内存（逐项列 WEB/SSH…）/内存构成/内核页表 等行。
- **预置包与 rootfs**：`plugin-mgr` 70,384→99,440 B（MD5 `31bb6c77fa7c6a367b566063e5e8d8f6`），`webd` 69,004→71,300 B（MD5 `a6997c6cffd411240264f2e9962becfa`），`plugin-web.zip` 16,437 B（解压 app.js 21,760 / index.html 3,798 / style.css 13,800 = 39,358 B）；rootfs SquashFS 512,000→544,768 B（532.0 KiB / 83.1%，0xFF 余 108 KiB，mtd4 MD5 `2f13f89c24ccd28aecc2ff91c6f8b0ad`），整片 `flash_v10_full_8MiB.bin` MD5 `50d47d08c23e341563882d61e8f99764`，mtd0 沿用 v9 0x58（`c36180eb…`）。`tools/build/build_v10_images.py` 生成 `out/v10/` 并复制到 `firmware/v10/`；`/etc/init.d/boot` mkdir 列表增加 `/mnt/userdata/srv/packages`。
- **恢复平台 `/flash_chunk` 幂等缓存踩坑（重要）**：`failsafe.c` 的 `last_chunk_valid` 重试保护只比较 `mode + flash_addr + chunk_len`，不校验内容。第二次仅刷 rootfs（同 part=rootfs、offset=0、len=655360）被误判为 retry，返回上次缓存的 `erase_ms/write_ms` 且不写 Flash，`/backup?part=rootfs` 回读仍是旧 MD5 `df347d0d…`（`ROOTFS_VERIFY_MISMATCH`）。另外 U-Boot httpd 只解析 `multipart/form-data`，纯 `application/x-www-form-urlencoded` 会 400 Bad Request。规避：`tools/flash/flash_rootfs_chunk.py` 改为两遍 multipart：`mode=erase` + `len=655360`（走 mode=1，写缓存 key 与上次 mode=0 不同）→ `mode=write` + 文件块（mode=2，key 又不同），实测 erase 2135 ms、write 1709 ms，回读 MD5 与 `firmware/v10/mtd4_rootfs_clean_640k.bin` 一致（`ROOTFS_VERIFY_OK`）。后续若重编恢复平台 U-Boot，应把内容哈希/随机号加入重试缓存 key。
- **升级保留 userdata 的注意点**：仅刷 rootfs 不会触发 boot 脚本重新播种 `/mnt/userdata/srv/web` 与 `srv/plugins/WEB`（`.web_seeded` 已存在），旧版已播种的 webd/页面仍会运行；实测时需 SSH 热更新 `srv/plugins/WEB/webd` 与 `srv/web/*`（或删除 `.web_seeded`/目录后重启）才能看到新 UI；整片刷写（userdata 清空）则自动播种新文件。U 盘上旧 `PLUGINS/SSH` 目录仍可被新管理器识别，本地 `packages/*.xil` 优先。

### 11.8 v10 最终态：U 盘根目录插件、raw DEFLATE/puff、FAT 写入器与 data/ 同步、WEB 端口 80、最终 UI（2026-12-23 23:xx）

- **U 盘根目录插件**：用户要求 `F:\SSH.xil` 直接放 U 盘根目录，不再用 `PLUGINS/`。`plugin-mgr` 的 U 盘扫描改为 `fat_list_dir(&fs, 0, root, 128)` 直接遍历根目录 `*.xil` + 同名 `.cfg`；旧 `PLUGINS/` 目录不再扫描。`make_usbdisk_v3.py` 模板改为根目录 `WIFI.TXT` + `README.TXT`，支持 `python make_usbdisk_v3.py out.img file...` 追加 8.3 根文件（如 SSH.xil）；当前设备 U 盘镜像已通过 Windows `F:\` 替换为 `SSH.xil`（240,666 B）并生成 `data/ssh`、`data/web`。
- **`.xil` raw DEFLATE 压缩 + puff 内存解压**：header `flags bit0=1` 表示 payload 为 raw DEFLATE，`payload_size` 仍为未压缩总长，`payload_sha256` 对未压缩数据计算，`reserved` 前 8 字节改存 `stored_payload_size`（保留 16 字节 0；`flags=0` 时 stored 必须 0，兼容旧未压缩包）。`tools/xil_pack.py` 默认 `zlib.compressobj(9, DEFLATED, -15)` 压缩（`--no-compress` 可关），压缩率约 50%：WIFI 841,019→457,372 B、SSH 455,135→240,666 B、ADB 106,469→53,636 B、WEB 71,741→40,336 B。设备端内置 zlib 许可的 `puff.c/puff.h`（Mark Adler，raw inflate）；`pkg_parse` 读 header+manifest 后 `pkg_inflate_payload()` 校验 puff 返回值/输出长度/输入消耗，`pkg_verify_all()` 对解压后 buffer 校验整体+每文件 SHA-256；`pkg_extract_ref()` 将从内存 buffer 写文件并逐文件校验；`install_package`/`pkg_cache_get`/`pkg CLI` 全部走同一路径。实测 `plugin-mgr pkg verify/unpack` 压缩 SSH/CFGTEST 通过，字节篡改 `FAIL inflate failed`；未压缩旧包继续通过。
- **FAT 写入器与插件数据目录约定**：内核 `/proc/filesystems` 无 vfat/fat，不能挂载 `usbdisk.img`，因此在 `plugin-mgr.c` 内置极简 FAT12/16/32 写入器（`fatw_*`，约 700 行）：FAT 表读写（双 FAT 同步）、簇分配/释放、目录缓冲读写与簇扩展、LFN 长文件名（UTF-16 条目+校验和）、8.3 短名别名生成与去重、创建/更新/删除文件、递归确保目录、根目录写文件。调试子命令 `plugin-mgr fatw sync|export|rootwrite IMG ...` 在设备 `/tmp/test.img`（模板副本）上验证：嵌套目录/LFN `wifi.conf`/更新/删除/rootwrite 覆盖后 Python 独立解析 FAT 通过（FAT copies 一致、链正常、内容 MD5 一致）。
  - 每个插件获得本地工作目录 `/tmp/plugin-data/<id小写>`，spawn 设置 `PLUGIN_DATA`、`TMPDIR`、`PLUGIN_DATA_USB=data/<id>`；`plugin_data_prepare()` 在 apply/重载时先从 U 盘 `data/<id>/` 导出到本地并同步建目录；`scan_and_apply()` 末尾对每个插件计算本地数据签名（名/大小/内容 FNV），变化时 `fatw_sync_plugin_dir` 同步到 U 盘 `data/<id>/`（含删除本地已删文件 `fatw_prune_missing`），`fsync` 后更新 `data_sig`。
  - 实测 CFGTEST（cfg=1+模板）经 `POST /api/upload` 上传后：自动建 `CFGTEST.cfg`；`$PLUGIN_DATA/counter.txt` 从 1 开始，reload 后变 2（U 盘导出+增量），改磁盘 cfg→`has_update=true` 运行快照不变→reload 快照变 `greeting=edited-config/18082` counter=3→上传 v2 `pending=true,loaded_version=1` 运行仍 v1→reload v2 counter=4 且 cfg 保留自定义→卸载清理 xil/cfg；下载 `usbdisk.img` 独立解析确认 `data/cfgtest/counter.txt=4`、`sub/state.txt=hello 4`、`data/ssh/dropbear.pid`、`data/web`；重启后 `F:\data\ssh\dropbear.pid` 更新为新 pid 667，Windows 可读（需重新枚举 USB 刷新缓存）。
  - U 盘根目录包 `cfg=1` 缺 `.cfg` 时 `pkg_snapshot_cfg` 调 `fatw_root_write_file` 写回默认 `<base>.cfg`（不再只读内存快照）。
  - `SSH/run.sh` 改用 `PID="${PLUGIN_DATA:-/tmp/run}/dropbear.pid"`，`WIFI/run.sh` 的 `WM_SAVED="${PLUGIN_DATA:-/mnt/userdata/srv}/wifi.conf"`，`build_plugins_v3.py` 同步。
- **WEB 统一为本地包 + 端口 80**：用户明确 Web 管理端口为 **80**（先误改 5080 后纠正）。`webd.c` 默认 `port=80`；`web-plugin/PLUGIN.CFG` `health_port=80`、`run.sh` `exec "$D/webd" -p 80`。`make_rootfs_v3.py` 不再复制 `/usr/share/web-plugin` 目录，改为现场用 `web-plugin/`+`prebuilt/webd` 经 `xil_pack.pack_dir` 生成 `/usr/share/packages/WEB.xil`（40,336 B）；`/etc/init.d/boot` 首启把 `/usr/share/web/*` 复制到 `srv/web`、`WEB.xil` 复制到 `srv/packages/`。当前设备从旧 userdata 升级：用 SSH `ctl install /tmp/WEB.xil`（返回 pending=true）→`ctl reload WEB`→`rm -rf /mnt/userdata/srv/plugins/WEB`；验证 80 端口 `GET /` 3795 B、`/api/health`、`/api/list` 正常，8080/5080 已关闭；`ctl list` 显示 WEB/SSH 均为 `format=package`、pkg_size 40,336/240,666、data=data/web、data/ssh、health_port 80/0、files[] 列表。
- **UI 最终迭代（按用户逐条反馈）**：
  - 操作列仅图标（日志/启停/重载/更多，title+aria-label）；来源显示“本地包/U 盘包”。
  - 列 `健康端口` 替换为 `包大小`（API 新增 `pkg_size`，显示 `.xil` 压缩后大小：WEB 39.4 KiB、SSH 235.0 KiB）。
  - 内存使用率卡改为组成条（与 CPU/存储同槽位同高 15px）：顺序 系统→缓存→空闲→各运行中插件（插件段全部在最右；WEB 薄荷绿/SSH 青蓝/WIFI 黄绿/ADB 紫/哈希取色；插件段 `min-width:8px` 便于悬停）；鼠标移入 `mouseenter` 即时浮层 `#memtip`（名称/数值/百分比）、其余段 `opacity:.28`、当前段提亮描边，对应插件表格行加 `.memhot` 高亮；`/api/list` 每插件 `mem_kb/procs`（真实 WEB 124–128 KiB、SSH 212 KiB）。
  - `资源明细` 标题补 `flex`+`mem` 图标与其它标题统一；新增 系统内存/插件内存（逐项）/内存构成/内核页表 等行。
  - 插件详情改**左右两栏**（`dialog#modal.detail` 900px）：左侧 dl 信息（含包大小/数据目录/配置/健康端口），右侧 `filetree` 用 `├─/└─/│` 前缀的树形结构展示包内目录、文件名、大小、权限；`/api/list` 每插件新增 `files:[{path,size,mode}]`（从 stage 扫描，排除生成的 PLUGIN.CFG 与 cfg 快照）。
- **最终产物**：rootfs SquashFS **561,152 B / 548.0 KiB / 85.6%**，MD5 `d1efc83fe3bf9869ebefe1454c948bbe`；整片 `flash_v10_full_8MiB.bin` MD5 `b374bf661a52d382b23fdcc93e691840`；`plugin-mgr` **115,888 B** MD5 `4ac6964dba948915bc7d5d1ba2138a56`；`webd` 71,300 B MD5 `210460efaf7b6f44e2a3ba87939ebf2c`（80 端口）；`plugin-web.zip` 17,480 B MD5 `e0db69f729e6d976478ea6ad7ab88805`（app.js 23,683 / index.html 3,795 / style.css 14,684 = 42,162 B）；预置包 WIFI.xil 457,372 / SSH.xil 240,666 / ADB.xil 53,636 / WEB.xil 40,336 B；U 盘模板 3.5MiB MD5 `8edf46d432f2cc7bc470a2ce6de90cc5`。最终 rootfs 经 `boot_to_bootloader.py`+`flash_rootfs_chunk.py` 写入并 `ROOTFS_VERIFY_OK`（erase 2104–2145 ms / write 1717–1720 ms）。最终设备：`br0 10.11.11.1`、Web/SSH 80/22、WEB/SSH 本地/U 盘包运行、`F:\SSH.xil` + `F:\data\ssh\dropbear.pid` + `F:\data\web`、userdata 812K/2612K（23.7%）、mtd4 非 FF 使用 85.3%（546/94 KiB）；`sync; reboot -f` 后 17.6s SSH 恢复，WEB/SSH 自动加载、数据目录恢复、80 端口正常。
- **注意**：`tools/flash/flash_rootfs_chunk.py` 必须保持两遍 multipart erase+write（规避 `failsafe.c` 幂等缓存仅按 mode/地址/长度判定）；升级已有 userdata 仅刷 rootfs 时 `.web_seeded` 阻止重新播种，需手工迁移 `srv/web` 与 `srv/packages/WEB.xil`。

### 11.9 取消 U 盘 `data/` 同步：插件数据改为内存自管理（2026-12-24）

- **需求变更**：用户决定取消“插件数据同步 U 盘 `data/<id>/`”设定，也不写入 U 盘 `data/`，由插件直接在内存中自行管理运行数据/临时文件。
- **plugin-mgr 精简**：删除 `fatw_ensure_dir`、`fatw_dir_delete`、`fatw_prune_missing`、`fatw_sync_local_dir`、`fatw_export_dir`、`fatw_sync_plugin_dir*`、`fatw_export_plugin_dir*`、`plugin_data_init/sig/prepare/sync` 以及结构体 `data_id/data_dir/data_sig/data_ready` 字段；spawn 不再设置 `PLUGIN_DATA`/`TMPDIR`/`PLUGIN_DATA_USB`；`scan_and_apply()` 不再周期同步数据；`/api/list` 移除 `data` 字段；`fatw` 调试 CLI 仅保留 `rootwrite`（U 盘根目录缺省 `.cfg` 写回仍保留）。新二进制 **110,856 B**，MD5 `35e1e77ab9cf6d0bafe633b67f6c9bc9`。
- **插件脚本同步**：`plugins/SSH/run.sh`（133 B）改为 `mkdir -p /tmp/run; exec ... -P /tmp/run/dropbear.pid`；`plugins/WIFI/run.sh`（201 B）改为 `export WM_SAVED=/tmp/wifi.conf`；更新 `PLUGIN.CFG` 的 `sha256=run.sh:...` 并重新生成预置包：`SSH.xil` **240,653 B** MD5 `95aedae92992e6ed51fa91b225f9bfd1`，`WIFI.xil` **457,349 B** MD5 `9a8284f759191da61a2babcf929b97bb`（ADB 53,636 / WEB 40,336 不变）。
- **Web 控制台**：`app.js` 移除详情“数据目录”行、API 字段比较与旧 U 盘 data 帮助文本，更新为“由插件在内存中自行管理（/tmp tmpfs），不写入 U 盘 data/，也不跨重启保留”；同时修正 U 盘缺省 `.cfg` 的帮助说明。`plugin-web.zip` **17,404 B** MD5 `fc97e8a022c843ce0d40cb8da8519953`（app.js 23,557 B MD5 `d88ef6d3219af1714ee141feeafdc13c` / index.html 3,795 / style.css 14,684，合计 42,036 B）；离线预览同步更新。
- **U 盘模板**：`make_usbdisk_v3.py` 的 README.TXT 改为说明插件数据仅内存、不写 U 盘 data/、缺省 cfg 写回 U 盘根；重新生成 `templates/usbdisk_template_3.5M.img` MD5 `bcb7761333ee7f0323e44306080de9ac`。
- **最终产物**：rootfs SquashFS **557,056 B / 544.0 KiB / 85.0%**（mtd4 镜像 MD5 `42c5f53c05e3523c87ebcc394b66a15f`）；整片 `flash_v10_full_8MiB.bin` MD5 `eac4b78759fdb47b16b76e1bc987087d`；`webd` 71,300 B 不变。通过 `boot_to_bootloader.py` + `flash_rootfs_chunk.py` 仅刷 mtd4 并 `ROOTFS_VERIFY_OK`（erase 2114 ms / write 1711 ms）；冷插拔后 SSH 恢复，`/usr/sbin/plugin-mgr` MD5 `35e1e77a…`、`/usr/share/web/app.js` MD5 `d88ef6d3…` 与构建一致。
- **实机验证**：首次冷启动保留旧 userdata 页面，通过 SSH 将新三文件写入 `/mnt/userdata/srv/web/`（MD5 校验一致）；更新 U 盘根目录 `F:\SSH.xil` 为新包并删除旧 `F:\data`；随后 `sync; reboot -f` 冷启动 15.6 s 恢复，`ctl list` 显示 WEB（本地包、pkg_size 40,336、pid 670）与 SSH（U 盘包、pkg_size 240,653、run.sh 133 B、pid 667）均 running、`/api/list` 无 `data` 字段；`/tmp/plugin-data` 不存在，SSH pid 写入 `/tmp/run/dropbear.pid`，U 盘根仅 `WIFI.TXT` + `SSH.xil`、无 `data/`；`plugin-mgr fatw rootwrite /tmp/test.img TEST.cfg /tmp/def.cfg` 返回 `OK rootwrite`。Web 详情不再显示数据目录、帮助文本为新版、浏览器控制台 0 错误。Windows 原位覆盖 SSH.xil 时被扫描到半写状态一次，日志记录 `package SSH.xil: invalid: inflate failed` 后自动重新加载完整新包，符合既有非原子覆盖提示。
- **内存占用现象记录**：排查 U 盘/Web 数据期间在设备上遍历 `/sys` 并读取大量日志/文件后，Web 控制台内存使用率从 48% 升到 74% 左右；实际 WEB 128 KiB、SSH 212 KiB、plugin-mgr 224 KiB 均稳定，`drop_caches` 后 `MemFree` 从 ~1.7 MiB 回到 ~9.7 MiB、使用率回落至 48.2%，确认是旧内核未统计 `Slab` 的可回收 dentry/inode/page cache，不是插件或内存同步泄漏。

### 11.10 修复内存条“??”标签并完成 ADB 插件（2026-12-24）

- **Web 内存条标签 `??` 修复**：用户反馈内存使用率组成条除插件外“系统/缓存/空闲”三段显示 `??`。检查 `tools/build/web/app.js` `memSegments()` 发现三段 `name` 被写成了字面量 `'??'`（`aria-label` 与 `#memtip` 均受影响）；改为 `'系统'`、`'缓存'`、`'空闲'`。重新打包 `plugin-web.zip` **17,414 B** MD5 `b83e29db07e6c65a1e8069b29474e04d`（app.js **23,569 B** MD5 `c7ef10b3cfa5f2e77eba7d12a2965fb3`，index.html 3,795 / style.css 14,684，合计 42,048 B），先热更新 `/mnt/userdata/srv/web/app.js`，随后重编 rootfs（**557,056 B / 544.0 KiB / 85.0%**，MD5 `806c8db88f116c14ae24396cb3db8dbc`；整片 MD5 `c6b13aab004a18725cf368c7894364b7`）并经 `boot_to_bootloader.py`+`flash_rootfs_chunk.py` 仅刷 mtd4：`ROOTFS_VERIFY_OK`（erase 2117 ms / write 1708 ms）。冷启动后 `/usr/share/web/app.js` 与 `/mnt/userdata/srv/web/app.js` 均为 `c7ef10b3…`；浏览器实测标签为 `系统 10.0 MiB（46.2%）/ 缓存 7.5 MiB（34.8%）/ 空闲 3.4 MiB（15.8%）/ 插件 ADB 388 KiB / SSH 212 KiB / WEB 124 KiB`，悬停“系统”浮层显示 `系统 10.0 MiB · 46.2%`，控制台 0 错误。
- **ADB offline 根因定位**：反汇编 vendor `adbd` 可见 `main` 先调用 `setup_trace_log` → `cfg_get_item("persist.adb.trace_mask", ...)`；原厂 `LIB/libnvram.so` 的 `cfg_get_item` 走 SysV 消息队列（`msgget/msgsnd/msgrcv`）请求 NV 服务，而精简 rootfs 无该服务，`adbd` 永久阻塞在 `msgrcv`（进程睡觉、仅 fd 0/1/2、未打开 `/dev/android_adb`），导致主机 `adb devices` 一直 `0123456789ABCDEF offline`。此前 CFGTEST 等测试从未触发 `libnvram`。
- **ADB 插件修复**：新增 `tools/build/src/adb_libnvram_stub.c`，编译为无 libc 依赖的 ARM Thumb PIC 共享库（仅导出 `cfg_get_item/cfg_set/cfg_save`，8 槽内存 key/value，DT_HASH/SysV、无 DT_NEEDED），**2,156 B** MD5 `86eb7ff6a275ae416363d88e2cd4cb12` / SHA-256 `585868d771fe81c888aa407a8df9c16d374070b4c9e2e6735c9b67037f44bd13`，替换 `plugins/ADB/LIB/libnvram.so` 并更新 `PLUGIN.CFG`；重新生成 `ADB.xil` **51,647 B** MD5 `da3c86539ff8ee5f7de7d633a846cd9c`（SHA-256 `c1e1859384a06479eb7dc591f1adc8af77dfce7ea343feb4c4d515e68f990f17`）并部署到 U 盘根 `F:\ADB.xil`。
- **ADB 实机验证**：插件管理器从 U 盘根自动加载 `ADB.xil`（`sig=4f1032b0c09e64dd`，`pkg_size=51647`，files 含 `run.sh 89 B`、`adbd 30,700 B`、`LIB/libnvram.so 2,156 B` 等），冷启动后 pid 670、内存约 388 KiB、4 线程，已打开 `/dev/android_adb`；PC 侧 `adb 36.0.0`：`adb devices -l` 显示 `0123456789ABCDEF device transport_id:1`，`adb shell 'echo ADB_COLDBOOT_OK; id; uname -r'` 返回 `ADB_COLDBOOT_OK` / `uid=0(root) gid=0(root)` / `3.4.110-rt140`。Web 插件列表显示 SSH/ADB（U 盘包）+ WEB（本地包）三插件全部 running；ADB 详情页目录树显示 `LIB/libnvram.so 2.1 KiB`。
- **最终状态**：`F:\` 根仅 `WIFI.TXT`、`SSH.xil`（240,653 B）、`ADB.xil`（51,647 B），无 `data/`；`/tmp/plugin-data` 不存在；userdata 已用 844 KiB / 可用 2,580 KiB（24.6%）；mtd4 API 使用率 84.6% / 剩余 98 KiB；`plugin-mgr` 110,856 B / `webd` 71,300 B 未变；预置包 WIFI 457,349 / SSH 240,653 / ADB 51,647 / WEB 40,336 B。

### 11.11 插件 ID/包名统一小写 + 插件详情新增压缩率（2026-12-24）

- **小写统一**：应用户要求，将内置插件 ID 与包文件名统一为小写：`web`、`ssh`、`adb`、`wifi`；清单 `id=web/ssh/adb/wifi`，包文件 `plugins/packages/{web,ssh,adb,wifi}.xil` 与 U 盘根 `F:\ssh.xil`、`F:\adb.xil`、本地 `/mnt/userdata/srv/packages/web.xil`、rootfs `/usr/share/packages/web.xil` 同步。`plugin-mgr` 代码无需改大小写逻辑（ID 来自清单，匹配/状态查询为 `strcasecmp`，包后缀/同名前缀用 `strcasecmp`）；`make_plugin_packages.py`、`make_rootfs_v3.py`、`overlay_v3/etc/init.d/boot`、`make_usbdisk_v3.py` 模板与 Web 前端图标/颜色/信息映射/帮助文本全部改为小写 ID；`preview_web.py` 模拟 ID 改小写。新包（raw DEFLATE 内容与大小同前，仅清单/文件名小写化）：`web.xil` 40,336 B MD5 `3a3e95144de75d395b48ceebe12c46ef`；`ssh.xil` 240,653 B MD5 `d27745f52a0393f811fc3ae7b3c6c903`；`adb.xil` 51,647 B MD5 `af73005234ace017643c189f3c167427`；`wifi.xil` 457,349 B MD5 `b17054efbfadc3f93ebbcb7582e01e42`。旧大写 `WEB.xil/SSH.xil/ADB.xil/WIFI.xil` 已从仓库与 U 盘/ userdata 删除。
- **迁移实测**：仅刷 rootfs 后旧 userdata 仍为 `WEB.xil`/旧 app.js；通过 SSH 写入新 Web 三文件到 `/mnt/userdata/srv/web`、写入 `web.xil` 并删除旧 `WEB.xil`；U 盘用 Windows 写入 `F:\ssh.xil`、`F:\adb.xil` 并删除旧大写文件（注意 FAT 大小写不敏感，不能先删大写再找小写）；`sync; reboot -f` 15.7 s 恢复后 `ctl list` 显示 `ssh`（pkg `ssh.xil`, stage `/tmp/plugins/ssh`）、`adb`（pkg `adb.xil`, stage `/tmp/plugins/adb`）、`web`（pkg `web.xil`, stage `/tmp/plugins/web`）均 running，无 `data` 字段；ADB `adb devices` 为 `device`、`adb shell` 返回 `LOWERCASE_ADB_OK` / `uid=0(root)`；`F:\` 根仅 `WIFI.TXT`、`ssh.xil`、`adb.xil`，无 `data/`；`/usr/share/packages/web.xil` 与 userdata `web.xil`、`app.js` 均与新构建一致。
- **压缩率**：Web 插件详情在“包大小”后新增“压缩率”行，前端按未压缩文件总大小 `raw=sum(files[].size)` 与 `.xil` 包大小计算节省比例 `max(0,(1-pkg_size/raw)*100)`，并显示原始大小→包大小：`adb 48.8%（原 98.4 KiB → 50.4 KiB）`、`web 43.5%（原 69.7 KiB → 39.4 KiB）`（ssh 47.1%、wifi 45.5% 按同公式）。无需改 API。
- **UI/产物**：`plugin-web.zip` **17,501 B** MD5 `0fd28a6c4812633b5a45feb324fdce0d`（app.js **23,808 B** MD5 `b8fc4ff2fa84d4b93b87926a392da68b` / index.html 3,795 MD5 `e7adcdb15b646614212d78207c776727` / style.css 14,684，合计 42,287 B）；U 盘模板 MD5 `04850ee2f4a79186fddc5834a7397c56`；rootfs **557,056 B / 544.0 KiB / 85.0%** MD5 `44ea94133afac9e6e273d9bda1886f15`，整片 MD5 `081e13bfcb474bd635d295e937b579e8`；`boot_to_bootloader.py`+`flash_rootfs_chunk.py` 仅刷 mtd4 `ROOTFS_VERIFY_OK`（erase 2125 ms / write 1712 ms）。冷启动后浏览器实测插件列表 ID 为 `ssh/adb/web`、详情 `adb` 显示压缩率 `48.8%（原 98.4 KiB → 50.4 KiB）`、内存条标签 `系统/缓存/空闲` 正常、控制台 0 错误；userdata 当前 940 KiB 已用 / 2,484 KiB 可用（27.5%）；mtd4 API 84.6% / 剩余 98 KiB。

### 11.12 WiFi 硬件初始化修复（2026-12-24）

- **现象与根因**：AIC SDIO 驱动已加载并打印 `wifi dev register`，但缺少 `wlan0`/`wlan0-vxd`；`wpa_supplicant` 因接口不存在退出。进一步测试发现内置 `aic8818_fdrv` 需要先对 `/dev/wifi_device` 执行 `ioctl(fd, 1UL, 0)` 才会创建 `wlan0`/`wlan0-vxd`。
- **修改**：`tools/build/src/wifi-manage-v3.c` 新增 `wifi_hw_init()`：接口缺失时打开 `/dev/wifi_device` 并 `ioctl(fd, 1UL, 0)`，成功后轮询 `/sys/class/net` 确认接口；启动日志记录 `wifi_device ioctl(1) = 0 errno=0` 与 `WiFi interface wlan0-vxd ready`。重新编译 `wifi-manage`（当时 55,776 B，MD5 `b24dc442db7efb74aefc3145c5691455`）并生成 `wifi.xil`（当时 458,219 B，MD5 `cfa35fd61fecac2f58553ee464fd1545`）。
- **验证**：冷启动后 `wifi-manage` 自动创建 `wlan0`/`wlan0-vxd`；临时配置下 `wpa_supplicant 2.10`（nl80211）初始化成功，控制 socket `/tmp/wifi/sock/wlan0-vxd`，`SCAN`/`SCAN_RESULTS` 可发现 `Luminous Smart`、`Luminous Temporary` 等周边 AP，`udhcpc` 运行；测试后恢复模板并清理测试配置。
- 11.13 进一步把 WiFi 配置从 U 盘 `WIFI.TXT` 改为本地 `wifi.cfg` + Web 表单，并简化 `wifi-manage`（移除 FAT 读取与文件轮询逻辑）到 52,048 B / `wifi.xil` 456,223 B。

### 11.13 彻底取消 U 盘 mass_storage + 本地插件/配置 + Web 插件设置（2026-12-24）

- **需求变更**：彻底取消 U 盘 mass_storage 挂载，USB 复合设备只保留 `rndis,adb`；插件包与配置全部保存在设备本地 userdata，由 Web 管理；WiFi 改为本地 `wifi.cfg` + Web 表单；不再要求 Windows 已挂载 `F:` 实时同步。
- **启动/USB**：`overlay_v3/etc/init.d/usb-gadget` 改为 `functions=rndis,adb` 并移除 LUN 绑定循环；`overlay_v3/etc/init.d/boot` 移除 `usbdisk.img` 创建；`make_rootfs_v3.py` 不再复制 `/etc/usbdisk.img`；冷启动 `functions=rndis,adb`，Windows 仅枚举 RNDIS+ADB（无 `F:`），设备 IP 仍 `10.11.11.1`。
- **plugin-mgr**：禁用 U 盘根扫描（本地包 > 旧本地目录即可），保留 FAT 写入器仅作 legacy 调试；新增 ctl `GETCFG <id>` / `SETCFG <id>`：读取/原子写入本地 `/mnt/userdata/srv/packages/<id>.cfg`（Web 上限 8 KiB），`SETCFG` 后重新扫描并置 `has_update`。新二进制 108,584 B，MD5 `bd2e07e8b5c08a32d36dd895350b343a`。
- **webd 配置 API**：`GET /api/config?id=` 通过 `GETCFG` 返回本地 cfg；`POST /api/config?id=` 将原始文本（≤8 KiB）写入 `.cfg.incoming.tmp` 后调用 `SETCFG` 原子替换；新增配置后 webd 72,276 B，MD5 `ec7f6e88505df9d63ac7c20c9c58466d`（11.14 又增至 82,388 B）。
- **Web 控制台**：插件详情对 `cfg=1` 插件显示“插件设置”按钮；`wifi` 结构化表单（SSID、密码、加密方式 WPA-PSK/SAE/混合/NONE、隐藏 SSID，前端校验 1..32 字节与 8..63 字符/64 位十六进制），其他插件文本编辑；支持“保存”（仅写本地 `.cfg` 并置 `has_update`，运行快照不变）与“保存并重载”（随后 `action=reload`）。表单/加载/保存/重载/回滚全部实测，测试配置 `R1869Y-Test` 保存后重载成功启动 `wpa_supplicant`+`udhcpc`，随后恢复 124 B 模板并重载回未配置状态。
- **WiFi 插件本地化**：`plugins/WIFI/PLUGIN.CFG` 增加 `cfg=1`/`cfg_default=default.cfg`，新增 124 B `default.cfg`（MD5 `8bae63d6bf9e4ef84011d24fabd3d73c`）；`run.sh` 只设置 `WM_WPA` 并 exec `wifi-manage`；`wifi-manage-v3.c` 移除 FAT/WIFI.TXT 轮询与保存逻辑，改为读 `$PLUGIN_CFG`（`WM_CFG`），保留 `wifi_hw_init()`、`parse_cfg()`、wpa 渲染与 `wpa_supplicant`/`udhcpc` 监管；重编 `wifi-manage` 52,048 B，MD5 `7c097884c3b4970999553bae4eabbcd1`；`wifi.xil` 456,223 B，MD5 `a69080ec0d12d47327631c182dafca01`。
- **本地包部署**：将 `ssh.xil`、`adb.xil`、`wifi.xil`、`web.xil` 复制到设备 `/mnt/userdata/srv/packages/`，校验 MD5 一致；首刷新 rootfs 后旧 userdata 仍保留旧 `srv/web` 与 `web.xil`，通过 SSH 热更新页面并上传替换 `web.xil`；整片镜像的 userdata 为空白，仅首启播种 `web.xil`，其余包需重新上传/复制。
- **本阶段产物/刷写**：rootfs SquashFS 557,056 B / 544.0 KiB / 85.0%，mtd4 MD5 `1d42daa320bec66c98ba82d63c0f13a3`；整片 `846e3ba19e6ab65e0422b82c2e609be8`；`plugin-web.zip` 18,876 B（MD5 `11005b37ed822a800f6d1989da9cb5aa`；app.js 26,890 / index.html 3,795 / style.css 15,496，合计 46,181 B）；`web.xil` 45,655 B 所属后续见 11.14。经用户 question 确认后仅刷 mtd4，`ROOTFS_VERIFY_OK`（erase 2,124 ms / write 1,720 ms）；冷启动验证四插件均 `source=local`，删旧 `/mnt/userdata/usbdisk.img`，`/tmp/plugin-data` 不存在，userdata 约 992 KiB / 可用 2,432 KiB；WiFi 默认未配置时无 wpa/udhcpc，`wlan0`/`wlan0-vxd` 仍创建。
- **遗留开关**：旧 `templates/usbdisk_template_3.5M.img`、`WIFI.TXT.template`、`make_usbdisk_v3.py` 仅保留 legacy，不再被 v10 固件使用。

### 11.14 Web 新增“文件管理”选单 + 最终 rootfs/整片刷写（2026-12-24）

- **需求**：用户要求在 Web 界面新增文件管理选单；实现为顶部第三页“文件管理”，默认浏览设备本地 `/mnt/userdata/srv`（可进入 `packages` 管理插件包/配置、`web` 管理前端文件、`plugins` 等），不暴露 rootfs/`/tmp`/`/etc`。
- **后端（webd）**：新增文件管理 API（静态串行实现，无外部依赖）：
  - `GET /api/files?path=`：`opendir` 列目录，隐藏 `.` 开头条目，返回 `root/path/abs/parent/entries[{name,type,size,mtime,text}]`，目录优先排序；
  - `GET /api/file?path=`：仅普通文件，流式返回原始内容，`Content-Disposition: attachment; filename="..."`（文本编辑读取也走此接口）；
  - `POST /api/file?path=[&overwrite=1]`：原始请求体 ≤2 MiB 流式写同目录 `.upload.tmp` + `fsync` + 原子 `rename`；目标已存在且 `overwrite!=1` 返回 409；
  - `POST /api/files/op`（表单 `op=mkdir|delete|rename&path=[&dst=]`）：mkdir 0755；delete 递归删除（不跟随符号链接，深度限制 16）；rename 仅同目录基名且目标不存在返回 409；
  - 路径校验 `file_rel_check()`：拒绝绝对路径、空/`.`/`..` 段、以 `.` 开头的隐藏名称、反斜杠、控制字符、段长 >200/总长 >448；`dst` 不得含 `/`；根目录删除被拒绝。非法路径测试返回 400，越权/穿越不可达。
  - webd 82,388 B，MD5 `a6c126fc24c5d99a7b497f8e41726270`；包含 11.13 的 `/api/config` 与 11.14 文件 API。
- **前端**：`tools/build/web/index.html` 增加“文件管理”导航与 `#files` 面板；`style.css` 增加面包屑/文件表/操作图标样式；`app.js` 增加路由（`#manage`/`#monitor`/`#files`）、目录列表、面包屑/上一级、上传（隐藏 `<input type=file multiple>`，同名弹窗确认覆盖，>2 MiB 拒绝）、异步上传、下载、新建文件夹、重命名、删除确认、文本编辑弹窗（≤64 KiB 且文本扩展名白名单；保存后刷新列表并触发插件列表重扫）；离线预览 mock 同步实现文件系统列表/读写/目录操作。
- **构建产物**：`prebuilt/plugin-web.zip` 21,566 B，MD5 `0a7b127d486618aed69e8b8f04952678`；解压 app.js 33,805 B（MD5 `1e942f8bf60c40353279995be4c11130`）/ index.html 4,518 B（MD5 `df36cd0af263f77ca57afb85da13647e`）/ style.css 17,463 B（MD5 `ca554aa661861fb30cdeda09cd47b1d3`），合计 55,786 B；`plugins/packages/web.xil` 45,655 B，MD5 `64af9797f9cc9579d4efdf46c0a6cf12`（含 webd + run.sh）；重新运行 `make_plugin_packages.py`，其余三包不变（ssh `d27745f5…`、adb `af730052…`、wifi `a69080ec…`）。
- **rootfs / 整片**：SquashFS **561,152 B / 548.0 KiB / 85.6%**；mtd4 MD5 `635cef3767a9d30ce5f53b636c7922a9`；整片 `ef237dc92d07213e90a120224017ac2c`；`firmware/v10` 与 `out/v10` 同步（mtd0/1/2/3/5 不变）。经用户 question 确认后 `boot_to_bootloader.py` 进入恢复平台，`flash_rootfs_chunk.py` 两遍 multipart 仅刷 mtd4：erase 2,112 ms / write 1,718 ms，回读 `ROOTFS_VERIFY_OK`，冷插拔后正常启动。
- **实机验证**：
  - 启动：`boot.log` 显示 `usb-gadget: state=CONFIGURED functions=rndis,adb`；Windows 资源管理无 `F:`；`/mnt/userdata/usbdisk.img` 不存在；`plugin-mgr.log` 四插件全 `source=local package=...`：ssh pid 662 (212 KiB)、web pid 665 (168 KiB)、wifi pid 667 (80 KiB)、adb pid 669 (384 KiB)；`webd` 从 `web.xil` 启动，`/usr/share` 与 userdata 的 `web.xil`/三前端文件 MD5 一致；`df -k /mnt/userdata` 1008 KiB used / 2416 KiB avail（29.4%）；`srv/packages` 为 `adb.xil`、`ssh.xil`、`web.xil`、`wifi.cfg`、`wifi.xil`。
  - 文件管理实机 UI：进入“文件管理”显示 `srv`（packages/plugins/web）；进入 `packages` 显示 5 项；新建 `_fmtest` 文件夹→进入→上传 `note.txt`（合成 File 触发 input）→文本编辑器读取/保存为 `edited in file manager`→重命名 `note2.txt`→删除文件→返回上级递归删除 `_fmtest`→列表恢复 5 项，无新 console 错误；后端 API 额外验证 GET 下载 `attachment; filename="wifi.cfg"`、重复上传无 overwrite 返回 409、`overwrite=1` 成功、`path=..`/`packages/..` 返回 400。
  - 插件设置：冷启动后再次通过 `/api/config?id=wifi` 保存 `R1869Y-Test`（114 B，has_update=true）→ `reload wifi` 后日志 `loaded config ... ssid='R1869Y-Test'`、启动 wpa_supplicant/udhcpc、5 秒后稳定；恢复 124 B 模板 → `reload` 后日志 `unconfigured (no ssid)`、wpa/udhcpc 退出，`/mnt/userdata/srv/packages/wifi.cfg` MD5 `8bae63d6bf9e4ef84011d24fabd3d73c`；设备仅剩 `wifi-manage` 进程，`wlan0`/`wlan0-vxd` 保留。浏览器插件设置弹窗表单显示正常，控制台 0 错误。
  - ADB/SSH/Web：`adb devices -l` 显示 `0123456789ABCDEF device`，`adb shell` 返回 root；SSH `admin@10.11.11.1` 正常；Web `http://10.11.11.1/` 三页（插件管理/系统监控/文件管理）正常，`/api/list` 四插件本地运行、`/api/system` userdata 1008 KiB/29.4%、mtd4 85.6%。
  - 离线预览：`docs/plugin-web-preview.html` 83,134 B，单文件无外链；预览 mock 支持 4 个本地插件、设置表单与文件管理（新建/重命名/删目录/编辑），浏览器验证无错误。注意：设备无 RTC，文件管理“修改时间”显示设备时钟（本次约 1987-11-02 UTC；旧文件为 2000-01-01），仅作参考。
- **坑**：`web` 插件重载时 `POST /api/action action=reload&id=web` 会在响应前关闭连接（旧 webd 进程终止），客户端需按断线处理并轮询 `/api/health`；`plugin-web-preview.html` 中若 `renderFiles()` 忘记把 `row` append 到 tbody 会只更新计数不显示行（已修复）。


### 11.15 Web 控制台重做、插件目录/缓存配额、文件管理增强与闪存分区新列（2026-12-24）

- **控制台 UI 重做**（由用户修改 `tools/build/web/{index.html,style.css,app.js}` 并合并构建）：顶部内存/存储卡改为 `svg.pie` 双环图（内存外环已用/缓存/空闲 + 内环各插件占比；存储环已用/可用，悬停与插件列表行双向高亮）；操作列改细线图标（`settings` 设置、启停、日志、重载、`info` 详情；可选操作在左、常用操作靠右），**插件设置齿轮按钮进入操作列**（仅 `cfg_disk` 存在的本地包显示，当前为 wifi；详情弹窗也保留），点击直接打开 WiFi 结构化表单/通用配置编辑。新增图标集覆盖 web/ssh/wifi/adb 及扩展服务、`.xil/.cfg/.js` 文件类型等。
- **插件目录迁移与兼容清理**：`plugin-mgr` 包目录由 `/mnt/userdata/srv/packages` 改为 **`/mnt/userdata/plugins`**（`PKG_LOCAL_DIR`/`PKG_INBOX`/`PKG_CFG_TMP` 同步）；彻底移除旧本地目录 `/mnt/userdata/srv/plugins` 扫描/创建（删除 `local_plugin_ids`/`id_in_list`/`id_is_local`/source 3 分支/卸载删目录/启动 mkdir），`boot` 启动时 `rmdir /mnt/userdata/srv/plugins 2>/dev/null` 清理空遗留目录；`webd` 插件上传/配置临时文件也改到 `/mnt/userdata/plugins/`。`plugin-mgr` 106,904 B（MD5 `3e1f6335cbb3ae20f7b1767e1fb41488`）→ 最终 106,904 B 同时加入 cache 逻辑后为 106,904 B（MD5 同前？实际为 `3e1f6335cbb3ae20f7b1767e1fb41488` 已包含 cache 逻辑，最终构建一致）。
- **插件 cache 临时目录 + 128 KiB 配额**：新增 `CACHE_ROOT=/mnt/userdata/cache`、`PLUGIN_CACHE_MAX=128*1024`；`plugin_cache_prepare()` 在 apply/spawn 时创建 `/mnt/userdata/cache/<id>`；spawn 注入 `PLUGIN_CACHE`/`PLUGIN_TMPDIR`/`TMPDIR`/`TMP`/`TEMP` 均指向该目录；`supervise()` 约每 1 秒调用 `plugin_cache_enforce()` 递归统计普通文件总大小，超过 128 KiB 按 mtime 从旧到新 `unlink` 至 ≤128 KiB 并记录 `plugin <id>: cache quota 128 KiB exceeded (...)`；`remove_plugin_at`/卸载时删除 cache 目录。运行内存不设 128 KiB 硬上限，按插件设计使用（SSH/ADB/Web RSS 均超过）。
- **文件管理增强**（`webd.c` 84,340 B，MD5 `749cac9a9e17cef39c25bbae91a3dd4f`）：根由 `/mnt/userdata/srv` 改为 **`/mnt/userdata`**（`FILE_ROOT`），默认前端进入 `/mnt/userdata/plugins`；列目录隐藏点文件；新增 `GET /api/files/size?path=`（`file_dir_size_calc` 递归 sum，返回 size/files/dirs，前端文件夹行计算器按钮显示大小并缓存 `dirSizes`，变更后清缓存）和 `GET /api/files/usage?path=`（统计当前目录直接子项，目录递归求和，返回 entries/total）；`/api/system` mtd[] 新增 `blocks` 字段（由 `/proc/mtd` size/erasesize 计算）。
- **文件管理前端**：顶部两条图改为 `.meters` 等宽网格（`.fspace` display:contents）：第一条“用户存储（整分区）”（连续进度条 `--pct`，文本 `已用 1008 KiB / 3.3 MiB · 可用 2.4 MiB · 32/107 块 (29.4%)`，`statvfs` 含全部目录与 JFFS2 开销）；第二条“当前目录占用”（最多 7 项+其他，分段宽度按大小，悬停/聚焦仅提亮分段、固定浮层 `#usagetip` 显示名称/大小/百分比、列表对应行 `tr.fhot` 背景高亮；**不修改文字/字重/宽度，量测悬停前后条宽与各段宽度完全一致，零布局变动**；目录分段可点击进入）。操作列细线图标（目录：计算大小/重命名/删除；文本文件：编辑/下载/重命名/删除；其他文件：下载/重命名/删除）。默认面包屑 `userdata / plugins`，根目录显示 `cache`/`etc_rw`/`plugins`/`srv`/`var`。
- **闪存分区表新列**：表头 `设备 | 分区 | 容量（块数） | 占总 NAND | 使用率 | 剩余空间（块） | 挂载点 | 权限`；容量显示 `640 KiB（20 块）` 形式；占总 NAND 按 `size_kb / sum(size_kb)` 保留 1 位小数；剩余空间显示如 `42 KiB（1.3 块）`，`free_kb < 32` 显示 `<1块`（如 `20 KiB（<1块）`），保留 1 位小数。实测（缩小 mtd4 前 640K）：0.4%/0.4%/2.0%/47.7%/7.8%/41.8%，合计 100%。标签“用户存储（整分区）”与悬停提示同步说明 statvfs 与当前目录占用区别。
- **打包/部署与验证**：`plugin-web.zip` 25,172 B（MD5 `2a56a28f3948de17f71f2ee91e722872`；app.js 40,977 B `59474771…` / index.html 5,299 B `a6ae9e21…` / style.css 19,838 B `13b8651e…` = 66,114 B）；`web.xil` 46,649 B（MD5 `c0858870f3cf299cbf4537738d754782`，含 webd 84,340 B）；`webd` 84,340 B `749cac9a…`；`plugin-mgr` 106,904 B `3e1f6335…`。将设备旧 `/mnt/userdata/srv/packages/*` 迁到 `/mnt/userdata/plugins/`（含新 web.xil），删除 `srv/packages`、`srv/plugins`，更新 `srv/web` 三文件；冷启动 `plugin-mgr.log` 显示 `packages=/mnt/userdata/plugins`、四插件全 `source=local`；`/usr/sbin/plugin-mgr` 106,904 B、`/usr/share/packages/web.xil` 46,649 B。实测 cache 目录四个空目录存在，各进程环境变量 `TMPDIR`/`PLUGIN_CACHE`/`PLUGIN_TMPDIR` 指向 `/mnt/userdata/cache/<id>`；写入 2×100 KiB 到 cache/ssh 后 plugin-mgr 约 1-2 秒内记录 `cache quota 128 KiB exceeded ... removed 1 oldest file(s)`，剩余文件 ≤128 KiB，清理测试文件后 cache 为空。文件管理默认进入 `userdata/plugins`、5 项总计 795,296 B（776.7 KiB），占用组合条悬停布局无变化且浮层/行高亮正常，根目录占用条显示 plugins/etc_rw/srv 组成；文件夹计算 plugins=776.7 KiB；创建/上传/编辑/重命名/删除/递归删目录全部通过；WiFi 配置保存/重载（`/mnt/userdata/plugins/wifi.cfg`，恢复 124 B 模板 MD5 `8bae63d6…`）、ADB/SSH/Web 正常；离线预览 `docs/plugin-web-preview.html` 97,793 B 无外链。最终（缩小 mtd4 前）rootfs `5b023803…` 已刷 mtd4（erase 2,104 ms / write 1,725 ms，`ROOTFS_VERIFY_OK`）。

### 11.16 缩小 mtd4：640K/20 块 → 576K/18 块（修改 mtd0 分区表 + 64K 间隙，2026-12-24）

- **目标与方案**：用户要求缩小 mtd4。mtd4 SquashFS 实际 bytes_used = 565,248 B（552.0 KiB），最小需 18 个 32K 块 = 576 KiB（589,824 B）；原 640K/20 块有 2 块余量。选择**只缩 mtd4**：mtd0 分区表 rootfs 条目 `offset=0x408000, size 0x0A0000→0x090000`；mtd4 范围 0x408000–0x498000；0x498000–0x4A8000 留 **64K 未分配间隙（0xFF）**；mtd5 userdata 仍 0x4A8000/3424K（107 块）不动，无需迁移/重建 JFFS2。
- **工具改动**：
  - `tools/build/make_rootfs_v3.py`：`MTD4_SIZE=576*1024`，输出 `out/mtd4_rootfs_clean_576k.bin`（临时 `.tmp` 同名）。
  - `tools/build/build_v10_images.py` 重写：新增 `patch_mtd0_table()` 校验 ZTE 分区表头 `vHY1WF7520`、8 条目，仅修改 `rootfs` 条目 size=0x090000（断言原 0x408000/0x0A0000，userdata 0x4A8000/0x358000 不变）；分别修补 v9 的 0x58 表和原始 0x5A 表；PARTS 换 576K rootfs；整片 8MiB 填充 0xFF 后放置各分区，断言间隙 64K 全 0xFF；checksums 输出新文件名与说明。
  - `tools/flash/flash_rootfs_chunk.py` 默认镜像改为 `firmware/v10/mtd4_rootfs_clean_576k.bin`，注释说明分区大小须与 mtd0 表匹配；`tools/flash/zloader_usb_boot.py` 支持 `--image` 写指定 mtd0 镜像。
  - 为保持与已刷 rootfs 内容一致，本次 576K 镜像由原 640K 镜像截取前 589,824 B（原 565,248..655,360 全 0xFF，已断言），未重新随机 salt。
- **最终产物**：
  - `mtd0_v10_table.bin` 32,768 B MD5 `5dcc2ad94f6002b32234cef70853c290`（byte2=0x58；rootfs 0x408000 size 0x090000）；`mtd0_v10_table_orig.bin` MD5 `a4fb5505bf520bf16c1345e3baae7256`（byte2=0x5A，同新布局）。
  - `mtd4_rootfs_clean_576k.bin` 589,824 B MD5 `b23b0bd49017bf52b429f431362a0847`（SquashFS 565,248 B / 552.0 KiB / 95.8%，0xFF 余量 24 KiB / 0.75 块）；旧 `mtd4_rootfs_clean_640k.bin` 已从 `out/v10` 与 `firmware/v10` 移除。
  - 整片 `flash_v10_full_8MiB.bin` 8,388,608 B MD5 `0eaf4437b9209757ce80e0c93f919c2a`（含 64K 间隙）。
  - 其余 mtd1/mtd2/mtd3/mtd5 校验值不变；`firmware/v10 == out/v10`。
- **写入与实机验证**（均先经 question 用户确认）：
  1. `boot_to_bootloader.py` 进入恢复平台；`/get_partitions` 原 rootfs 640K；执行 `python zloader_usb_boot.py enable --image ..\..\firmware\v10\mtd0_v10_table.bin`：`/upload zloader` 返回 32768 与 MD5 一致，`erase 132 ms` / `write 68 ms` 写入新 mtd0。
  2. 用户冷插拔冷启动：`/proc/mtd` 显示 `mtd4: 00090000 00008000 "rootfs"`、`mtd5: 00358000`；内核正常挂载 SquashFS（旧 rootfs 内容完全在前 576K 内）、`boot.log` 正常、四插件与 WiFi/ADB/SSH/Web 正常。
  3. 再次 `boot_to_bootloader.py` 进入恢复平台：`/get_partitions` 动态表已显示 `rootfs 576 KB`、`userdata 3424 KB`；运行 `flash_rootfs_chunk.py`：写入 589,824 B，`erase 1,908 ms` / `write 1,620 ms`，`/backup?part=rootfs` 返回 589,824 B MD5 `b23b0bd4…`，`ROOTFS_VERIFY_OK`。
  4. 用户冷插拔最终冷启动：`/proc/mtd` mtd4=0x90000 / 18 块；`plugin-mgr` `packages=/mnt/userdata/plugins`，ssh/web/wifi/adb 全 running、`source=local`；`webd` 84,340 B（`/api/system` mtd[] 返回 `blocks`: 1/1/5/122/18/107）；`/usr/sbin/plugin-mgr` MD5 `3e1f6335…`、`/usr/share/web` 三文件 MD5 与 userdata 一致；`/mnt/userdata/cache/{ssh,web,wifi,adb}` 空目录存在；插件包 MD5 全匹配；userdata 约 1008 KiB / 可用 2,416 KiB（29.4%，JFFS2 实时 1004–1012 KiB 波动）；ADB `0123456789ABCDEF device` + root shell 正常；Windows 无 F: 盘，USB `rndis,adb`。
  5. 闪存分区表新显示（API/前端）：mtd4 `576 KiB（18 块）`、占总 NAND `7.0%`、使用率 `95.4%`（API 非 0xFF 550 KiB）、剩余 `26 KiB（<1块）`；mtd5 `3.3 MiB（107 块）`、`41.8%`、`29.4%`、`2.4 MiB（75.6 块）`；mtd3 仍 `3.8 MiB（122 块）`、`47.7%`、`98.9%`、`42 KiB（1.3 块）`。
- **说明/风险**：64K 间隙不属于任何 MTD，不能直接并入 userdata；若以后要并入需再次修改 mtd0 表并备份/迁移/重建 userdata，本次未做。mtd3 因 JFFS2 仅余约 1.3 个 32K 空闲块（GC 周转余量不足）未缩小；缩 1 块仅省 32 KiB 且重打包风险高。恢复平台 U-Boot 二进制未重编（`u-boot-diag.bin` 仍为 v8 172,472 B MD5 `cff88bfe…`），其静态默认表仍 640K 仅作无分区表兜底，实际始终读取 mtd0 动态表，已实测 `/get_partitions`/`/flash_chunk`/`/backup` 均按 576K 工作。

### 11.17 将 64K 间隙并入 userdata（mtd5 3424K/107 → 3488K/109 @0x498000；最终 rootfs 17e31a9f，2026-12-24）

- **目标与最终布局**：用户要求把缩 mtd4 后留在 0x498000–0x4A8000 的 64K 间隙并入 userdata。最终 mtd4 保持 576K/18 块 @0x408000，mtd5 改为 **3488K/109 块 @0x498000**（原 3424K/107 块 @0x4A8000 前移 64K 并吞掉间隙，覆盖 0x498000–0x800000，6 个分区连续占满 8MiB，无未分配间隙）；mtd0 分区表同时修改 rootfs 条目 size 0x090000 与 userdata 条目 offset 0x498000 / size 0x368000。
- **备份与迁移镜像**：
  - 进入恢复平台后 `GET /backup?part=userdata` 备份当前 3424K JFFS2 完整镜像 3,506,176 B，MD5 `579ddf29db22d60c428d093ff0d6c0c6`，保存到 `tools/build/out/rollback_576k_userdata_3424k/userdata_3424k_before_merge.bin`；同目录备份旧 `firmware/v10` 全部产物（旧 mtd0 `5dcc2ad9…`、orig `a4fb5505…`、整片 `0eaf4437…`、rootfs `b23b0bd4…`、空白 userdata `4268a44c…`、checksums）。
  - 迁移镜像 = 旧 userdata 3,506,176 B 原样 + 末尾 2 个正确的 JFFS2 cleanmarker 空擦除块（每块 32K，头 `85 19 03 20 0c 00 00 00 b1 b0 1e e4`，其余 0xFF）= 3,571,712 B，MD5 `ee9ed16256fb3c5390d278a9f9db7296`。注意 cleanmarker CRC 使用 `jffs2_scan.crc32()`（JFFS2 原始 `crc32_le(0, data)`，无前后取反，结果 `0xe41eb0b1`），不能直接用 `zlib.crc32()`（结果为 `0x813c6fd8`，按小端写入会变成 `d8 6f 3c 81` 校验失败）；`build_v10_images.py` 已改为 `import jffs2_scan as j` 并使用 `j.crc32(h)`，空白 3488K 镜像（109 块 cleanmarker）MD5 `89431c44f8144d392627af1b58e38302`。
- **构建产物更新**：`tools/build/build_v10_images.py` 最终版把 PARTS 改为 mtd4 576K + mtd5 `mtd5_userdata_blank_3488k.bin` @0x498000/0x368000；`patch_mtd0_table()` 同时断言/修补 rootfs（0x408000/0x0A0000→0x090000）与 userdata（0x4A8000/0x358000→0x498000/0x368000），并校验 6 分区连续覆盖 0x800000。最终 `mtd0_v10_table.bin` 32,768 B MD5 `c3df06b2beea016dbe16bb054c52b9c4`（byte2=0x58）；`mtd0_v10_table_orig.bin` MD5 `56dccfb257e8c2dbaa1c8e0f5c646f2c`（0x5A）；整片 `flash_v10_full_8MiB.bin` MD5 `fa4d9f9549840fa406bcd7c2371fe945`；`firmware/v10 == out/v10` 已核对。
- **写入过程**（均先经 question 确认）：
  1. raw 迁移 userdata：`POST /flash_chunk` multipart `part=raw, offset=4816896 (0x498000), len=3571712, mode=erase` → `erase_ms=11611`；再 256K 分块 `mode=write`（最后 163,840 B），约 16.5 s 写完；`GET /backup?part=raw` 返回 8,388,608 B（整片 MD5 `dbbc423f09fdfb6a06a57d78d7473b72`），切片 `[0x498000, +3571712)` MD5 `ee9ed162…` 完全一致（`USERDATA_RAW_WRITE_OK`）。
  2. 写新 mtd0：`python zloader_usb_boot.py enable --image ..\..\firmware\v10\mtd0_v10_table.bin`，`/upload zloader` 返回 32,768 B 与 MD5 一致，`/flash_step` erase 132 ms / write 69 ms。
  3. 用户冷插拔冷启动：`/proc/mtd` 显示 `mtd4: 00090000`（576K/18 块）、`mtd5: 00368000`（3488K/109 块）；JFFS2 正常挂载，原 userdata 内容（`plugins/{adb,ssh,web,wifi}.xil + wifi.cfg`、`cache/<id>`、`srv/web`、`srv/.web_seeded`、`etc_rw/psnv`）完整保留；`df -k /mnt/userdata` 3488K（初始已用约 1012 KiB / 可用 2476 KiB，JFFS2 实时波动）；四插件本地运行，WiFi/ADB/SSH/Web/文件管理正常。
- **发现并修复整分区条块数仍显示 32/107**：`app.js` 的 `fileSpace()` 虽已读取 mtd5 blocks 计算填充宽度，但文本与 tooltip 仍硬编码 `/107 块`；第一次重建 rootfs（`fe80e4aa…`）刷入并热更新 `srv/web/app.js` 后页面仍显示 `32/107 块`。随后将文本/tooltip 改为动态 `totalBlocks`（由 `/api/system` mtd5 `blocks` 取得，缺失时回退 3488/32=109），重新打包 `plugin-web.zip` 25,232 B（MD5 `2bbe96cb9d9ae269fc40f791361b10af`；app.js 41,149 B `810b32d09ae422e4d01a696b193834c1` / index.html 5,299 B `a6ae9e2130693ee83f964590b3726f84` / style.css 19,838 B `13b8651e5fff7653d0b53d00c3eed946` = 66,286 B），重新生成离线预览 `docs/plugin-web-preview.html` 98,049 B（MD5 `2d9f4dfdd3994111e1bf6d29084f82a5`，mock userdata 3488K/1004/2484/28.8%）；重建最终 rootfs `mtd4_rootfs_clean_576k.bin` 589,824 B MD5 `17e31a9f08946f122ce48e3351b0229d`（SquashFS 565,248 B / 552.0 KiB / 95.8%，0xFF 24 KiB），整片更新为 `fa4d9f95…`。
- **最终 rootfs 刷写与冷启动验证**（先经 question 确认）：
  1. `boot_to_bootloader.py` → `flash_rootfs_chunk.py` 仅刷 mtd4（不改 mtd0/userdata）：589,824 B，erase 1,891 ms / write 1,622 ms，`/backup?part=rootfs` 回读 MD5 `17e31a9f…`，`ROOTFS_VERIFY_OK`。
  2. 用户冷插拔冷启动：`/proc/mtd` mtd4=00090000、mtd5=00368000；`/usr/sbin/plugin-mgr` MD5 `3e1f6335…`、`/usr/share/packages/web.xil` `c0858870…`、`/usr/share/web/app.js` 与 `/mnt/userdata/srv/web/app.js` 均 `810b32d0…`；`plugin-mgr.log` 显示 `packages=/mnt/userdata/plugins`，ssh/web/wifi/adb 全 running 且 `source=local`；`df -k` userdata 3488K 已用 1004 KiB / 可用 2484 KiB（28.8%）；`/api/system` storage `total_kb=3488, used_kb=1004, free_kb=2484, use_pct=28.8`，mtd blocks `1/1/5/122/18/109`。
  3. 最终实机 UI（浏览器控制台 0 错误）：插件管理页存储环 28.8%（1004 KiB / 3.4 MiB）；文件管理默认 `userdata/plugins` 整分区条 `已用 1004 KiB / 3.4 MiB · 可用 2.4 MiB · 32/109 块 (28.8%)`，tooltip 显示 `32 / 109 块（每块 32 KiB）`；文件夹计算 plugins=776.7 KiB（5 文件）；根目录占用组合 plugins 67.3% / etc_rw 27.2% / srv 5.6%（合计 1.13 MiB）；闪存分区表：mtd0/1 32 KiB（1 块）0.4%，mtd2 160 KiB（5 块）2.0%，mtd3 3.8 MiB（122 块）47.7% 98.9% 余 42 KiB（1.3 块），mtd4 576 KiB（18 块）7.0% 95.4% 余 26 KiB（<1块），mtd5 3.4 MiB（109 块）42.6% 28.8% 余 2.4 MiB（77.6 块）；插件内存 ssh 212 KiB / web 164 KiB / wifi 80 KiB / adb 348 KiB（合计 804 KiB）；ADB `0123456789ABCDEF device` root shell 正常，SSH/Web/WiFi 正常。
- **文档同步与回滚**：README、`tools/build/README.md`、`tools/flash/README.md`、`docs/TODO-后续待办事项.md`、`docs/resource-layout-report.html`（6 分区连续占满、mtd5 3488K/109 块、Flash 实际占用 5.48 MiB/68.5%、恢复平台 172,472 B 占用保留）、`docs/v10-plugin-report.html`（最终 6 张实机截图与数据）、`docs/plugin-web-preview.html` 全部更新到最终值。旧 576K/3424K 布局回滚文件在 `tools/build/out/rollback_576k_userdata_3424k/`：`userdata_3424k_before_merge.bin`（3,506,176 B `579ddf29…`）需写回旧偏移 0x4A8000，配合旧 mtd0（`5dcc2ad9…`/`a4fb5505…`）或旧整片（`0eaf4437…`）；也可整片刷 v9/v8 恢复旧布局。恢复平台 `u-boot-diag.bin` 未重编（172,472 B `cff88bfe…`），仍动态读取 mtd0 分区表，静态默认表 640K 仅作无表兜底。

### 11.18 恢复平台 P0 去重定位：172,472 B → 155,784 B（RAM 实测通过，未写 Flash，2026-12-24）

- **目标**：精简路线 P0——去掉 U-Boot 动态重定位表 `.rel.dyn`（v8 中 16,496 B，2,062 条 `R_ARM_RELATIVE`），将恢复平台压到 160K（163,840 B）以内，为后续新增 recovery 分区做准备；本阶段不写 Flash，只做离线构建与 RAM 实测。
- **构建改动**（同步到 `tools/build/recovery-src/`）：
  - `.config` / `configs/zx297520v3_defconfig`：`CONFIG_SKIP_RELOCATE=y`（原位运行，不搬迁到 RAM 顶部）、`CONFIG_SYS_MALLOC_LEN=0x100000`（1 MiB 堆；`TOTAL_MALLOC_LEN=0x11F000`）。
  - `arch/arm/config.mk`：`CONFIG_SKIP_RELOCATE=y` 时不加链接 `-pie`（原 `arch/arm/config.mk` 无条件 `LDFLAGS_u-boot += -pie` 是 `.rel.dyn` 的来源），并跳过 `checkarmreloc`（无重定位可检查）；未启用时与原版一致。
  - `arch/arm/lib/crt0.S`：`CONFIG_SKIP_RELOCATE` 时跳过 `relocate_code` / `relocate_vectors`，设置 `sp=start_addr_sp`、`r9=new_gd` 后直接 `c_runtime_cpu_setup` → 清 BSS → `board_init_r`（镜像保持在链接地址 `0x21DF0000` 运行，`VBAR` 已在 `start.S` 指向 `_start`）。
  - `failsafe/failsafe.c`：P0 下（`GD_FLG_SKIP_RELOC`）将 `httpd_get_upload_buffer_size()` 限制在 `__image_copy_start` 下方 512KB 以内，避免大上传/备份窗口覆盖原位镜像；未启用时与原版一致。
  - 首轮静态产物：155,752 B，MD5 `8110aeb2d82e0bf437d2703b863112b6`，`.rel.dyn` 0 字节、`readelf -r` 无重定位、ELF entry `0x21DF0000`；已删除 `.rel.dyn` + `.got.plt`/`.hash` 等 16,720 B。
- **首轮 RAM 实测失败与根因**（经确认仅下载到 RAM，未写 Flash）：BootLoader 成功下载 155,752 B 并跳转 `0x21DF0000`，但 USB 一直停留在 `19D2:0256`，Web/RNDIS 未起来；冷插拔后 Linux 正常，mtd 未变。定位原因：设备为 **32MB DDR**（`ram_top=0x22000000`，`get_ram_size` 检测实际大小，而 DT 写 128MB 仅作初值），P0 `reserve_uboot()` 因 `GD_FLG_SKIP_RELOC` 未为镜像预留顶部空间，导致顶部 4.12MB 堆区 `0x21BD1000–0x21FF0000`（`0x21FF0000` 为 TLB 下界）**覆盖了原位镜像 `0x21DF0000–0x21E1A6FC`**；`initr_malloc()` 的 `mem_malloc_init()` 在 `CONFIG_SYS_MALLOC_CLEAR_ON_INIT=y` 下执行 `memset(0x21BD1000, 0, 0x41F000)`，把自身代码清空后挂死。这是首轮 155,752 B 候选无法启动的原因，不是去重定位指令/链接本身的问题。
- **修正**：将 `CONFIG_SYS_MALLOC_LEN` 从 `0x400000` 缩为 `0x100000`（`TOTAL_MALLOC_LEN=0x11F000`，恢复平台实际堆使用很小）：32MB DDR 下 TLB `0x21FF0000–0x21FF4000`，`relocaddr=0x21FF0000`，malloc `0x21ED1000–0x21FF0000`，镜像结束 `0x21E1A6FC`，两者之间留 `0xB6904`（约 730KB）栈空间；同时 failsafe 上传窗口限制在 `0x21DF0000-0x80000=0x21D70000` 以内。最终候选 **155,784 B**，MD5 `9418e9527c9002c5a9a87c0e9007c757`，SHA-256 `fbe8291ea365faf33e2b7c52a7b17be444c0d9f10a011c84502ff9587ca02fbc`；160K 分区余 **8,056 B**；`.rel.dyn` 仍为 0 字节、无任何重定位；版本串 `U-Boot 2027.01 [R1869Y Web Failsafe v8]`（Dec 24 2026 - 03:41:20 构建）。
- **第二轮 RAM 实测（通过现有 BootLoader 下载到 RAM，未写任何 Flash）**：
  1. 下载 155,784 B → `0x21DF0000`，Jump accepted 后约 1.0 秒 Web Failsafe 在 `http://10.11.11.1/` 就绪。
  2. `/version` 200；`/get_partitions` 动态读取最终 mtd0 表返回 7 项：zloader 32K@0、nvrofs 32K@0x8000、uboot 160K@0x10000、imagefs 3904K@0x38000、**rootfs 576K@0x408000**、**userdata 3488K@0x498000**、raw 8192K；`/get_flash_info` 200（XM25QU64C 8MB，ID 0x204117）。
  3. `/`、`/style.css`、`/main.js`、`/flashing.html`、`/fail.html` 均 200 gzip；`/404.html` 404。
  4. 只读备份校验：nvrofs 32,768 B MD5 `afbe5998…`、uboot 163,840 B `8edf4b30…`、rootfs 589,824 B `17e31a9f…`、imagefs 3,997,696 B `b338e268…`、raw 8,388,608 B 均读取成功；`userdata` 3,571,712 B 两次读取 MD5 均 `f18889bee157597931fd23a6ab0030d3`（首次在复用连接上出现一次 1MB IncompleteRead，改用新连接/`Connection: close` 后连续两次完整读取，属连接复用/瞬态，不是 P0 故障）。全程未调用任何写入/擦除/刷写接口。
  5. 测试后冷插拔回正常 Linux：`/proc/mtd` 仍 mtd4=00090000、mtd5=00368000；四插件本地运行、userdata 1004 KiB/28.8%、`app.js` 810b32d0… 等均未变。
- **产物与状态**：候选 `tools/build/out/recovery-p0/u-boot-diag-p0.bin`（构建与实测详情见同目录 `build-info.txt`）；源码改动已同步 `tools/build/recovery-src/`（含新增 `arch/arm/config.mk`、`arch/arm/lib/crt0.S` 与 README）。**默认 `tools/flash/u-boot-diag.bin` 仍为 v8 172,472 B MD5 `cff88bfe…`，未替换**；P0 候选尚未测试刷写路径（`/upload`+`/flash_step`、`/flash_chunk` write/erase），也未写 Flash。后续若采用 P0：可规划 160K recovery 分区（userdata 3488K/109 块 → 3328K/104 块 @0x498000，recovery 160K/5 块 @0x7D8000–0x800000），或保守 192K/256K；仍需先确定启动链方案并逐次确认 Flash 写入。

### 11.19 恢复平台 P1 精简：155,784 B → 129,200 B（+ CLI/env/boot/gmac，RAM 实测通过，未写 Flash，2026-12-24）

- **目标**：精简路线 P1——在 P0 原位运行基础上继续去掉 CLI/命令、env、boot/LMB/OF 地址翻译、GMAC 等恢复平台不需要的部分，目标约 130.1 KB（报告估算）；不写 Flash，仅离线构建与 RAM 实测。
- **P1 改动**（已同步 `tools/build/recovery-src/`）：
  - 配置：禁用 `CONFIG_ZX29_GMAC`（Failsafe 只用 USB RNDIS）、`CONFIG_LMB`、`CONFIG_REGEX`、`CONFIG_OF_TRANSLATE`；保留 P0 的 `CONFIG_SKIP_RELOCATE=y`、`CONFIG_SYS_MALLOC_LEN=0x100000`。
  - CLI/命令：`cmd/Makefile` 清空（不构建命令对象）；`board_late_init` 直接调用 `failsafe_main()`；`failsafe.c` 删除 `do_httpd`/`U_BOOT_CMD(httpd)` 并新增 `failsafe_main()`（保留升级完成后 1s 复位逻辑）；`dhcpd.c` 删除 `do_dhcpd`/`U_BOOT_CMD(dhcpd)`；`common/board_r.c` 的 `run_main_loop()` 改为直接返回（不调用 `main_loop()`），并移除 `initr_net`/`eth_initialize` 调用（原版 `board_late_init` 在进入 `initr_net` 前已阻塞在 Failsafe `net_loop`）。
  - env：`env/Makefile` 仅编译新建 `env/env_stub.c`（约 80B 桩：`env_get` 返回 NULL、`env_get_ulong/hex` 返回默认值、`env_set*` 空操作、`eth_env_*` 空操作）；`include/env.h` 在 `CONFIG_FAILSAFE` 下将 `U_BOOT_ENV_CALLBACK` 宏置空（移除回调表与 `on_console`/`on_ethaddr`/`on_loadaddr` 等回调函数）；`failsafe` 的 `start_web_failsafe()` 去掉 env_get/env_set；`drivers/usb/gadget/ether.c` 的 `usb_eth_start()` 连接超时固定为 60s（不再读 `cdc_connect_timeout`）；dhcpd 池默认值 `10.11.11.100~200` 不再依赖环境变量。
  - `net/eth_common.c`：`eth_set_current()` 在 `act==NULL && ethprime==NULL` 时仅在 current 为空时才清空，保留已选中的 `usb_ether` 设备（见下文首轮失败根因）。
  - 注：`cmd/`、`common/cli*.o`、`command` 主体、`main`、`env/*` 原文件、`lib/hashtable.o`、`lib/slre.o`、`lib/lmb.o`、`boot/image-fdt.o`、`boot/fdt_support.o`、`drivers/net/zx_gmac.o` 均已被链接器 `--gc-sections` 丢弃或未编译；仅保留 `env_stub.o` 与 `boot/image-board.o` 的 4B `image_load_addr`。
- **最终产物**：`tools/build/out/recovery-p1/u-boot-diag-p1.bin`，**129,200 B**（129.2 KB，低于报告 P1 估算 130.1 KB；160K 分区余 **34,640 B**；**128K 分区余 1,872 B**），MD5 `6b99f680acc60668e5c2f816315641dd`，SHA-256 `10e33b1faff8857bb4a8c6c18069e5168bb35c30e538e510f728aabab3647070`，版本串 `U-Boot 2027.01 [R1869Y Web Failsafe v8]`（Dec 24 2026 - 04:15:29 构建）。`.rel.dyn` 0 字节、`readelf -r` 无重定位、ELF entry `0x21DF0000`；段：`.text` 0x21df0000、`.text_rest` 0x21df03c0、`.rodata`、`.dtb.init.rodata`、`.data`、`__u_boot_list`、`.rel.dyn(0)`、`.bss` `0x21e0f8b0–0x21e13710`；32MB DDR 原位布局中镜像结束 `0x21E0F890`，与顶部 malloc `0x21ED1000–0x21FF0000` 间余量充足。
- **首轮 P1 RAM 实测失败与根因**（未写 Flash）：首版候选（129,200 B，MD5 `12fc9c695494e3372bdb6505203d9e0d`）下载/跳转成功，但 USB 停留在 `19D2:0256`，Web 无响应。原因：env 桩使 `env_get("ethprime")=NULL`，`net_loop(MTK_TCP)` 调用的 `eth_set_current()` 走 `else eth_set_dev(NULL)`，清掉了 `start_web_failsafe()` 刚显式选中的 `usb_ether`，随后 `net_init_loop()` 返回 `-ENONET`，`usb_eth_start()` 未执行。修正 `net/eth_common.c` 保留已选设备后重建，大小不变，MD5 更新为 `6b99f680…`。另外本轮 USB 监听器曾两次遇到进入 `19D2:0256` 时 `USB bulk open failed ([Errno 2] Entity not found)` 的瞬时枚举失败（设备自动回退正常 Linux），重试后成功，与候选无关。
- **修正后 RAM 实测**（经 question 确认，通过现有 BootLoader 下载到 RAM，**未写任何 Flash**）：
  1. 下载 129,200 B → `0x21DF0000`，约 **0.5 秒** Web Failsafe 就绪；`/version` 返回 `U-Boot 2027.01 [R1869Y Web Failsafe v8]` / `Dec 24 2026 - 04:15:29`。
  2. `/get_partitions` 动态读取最终 mtd0 表：zloader 32K@0、nvrofs 32K@0x8000、uboot 160K@0x10000、imagefs 3904K@0x38000、**rootfs 576K@0x408000**、**userdata 3488K@0x498000**、raw 8192K；`/get_flash_info` 200（XM25QU64C 8MB，ID 0x204117）。
  3. `/`、`/style.css`、`/main.js`、`/flashing.html`、`/fail.html` 均 200 gzip；`/404.html` 404。
  4. `/backup` 只读校验：nvrofs 32,768 B `afbe5998…`、uboot 163,840 B `8edf4b30…`、rootfs 589,824 B `17e31a9f…`、imagefs 3,997,696 B `b338e268…` 均一致；userdata 3,571,712 B 读取成功、raw 8,388,608 B 读取成功（连接复用下偶发 1MB IncompleteRead，改用新连接/`Connection: close` 后完整读取；P0 也存在同类瞬态）。全程未调用任何写入/擦除/刷写接口。
  5. 冷插拔回正常 Linux：`/proc/mtd` 仍 mtd4=00090000、mtd5=00368000；四插件本地运行、`plugin-mgr`/`app.js`/`.xil`/`wifi.cfg` MD5 均未变；userdata 运行期约 1016 KiB / 29.1%（JFFS2 实时波动）。
- **产物与状态**：候选 `tools/build/out/recovery-p1/u-boot-diag-p1.bin`，详情见 `tools/build/out/recovery-p1/build-info.txt`；源码快照 `tools/build/recovery-src/` 已更新为 P1。**随后按用户确认（“替换 PC 默认恢复平台”）已将 P1 替换为 PC 端默认 `tools/flash/u-boot-diag.bin`（129,200 B，MD5 `6b99f680acc60668e5c2f816315641dd`），旧 v8 172,472 B（`cff88bfe…`）备份到 `tools/flash/legacy/u-boot-diag-172472-v8.bin`，`tools/flash/checksums.txt` 已同步；设备 Flash 未改动，P1 写路径尚未实测**。P1 已可放进 128K/4 块 recovery 分区（余 1,872 B）：若采用，userdata 3488K/109 块 → 3360K/105 块，recovery @0x7E0000–0x800000；160K 余量 34,640 B（userdata 104 块 @0x7D8000）。仍需先做 P2（目标 ~120.1 KB，增加 128K 余量）或确认写路径/启动链方案，并逐次确认 Flash 写入。

### 11.20 恢复平台 P2 精简：129,200 B → 117,096 B（极简分配器 + UART 直写日志 + 去 console/stdio/serial 栈，RAM 实测通过，未写 Flash，2026-12-24）

- **目标与结果**：在 P1 基础上继续按 P2 方向裁剪（分配器/日志/UI），并保留排查所需日志。最终候选 `tools/build/out/recovery-p2/u-boot-diag-p2.bin` 为 **117,096 B（117.1 KB）**，低于报告估算的 120.1 KB；较 P1 129,200 B 减少 **12,104 B（9.4%）**，较 v8 172,472 B 减少 **55,376 B（32.1%）**；160K 分区余 **46,744 B**，**128K 分区余 13,976 B**。MD5 `672b956964cb95ef737dd44a70364f93`，SHA-256 `f7ac3e72ae5b90a2a110050dca4d219d48b1f9678990ee0904cf514576726e60`，构建时间 `Dec 24 2026 - 04:42:52 +0800`。
- **P2 改动**（源码已同步 `tools/build/recovery-src/`）：
  1. **极简分配器**：新增 `common/mini_malloc.c`，`common/Makefile` 用 `mini_malloc.o` 替换 `dlmalloc.o`。单线程 first-fit 物理块链 + 16B 块头边界标记（`size`/`prev_size`/`used`/`pad`，块大小 8B 对齐），支持 `malloc/calloc/realloc/free/memalign`（含 64B 对齐）、`initf_malloc`、`mem_malloc_init`；预重定位阶段（`GD_FLG_FULL_MALLOC_INIT` 未置位）仍回退 `malloc_simple/memalign_simple`；释放时前后合并，尾部余量 ≥24B 分割。堆范围仍为 0x21ED1000–0x21FF0000（`TOTAL_MALLOC_LEN=0x11F000`），`mem_malloc_init` 仍按原逻辑清零堆，未改变 P0 原位内存布局。rndis 发送每包 `memalign(64, …)`/`free`、TCP 连接反复 `malloc`/`free` 均依赖该复用。
  2. **保留日志路径、去掉通用 console/stdio/DM serial 栈**：用户明确要求“保留日志”“只需要保留之前排查需要用到的日志路径”。`lib/vsprintf.c` 的 `printf/vprintf` 保持原实现，所有现有 `printf` 日志文本和调用保留；新增 `common/silent_console.c`，把 `putc/puts` 改为直写 PL011 `uart1 @ 0x1408000`（轮询 `FR.TXFF(bit5)` 后写 `DR`，`\n` 自动补 `\r`），沿用 DTS `uart1 skip-init`（BootROM 已初始化，115200 8N1），不重新配置时钟/波特率；同时提供 `debug_uart_init` 空桩及 console/stdio/serial 的取字符、注册等空桩（`ctrlc` 恒 0）。不增加日志环缓冲或 Web 日志接口。
  3. **去除未用控制台/导出/显示初始化**：`common/Makefile` 去掉 `console.o`、`stdio.o`、`exports.o`；`drivers/Makefile` 去掉 `serial/` 目录；`common/board_f.c` 移除 `init_baud_rate/serial_init/console_init_f/display_options/display_text_info/checkcpu/print_cpuinfo/show_board_info/announce_dram_init/show_dram_config/display_new_sp` 等调用；`common/board_r.c` 移除 `stdio_init_tables/serial_initialize/initr_announce/dm_announce/stdio_add_devices/jumptable_init/console_init_r/console_announce_r/show_board_info` 等调用；保留 `initr_malloc`、DM/USB/clk/timer、`board_late_init → failsafe_main()` 及全部 Failsafe 路由/页面/只读备份逻辑（未改 `failsafe/failsafe.c`、`zx_flash.c`、`dhcpd.c`）。
  4. **构建小坑**：去掉 `drivers/serial/` 后首次链接失败：`arch/arm/lib/crt0.o` 的 `debug_uart_init` 未定义（原本由 `serial_pl01x.c` 的 `DEBUG_UART_FUNCS` 提供）；在 `silent_console.c` 增加空桩后链接通过。移除初始化调用后 `board_f.c`/`board_r.c` 有若干未使用 static 函数告警，编译器会丢弃，未影响体积/功能。
  5. **日志抓取说明**：之前 P1 实测并未实际采集 UART（脚本只记录 PC 侧 USB 下载输出与 HTTP 响应；测试机无 COM 口）；P2 保留的是 `printf → UART1` 输出路径，尚未在硬件上实际抓取 UART 字节，后续接 USB-TTL（115200 8N1）可直接查看；未额外新增调试接口。
- **最终产物静态检查**：`tools/build/out/recovery-p2/u-boot-diag-p2.bin`，**117,096 B**；ELF entry `0x21DF0000`；`.rel.dyn` **0 字节**，`readelf -r` 无重定位。区段：`.text` 936 B（+24 B 对齐）、`.text_rest` 87,244 B、`.rodata` 23,738 B、`.dtb.init.rodata` 2,032 B、`.data` 1,436 B、`__u_boot_list` 1,676 B、`.rel.dyn` 0、`.bss` 15,784 B；镜像结束 `0x21E0C968`，堆 `0x21ED1000–0x21FF0000` 与镜像间余量约 773 KB。符号确认 `printf/vprintf/puts/putc/start_web_failsafe/failsafe_main/version_handler/file_handler/backup_handler/flash_chunk_handler/flash_step_handler/upload_handler/get_partitions_handler/flash_info_handler` 均在；`console.o/stdio.o/exports.o/display_options.o/serial-uclass.o/serial_pl01x.o` 均未链接，`silent_console.o`/`mini_malloc.o` 已链接。
- **RAM 实测**（经 question 确认，经现有 19D2:0256 BootLoader 下载 117,096 B → `0x21DF0000`；**全程只读，未调用 `/upload`、`/flash_chunk`、`/flash_step` 或任何写入/擦除接口，未写 Flash**）：
  1. 约 **0.5 秒** Web Failsafe 就绪；`/version` 返回 `U-Boot 2027.01 [R1869Y Web Failsafe v8]` / `Dec 24 2026 - 04:42:52 +0800`。
  2. `/get_partitions` 动态读取最终 mtd0 表：zloader 32K@0、nvrofs 32K@0x8000、uboot 160K@0x10000、imagefs 3904K@0x38000、**rootfs 576K@0x408000**、**userdata 3488K@0x498000**、raw 8192K；`/get_flash_info` 200（XM25QU64C 8MB，ID 0x204117，Quad SPI QE set/self-test OK）。
  3. `/`、`/style.css`、`/main.js`、`/flashing.html`、`/fail.html` 均 200 gzip；`/404.html` 404（247 B）。连续 120 次页面 GET（`/`+`/style.css`+`/main.js`）**0 错误**，验证连接创建/关闭与 mini_malloc 复用。
  4. `/backup` 只读校验：nvrofs 32,768 B `afbe5998…`、uboot 163,840 B `8edf4b30…`、rootfs 589,824 B `17e31a9f…`、imagefs 3,997,696 B `b338e268…`、zloader 32,768 B `c3df06b2…` 均与期望一致；`userdata` 3,571,712 B 读取完整，MD5 `49989f33cc15c7f32ea5335b0756feeb`（较 P1 测试时 `5ba51cbf…` 变化，属 Linux 运行期间 JFFS2 可写分区实时内容变化，不是 P2 写入）；`raw` 8,388,608 B 完整读取，MD5 `4a050baec05b7e25dcce2afba8db4cb2`，与各分区切片逐一比对 **全部一致**且尾部无多余数据。
  5. 偶发瞬态：imagefs/userdata/raw 多次在读到恰好 1MB 时出现 `IncompleteRead(1048576 bytes read, ... more expected)`（与 P0/P1 已记录的同类瞬态一致，与本次分配器/控制台裁剪无关）；新建连接重试后均完整读取，raw 连续多次完整读取 MD5 稳定（`4a050bae…`），连续 120 次页面 GET 与 raw 多次 8MB 流式传输也验证了 rndis 每包分配/释放可正常复用。
  6. 测试后冷插拔回正常 Linux：`/proc/mtd` 仍 mtd4=00090000、mtd5=00368000；四插件本地运行（ssh/web/wifi/adb）；`plugin-mgr` `3e1f6335…`、`app.js` `810b32d0…`、四 `.xil` 与 `wifi.cfg` MD5 均未变；userdata 运行期 1016 KiB / 29.1%（JFFS2 实时波动）。
- **产物与状态**：候选 `tools/build/out/recovery-p2/u-boot-diag-p2.bin`，详情见 `tools/build/out/recovery-p2/build-info.txt`；源码快照 `tools/build/recovery-src/` 已更新为 P2 候选。**随后按用户确认（“切换到P2并更新resource-layout-report”）已将 P2 替换为默认 `tools/flash/u-boot-diag.bin`（117,096 B，MD5 `672b9569…`），旧 P1 129,200 B（`6b99f680…`）备份到 `tools/flash/legacy/u-boot-diag-129200-p1.bin`，`tools/flash/checksums.txt` 已同步，旧 v8 172,472 B 仍在 `tools/flash/legacy/u-boot-diag-172472-v8.bin`；设备 Flash 未改动，P2 写路径尚未实测**。P2 可放进 **128K/4 块** recovery 分区（余 13,976 B）：若采用，userdata 3488K/109 块 → 3360K/105 块，recovery @0x7E0000–0x800000；160K（userdata 104 块 @0x7D8000）余 46,744 B。后续是否将 P2 设为默认、测试写路径或规划 recovery 分区，需另行确认。
