# R1869Y Web Failsafe 开发指南

[项目首页](../../README.md) · [加载恢复平台与备份](../../tools/flash/README.md) · [Linux 固件构建](../../tools/build/README.md)

Web Failsafe v8 是在 RAM 中运行的独立恢复环境，提供固件刷写、备份导出和闪存分区查看。仅加载恢复程序不会覆盖闪存。**刷入本项目的 v10 Linux 固件后，设备原有的 4G 功能将无法使用。**

本目录按 U-Boot 源树的相对路径保存 ZX297520V3 移植版的**改动快照**。独立重建需要与之匹配的 `7520v3-u-boot-main` 源树（U-Boot 2027.01）。若只想恢复设备，请按[刷机指南](../../tools/flash/README.md)使用随附程序。

## 当前程序与历史记录

| 项目 | 当前值 |
| --- | --- |
| 下载到 RAM 的程序 | [tools/flash/u-boot-diag.bin](../../tools/flash/u-boot-diag.bin) |
| 版本标识 | `R1869Y Web Failsafe v8`，P2 裁剪配置 |
| 二进制大小 | 117,608 字节，距 128 KiB 尚有 13,464 字节 |
| 编译配置 | [当前配置](.config) · [板级默认配置](configs/zx297520v3_defconfig) |
| 链接地址 | `0x21DF0000`，启用 `CONFIG_SKIP_RELOCATE` |
| 传输 | USB RNDIS `0D00:0721`，HTTP `10.11.11.1`，端口 80 |

当前程序的 MD5 为 `fb153c6692bbaf03e48c48d8971d0289`，与仓库中的 `backup/recovery-p2/u-boot-diag-p2.bin` 一致。

[早期 P2 构建记录](../../backup/recovery-p2/build-info.txt) 对应的是 **117,096 字节**候选版。记录中的体积、摘要和测试结果只能用于识别当时的构建。当前文件请核对[工具校验清单](../../tools/flash/checksums.txt)。

## 分区识别

[闪存驱动](failsafe/zx_flash.c) 识别 XM25QU64C 8 MiB SPI NOR，读取并检查设备上的 ZTE 分区表。表可用时按实读值建立动态分区，找不到有效表时回退到静态 v8 布局。恢复平台的 v8 版本号不能用来推断正在运行的 Linux 固件布局。

| 来源 | rootfs 起点 / 容量 | userdata 起点 / 容量 |
| --- | --- | --- |
| v8 静态回退表 | `0x408000` / 640 KiB | `0x4A8000` / 3,424 KiB |
| [v10 最终布局](../../tools/build/README.md#分区布局) | `0x408000` / 576 KiB | `0x498000` / 3,488 KiB |

页面的选择卡片使用静态初值，容量限制优先读取 `/get_partitions` 的对应项。调试时同时检查 `has_ptable`、分区名称、起始偏移和大小。读取失败或使用回退值时，不要假定设备符合 v10 分区条件。

## 源码导航

| 模块 | 入口与职责 |
| --- | --- |
| 板级启动 | [zx297520v3.c](board/zx/zx297520v3/zx297520v3.c) 在 `board_late_init` 初始化闪存并直接调用 `failsafe_main` |
| HTTP 与分区 | [failsafe.c](failsafe/failsafe.c) 管理静态资源、上传和进度。[zx_flash.h](failsafe/zx_flash.h) 定义闪存接口 |
| USB 网络 | [ether.c](drivers/usb/gadget/ether.c) 设置连接等待时间，[eth_common.c](net/eth_common.c) 保留已选 USB 网卡，[dhcpd.c](failsafe/dhcpd.c) 提供地址分配 |
| 上传会话 | [mtk_httpd.c](net/mtk_httpd.c) 用非零递增 ID 区分上传，避免引入随机库 |
| 前端资源 | [fsdata/](failsafe/fsdata/) 含四个 HTML 页面、CSS、JS 及构建规则 |
| 内存分配 | [mini_malloc.c](common/mini_malloc.c) 使用首次适配与相邻空闲块合并，保留对齐分配接口 |
| 日志与控制台 | [silent_console.c](common/silent_console.c) 保留 `printf` 日志，经 PL011 UART1 直接输出 |
| 环境变量 | [env_stub.c](env/env_stub.c) 及 [env.h](include/env.h) 为裁剪配置提供默认值和空实现 |

### 三次裁剪保留的约束

- **P0 原位运行。** [ARM 链接配置](arch/arm/config.mk)与 [crt0.S](arch/arm/lib/crt0.S) 配合跳过重定位，保留 BSS 初始化。堆配置为 1 MiB。上传缓冲区以实际内存上界和镜像起点为限，额外保留 512 KiB 间隔。
- **P1 直接启动。** 不经过命令行启动 HTTP 服务。命令列表、通用环境变量和重复网络初始化已裁剪。不要重新引入 `rand()` 或依赖 CLI 的启动路径。
- **P2 精简运行时。** [board_f.c](common/board_f.c)、[board_r.c](common/board_r.c)、[common/Makefile](common/Makefile) 与 [drivers/Makefile](drivers/Makefile) 配套使用。移除了通用 console、stdio、DM serial 和导出跳转表。串口沿用 `skip-init`，底层写入 `0x1408000`，没有增加 Web 日志缓冲。

## 页面与接口

[首页](failsafe/fsdata/index.html) 和 [主脚本](failsafe/fsdata/main.js) 共享三个页签。上传确认后进入 [flashing.html](failsafe/fsdata/flashing.html)。界面失败与未命中资源分别由 [fail.html](failsafe/fsdata/fail.html) 和 [404.html](failsafe/fsdata/404.html) 处理。

| 路径 | 用途 |
| --- | --- |
| `/version`、`/get_flash_info` | 恢复版本与闪存型号 |
| `/get_partitions` | 返回分区表来源、偏移和大小 |
| `/backup` | 整片或指定分区导出。项目记录中单独读取 zloader 曾挂起，优先导出整片 |
| `/upload`、`/flash_step` | 上传、核对长度和 MD5，然后分步擦除和写入 |
| `/flash_chunk` | 分段擦除、写入与重试 |

`/flash_chunk` 使用 `multipart/form-data` 表单，按操作模式、地址、长度、内容摘要及可选 `nonce` 判断重复请求。[rootfs 写入脚本](../../tools/flash/flash_rootfs_chunk.py) 每次操作都会生成新值。仅比较长度和地址的描述对应旧实现。

## 重建环境

历史构建使用 ARM GNU Toolchain 13.3.1（`arm-none-eabi-`）、GNU Make 4.4.1、Git for Windows 的 shell 与 awk、Zig 0.14.1 和针对主机编译器的 `hcc.sh` 包装脚本。完整 U-Boot 源树及该包装脚本需自行准备。下列命令假定工具已在 `PATH`，工作路径不含空格。

### 将快照应用到独立副本

从本项目根目录执行。将 `UBOOT_SRC` 环境变量指向一份可覆盖的完整源树副本。脚本检查外部源树后复制本目录的代码和配置，包含隐藏的 `.config`。不要覆盖唯一的原始源码。

```powershell
if (-not $env:UBOOT_SRC) { throw 'Set UBOOT_SRC to a working copy' }
$tree = (Resolve-Path -LiteralPath $env:UBOOT_SRC).Path
$snapshot = (Resolve-Path -LiteralPath .\src\recovery).Path
if ($tree -eq $snapshot -or !(Test-Path -LiteralPath "$tree\Makefile")) {
    throw 'Expected a complete U-Boot tree'
}
Get-ChildItem -LiteralPath $snapshot -Force | Where-Object Name -ne 'README.md' |
    Copy-Item -Destination $tree -Recurse -Force
```

### 压缩和编译

[fsdata/Makefile](failsafe/fsdata/Makefile) 默认使用 `gzip -9 -n -c`。要重现当前网页资源的压缩方式，准备 Python 3、Node.js 和以下工具。`HOSTCC` 需指向本机构建可用的主机编译器或包装脚本。

```powershell
python -m pip install minify-html==0.18.1 zopfli==0.4.3
npm install --prefix .\build\web-tools --ignore-scripts --no-audit --no-fund terser@5.44.1

$pack = (Resolve-Path .\tools\build\pack_recovery.py).Path.Replace('\','/')
$terser = (Resolve-Path .\build\web-tools\node_modules\terser\bin\terser).Path.Replace('\','/')
if (-not $env:HOSTCC) { throw 'Set HOSTCC for the host build' }
$hc = $env:HOSTCC.Replace('\','/')
Push-Location $tree
try {
    make -j4 CROSS_COMPILE=arm-none-eabi- "HOSTCC=$hc" "WEB_GZIP=python $pack --terser $terser"
    if ($LASTEXITCODE -ne 0) { throw 'U-Boot build failed' }
    Get-Item -LiteralPath .\u-boot.bin | Select-Object Name,Length
    Get-FileHash -LiteralPath .\u-boot.bin -Algorithm SHA256
} finally {
    Pop-Location
}
```

[pack_recovery.py](../../tools/build/pack_recovery.py) 通过标准输出交付 gzip 字节。使用 Terser 时要保留 HTML 内联事件调用的 `$`、`backup` 和 `loadParts`。当前程序中六项 gzip 资源合计 **9,114 字节**。修改压缩参数时应在干净的工作副本中重新生成所有嵌入对象，避免旧对象混入。

| 文件 | gzip 字节 |
| --- | ---: |
| `index.html` | 2,740 |
| `main.js` | 2,929 |
| `style.css` | 2,511 |
| `flashing.html` | 403 |
| `fail.html` | 311 |
| `404.html` | 220 |

## 验证清单

1. 检查构建结果中的入口地址、重定位和镜像边界。对原位运行的版本，确认没有需要运行时处理的重定位。版本字符串与构建时间可能改变二进制摘要。
2. 保留 `CONFIG_USB`、`CONFIG_DM_USB`、`CONFIG_DM_USB_GADGET`、`CONFIG_USB_GADGET`、`CONFIG_USB_GADGET_DWC2_OTG`、`CONFIG_USB_ETHER` 和 `CONFIG_USB_ETH_RNDIS`。缺少 USB gadget 轮询或 RNDIS 将无法使用网页。
3. 做只读验证时，记录实际程序摘要，检查 RNDIS、版本、芯片、分区和 gzip 页面。核对整片导出大小及分区切片。把 RAM 启动、导出测试和实际写入结果分开记录。
4. 重建成功不会自动替换 `tools/flash/u-boot-diag.bin`。发布时应核对加载器、程序和清单的一致性。历史过程见[启动链记录](../../docs/NOTES-启动链踩坑记录.md)。
