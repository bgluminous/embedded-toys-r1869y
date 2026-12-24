# R1869Y 恢复平台 U-Boot 改动源码快照

本目录保存 **R1869Y 专用 Web Failsafe 恢复平台**（`tools/flash/u-boot-diag.bin`）相对原 U-Boot 2027.01 ZX297520V3 源码树（`7520v3-u-boot-main`）的改动文件，按源码树相对路径存放，不是完整可独立编译的 U-Boot 树。

完整原版 U-Boot 备份与旧版产物在构建机临时目录 `C:\Users\Luminous\AppData\Local\Temp\opencode\r1869y\loader\src_uboot\`（`orig_backup\` 为修改前备份）。

## 文件对应

| 文件 | 说明 |
|---|---|
| `.config`、`configs/zx297520v3_defconfig` | 裁剪配置：保留 USB gadget/RNDIS、MTK TCP/HTTPD；禁用 bootstd/bootm/env/net boot/LZMA/ZLIB/HASH/随机库等（不依赖 LIB_RAND，见下文）。P0/P1 配置含 `CONFIG_SKIP_RELOCATE=y`、`CONFIG_SYS_MALLOC_LEN=0x100000`（1 MiB 堆）；P1 另禁用 `CONFIG_ZX29_GMAC`、`CONFIG_LMB`、`CONFIG_REGEX`、`CONFIG_OF_TRANSLATE` |
| `board/zx/zx297520v3/zx297520v3.c` | `board_late_init` 打印 CPU 时钟后调用 `zx_flash_init()` + `failsafe_main()`（P1 去掉 `run_command("httpd")`、env/RNDIS 重复初始化与 `command.h` 依赖），删除 stock boot/GPIO 复位检测/bootargs |
| `failsafe/failsafe.c` | 合并静态资源和纯文本响应，按原顺序匹配上传目标，复用刷写进度 JSON 输出；默认 IP `10.11.11.1`；`version_handler` 标识 `R1869Y Web Failsafe v8`；P0 原位运行时将 HTTP 上传窗口限制在 `__image_copy_start` 下方 512KB 内（`#ifdef CONFIG_SKIP_RELOCATE`）；P1 删除 `do_httpd`/`U_BOOT_CMD(httpd)`，改为 `failsafe_main()`（保留升级完成后 1s 复位），不依赖环境变量 |
| `failsafe/dhcpd.c` | 默认回退 IP 改为 `10.11.11.1`（地址池 `10.11.11.100~200` 默认值；env 仅作可选覆盖）；P1 删除 `do_dhcpd`/`U_BOOT_CMD(dhcpd)` |
| `failsafe/zx_flash.c`、`.h`、`Makefile` | NOR-only：仅 `XM25QU64C 8MB` 与 v8 六分区布局（nvrofs 32K SquashFS @0x8000 / uboot @0x10000 / imagefs 3904K @0x38000 / rootfs @0x408000 / userdata 3424K @0x4A8000）；删除 NAND/BBM/profile/16MB/mtdparts/mirror 与未使用函数；不编译 `zx_stock_boot.c` |
| `net/mtk_httpd.c` | 上传 ID 由 `rand()` 改为单调递增 `upload_id_seq`（非零），避免为单个 ID 恢复随机库配置 |
| `failsafe/fsdata/` | R1869Y 专用页面（`index.html`、`style.css`、`main.js`、`flashing.html`、`fail.html`、`404.html`、`Makefile`，已删 `booting`）；三个页签按当前最高内容共用一行，预留滚动条位置。弹窗关闭与 toast 提示不依赖 form 提交或 `alert()`，兼容沙箱预览 |
| `arch/arm/config.mk` | P0：`CONFIG_SKIP_RELOCATE=y` 时不加链接 `-pie`（消除 `.rel.dyn`），并跳过 `checkarmreloc`（无动态重定位）；未启用该配置时与原版一致 |
| `arch/arm/lib/crt0.S` | P0：`CONFIG_SKIP_RELOCATE` 时跳过 `relocate_code`/`relocate_vectors`，使用 `new_gd`/`start_addr_sp`、清 BSS 后直接进入 `board_init_r`（原位运行于 `0x21DF0000`）；未启用时与原版一致 |
| `cmd/Makefile` | P1：清空命令对象列表（恢复平台不再构建任何 U-Boot 命令，无 CLI/command 依赖） |
| `env/Makefile`、`env/env_stub.c` | P1：环境子系统不构建原 `env/*.c`，仅编译约 80B 的最小桩（`env_get` 返回 NULL、`env_get_ulong/hex` 返回默认值、`env_set*` 空操作、`eth_env_*` 空操作） |
| `include/env.h` | P1：`CONFIG_FAILSAFE` 下将 `U_BOOT_ENV_CALLBACK` 宏置空，移除 env callback 表及 `on_console`/`on_ethaddr`/`on_loadaddr` 等回调函数 |
| `common/board_r.c` | P1：`run_main_loop()` 不再调用 `main_loop()`（直接返回，避免链接 CLI/main）；移除 `initr_net`/`eth_initialize` 调用（原版 board_late_init 在进入 initr_net 前已阻塞于 Failsafe）；P2：移除 `stdio_init_tables`/`serial_initialize`/`initr_announce`/`dm_announce`/`stdio_add_devices`/`jumptable_init`/`console_init_r`/`console_announce_r`/`show_board_info` 等初始化调用 |
| `drivers/usb/gadget/ether.c` | P1：`usb_eth_start()` 连接超时固定为 60s（不再读 `cdc_connect_timeout` 等环境变量） |
| `net/eth_common.c` | P1：`eth_set_current()` 在环境变量缺失（`ethact`/`ethprime`=NULL）时保留已选中的 `usb_ether`，不再调用 `eth_set_dev(NULL)` 清空当前网卡 |
| `common/board_f.c` | P2：移除 `init_baud_rate`/`serial_init`/`console_init_f`/`display_options`/`display_text_info`/`checkcpu`/`print_cpuinfo`/`show_board_info`/`announce_dram_init`/`show_dram_config`/`display_new_sp` 等串口、控制台与显示初始化调用（保留 timer/DRAM/DM 等必需初始化） |
| `common/Makefile` | P2：`dlmalloc.o` 改为 `mini_malloc.o`，新增 `silent_console.o`，移除 `console.o`、`stdio.o`、`exports.o` 构建 |
| `common/mini_malloc.c` | P2（新增）：极简 first-fit 物理块分配器（16B 边界标记块头，8B 对齐），支持 `malloc/calloc/realloc/free/memalign`（含 64B 对齐）、`initf_malloc`/`mem_malloc_init`；预重定位阶段仍回退 `malloc_simple/memalign_simple`；释放时前后合并；替代 dlmalloc |
| `common/silent_console.c` | P2（新增）：极简 PL011 直写 UART 日志：`uart1 @ 0x1408000`，轮询 `FR.TXFF(bit5)` 后写 `DR`，`\n` 自动补 `\r`；沿用 DTS `skip-init`；保留 `printf/vprintf` 原实现，所有现有日志文本不变；提供 `debug_uart_init` 空桩及 console/stdio/serial 取字符/注册等空桩（`ctrlc` 恒 0）。未增加日志缓冲或 Web 日志接口 |
| `drivers/Makefile` | P2：移除 `serial/` 目录构建（不再编译通用 DM serial/PL01x 驱动栈） |

## 构建环境与命令

当前默认 `tools/flash/u-boot-diag.bin` 为 **P2：117,096 B，MD5 `672b956964cb95ef737dd44a70364f93`**。旧版 P0/P1 候选、旧恢复 U-Boot 备份以及 v6–v9 历史数据已清理，仅保留当前 P2 与 `backup/` 原厂备份。完整重编时版本时间等字段可能改变，体积与 MD5 以实际产物为准。

**P2 默认（+ 极简分配器/直写 UART 日志/去 console·stdio·serial 栈，2026-12-24）**：`tools/build/out/recovery-p2/u-boot-diag-p2.bin`，**117,096 B**（128K 分区余 **13,976 B**；160K 分区余 46,744 B；低于报告 P2 估算 120.1 KB），MD5 `672b956964cb95ef737dd44a70364f93`，SHA-256 `f7ac3e72ae5b90a2a110050dca4d219d48b1f9678990ee0904cf514576726e60`；`.rel.dyn` 为 0 字节、无重定位，entry `0x21DF0000`。改动：`common/mini_malloc.c` 替代 dlmalloc（first-fit + 边界标记，支持 free/memalign）；保留全部 `printf/vprintf` 日志文本与调用，底层改为 `common/silent_console.c` 直写 PL011 `uart1 @ 0x1408000`（沿用 `skip-init`，无额外日志缓冲/Web 接口）；去掉通用 console/stdio/DM serial/PL01x 栈、`exports.o`/`jumptable_init`、`display_options` 等；所有 Failsafe 路由/页面/只读备份逻辑不变。已通过现有 BootLoader 下载到 RAM 实测（**未写任何 Flash**）：Web Failsafe 约 0.5s 就绪，`/version`、`/get_partitions` 最终 v10 动态表、`/get_flash_info`、页面 200 gzip、`/404.html` 404、连续 120 次页面 GET 无错误、`/backup` 只读校验（nvrofs/uboot/rootfs/imagefs/userdata/raw，raw 切片与各分区逐一一致）全部通过。**已替换为默认 `tools/flash/u-boot-diag.bin`，尚未实测刷写路径**；详见 [out/recovery-p2/build-info.txt](../out/recovery-p2/build-info.txt)。

历史提示：P0/P1 的详细记录保留在 `docs/NOTES-启动链踩坑记录.md` 与 `docs/TODO-后续待办事项.md`，对应旧候选与 legacy 二进制已清理。

构建机工具位于 `C:\Users\Luminous\AppData\Local\Temp\opencode\tools\`：

- `arm-none-eabi-gcc 13.3.1`（`armgcc\arm-gnu-toolchain-13.3.rel1-mingw-w64-i686-arm-none-eabi\bin`）
- `make.exe 4.4.1`（`bin\make.exe`）
- `zig cc 0.14.1`（`zig-x86_64-windows-0.14.1`）+ `ubtools/hcc.sh` 包装为 `HOSTCC`
- Git for Windows 的 `usr\bin`（提供 sh/awk 等）
- 发布版在构建机使用 Python 3.13、`minify-html==0.18.1`、`zopfli==0.4.3`、Node.js 与 `terser@5.44.1`。Terser 为可选的 JS 压缩步骤，保留 HTML 内调用的 `$`、`backup` 和 `loadParts`。

下面的命令从项目根目录运行。完整源码树需先应用本快照的配置和其余源码，工具链需已解压。同步本快照修改的所有文件（`.config`、defconfig、`arch/arm/config.mk`、`arch/arm/lib/crt0.S`、`board/zx/zx297520v3/zx297520v3.c`、`failsafe/*`、`drivers/usb/gadget/ether.c`、`common/Makefile`、`common/board_f.c`、`common/board_r.c`、`common/mini_malloc.c`、`common/silent_console.c`、`drivers/Makefile`、`env/Makefile`、`env/env_stub.c`、`cmd/Makefile`、`net/eth_common.c`、`include/env.h` 与网页），保留原树中的 `embed.S`；注意 `common/dlmalloc.c` 不再参与构建，`common/console.c`/`common/stdio.c` 保持原文件但不再构建。注意：本快照当前为 P2 候选（P1 配置 + P2 的 `common/`/`drivers/Makefile` 改动；`CONFIG_SKIP_RELOCATE=y`、`CONFIG_SYS_MALLOC_LEN=0x100000`，并禁用 GMAC/LMB/REGEX/OF_TRANSLATE、CLI 命令与环境子系统）；重建 v8 默认版需还原 `.config`/defconfig 以及 P0/P1/P2 修改的源文件。

```powershell
$T = 'C:\Users\Luminous\AppData\Local\Temp\opencode'
$U = "$T\r1869y\loader\src_uboot\7520v3-u-boot-main"
$pack = (Resolve-Path .\tools\build\pack_recovery.py).Path.Replace('\','/')
Copy-Item .\tools\build\recovery-src\failsafe\failsafe.c -Destination "$U\failsafe"
Copy-Item .\tools\build\recovery-src\board\zx\zx297520v3\zx297520v3.c -Destination "$U\board\zx\zx297520v3"
Copy-Item .\tools\build\recovery-src\common\* -Destination "$U\common"
Copy-Item .\tools\build\recovery-src\drivers\Makefile -Destination "$U\drivers"
Copy-Item .\tools\build\recovery-src\failsafe\fsdata\* -Destination "$U\failsafe\fsdata"
python -m pip install minify-html==0.18.1 zopfli==0.4.3
$min = Join-Path $env:TEMP 'r1869y-web-tools'
npm install --prefix "$min" --ignore-scripts --no-audit --no-fund terser@5.44.1
$terser = (Resolve-Path "$min\node_modules\terser\bin\terser").Path.Replace('\','/')
$hc = ($T -replace '\\','/') + '/tools/ubtools/hcc.sh'
$env:PATH = "$T\tools\ubtools;$T\tools\zig-x86_64-windows-0.14.1;C:\Program Files\Git\usr\bin;$T\tools\bin;$T\tools\armgcc\arm-gnu-toolchain-13.3.rel1-mingw-w64-i686-arm-none-eabi\bin;$env:PATH"
Set-Location $U
& "$T\tools\bin\make.exe" -j4 CROSS_COMPILE=arm-none-eabi- "HOSTCC=$hc" "WEB_GZIP=python $pack --terser $terser"
if ($LASTEXITCODE -ne 0) { throw 'U-Boot build failed' }
Get-FileHash "$U\u-boot.bin" -Algorithm MD5
```

v8 本次六个文件共 **9,114 B**（v7 为 9,115 B，v6 为 9,118 B）。跳过 terser 时体积略大，以实际产物与 gzip 对象核对为准；建议保留 Terser 步骤。三个构建方式均输出标准 gzip，设备端无需新增依赖。改动压缩脚本或更换参数后，应重建六个嵌入对象并核对大小。

## 关键坑（重新编译前必看）

1. **不能禁用 `CONFIG_USB`**：`failsafe`/gadget 轮询依赖 `dm_usb_gadget_handle_interrupts`，且 RNDIS 需要 `CONFIG_USB=y`、`CONFIG_DM_USB=y`、`CONFIG_DM_USB_GADGET=y`、`CONFIG_USB_GADGET=y`、`CONFIG_USB_GADGET_DWC2_OTG=y`、`CONFIG_USB_ETHER=y`、`CONFIG_USB_ETH_RNDIS=y`。
2. **`rand()` 链接坑**：`net/mtk_httpd.c` 原来用 `rand()` 生成上传 ID，而 `CONFIG_CMD_RANDOM` 依赖 `CMD_MEMORY`、`LIB_RAND` 又受多项功能选择约束；裁剪后 syncconfig 会把它们丢掉，链接报 `undefined reference to rand`。源码已改为 `++upload_id_seq`，无需再打开随机库；`configs/zx297520v3_defconfig` 中也不要残留 `CONFIG_LIB_RAND=y`。
3. **链接告警**：`arm-none-eabi-ld: warning: -z norelro ignored` 与 `CONFIG_OF_EMBED` 提示为原有/无害告警。若出现 `spifc_write_fifo defined but not used` 等未使用函数告警，应删除对应死代码。
4. 改动 `fsdata/*.html/css/js` 后 `make` 会自动 gzip 并重编嵌入对象；不要保留已删除页面的旧 `.gz/.o` 残留（例如 `booting`）。

## 页面离线预览

旧版恢复平台离线预览（`docs/recovery-ui-preview.html`）及生成脚本 `preview_recovery.py` 已随旧版数据清理；当前恢复平台页面源文件保留在 `failsafe/fsdata/`。
