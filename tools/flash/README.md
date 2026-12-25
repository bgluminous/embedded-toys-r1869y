> [!CAUTION]
> **刷入本固件后，R1869Y 原有的 4G 功能将无法使用。**
> 如果你仍需通过 SIM 卡使用 4G 上网，请勿刷入。

# 刷机、备份与回滚

[项目首页](../../README.md) · [固件下载](../../README.md#固件下载) · [分区布局](../build/README.md#分区布局) · [恢复平台源码](../../src/recovery/README.md)

仅适用于 **R1869Y / ZX297520V3 / XM25QU64C 8 MiB SPI NOR**。下文使用 Windows PowerShell。流程从识别设备、加载到内存、备份开始，写入前再选定一种方式。

> [!WARNING]
> 整片镜像会替换包括分区表和用户数据在内的全部内容。先导出并妥善保存**这台设备自己的**完整备份。核对型号、容量、目标分区和文件校验值。写入过程中保持供电和 USB 连接。

## 选择操作

| 目的 | 入口 | 写入范围 |
| --- | --- | --- |
| 导出数据、检查布局 | [加载恢复平台](#加载恢复平台) → [备份](#导出本机备份) | 只读，恢复平台在 RAM 中运行 |
| 首次刷机 / 完整安装 v10 | [加载恢复平台](#加载恢复平台)（原厂设备需短接 pin2）→ [备份](#导出本机备份) → [整片刷写](#整片刷写) | 全部 8 MiB，覆盖本机分区和用户数据 |
| 已用 v10 最终布局，更新系统 | [仅更新 rootfs](#仅更新-rootfs) | mtd4。开机时可能同步 Web 文件 |
| 恢复原系统 | [加载恢复平台](#加载恢复平台) → [使用本机备份回滚](#使用本机备份回滚) | 全部 8 MiB，恢复到备份时的状态 |

只想更新某个插件时，请使用[插件管理](../../docs/USER-GUIDE.md#管理插件)。无需整片刷写。

## 环境与连接

在仓库根目录打开 PowerShell，安装 Python 3 依赖，再进入本目录。后续命令均在 `tools/flash/` 下运行。

```powershell
python -m pip install requests pyusb pyserial paramiko
Set-Location .\tools\flash
$env:PYTHONIOENCODING = 'utf-8'
```

`pyusb` 配合本目录的 `libusb-1.0.dll` 使用。`pyserial` 用于串口回退。只有通过 SSH 触发重启时才需要 `paramiko`。工具文件可与[本目录 MD5 清单](checksums.txt)核对。

| 电脑识别到的 USB 标识 | 设备状态 |
| --- | --- |
| `19D2:0581` | Linux 正常运行，提供 RNDIS 和 ADB |
| `19D2:0256` | BootLoader 正等待电脑加载恢复平台 |
| `0D00:0721` | Web Failsafe 已启动，提供恢复用 RNDIS |

正常系统与恢复环境都使用 `10.11.11.1`。Windows 可能把它们识别为两张网卡。为当前连接的 RNDIS 网卡设置 `10.11.11.100/24`，网关留空。浏览器请绕过代理，避免将设备请求发送到外部网络。

## 加载恢复平台

恢复平台（Web Failsafe）由 BootLoader 下载到 RAM 运行，**不会改写 Flash 中的 U-Boot 或固件**。根据设备当前状态选择入口。

### 首次刷机（原厂固件 / 未启用 v10 启动窗口）

原厂 zloader 没有 v10 的 8 秒 USB 启动窗口：`--wait-only` 单独不能触发 BootLoader，`--host` 依赖已运行 v10 的 SSH，也不适用于原厂系统。首次必须通过硬件短接进入 BootROM `19D2:0256`：

1. 彻底拔掉设备 USB，等待约 2 秒，确保设备完全断电。
2. 先在 `tools/flash` 启动监听（默认等待 60 秒）：
   ```powershell
   python .\boot_to_bootloader.py --wait-only
   ```
3. 保持 XM25QU64C 的 **pin2（DO/IO1）与 GND 短接**，同时把 USB 插回设备，约 1 秒后松开短接。
4. 监听脚本应捕获 `USB\VID_19D2&PID_0256`，依次将 `openloader.bin` 和 `u-boot-diag.bin` 下载到 RAM 并跳转，随后设备以 RNDIS `0D00:0721` 出现 Web Failsafe。

也可以改用底层加载器（等价于监听脚本的下载部分）：

```powershell
python .\zx_usb_download.py -e -1 .\openloader.bin -2 .\u-boot-diag.bin
```

> [!WARNING]
> 拆机短接有损坏设备的风险；无法确认 XM25QU64C 引脚位置或操作条件时请停止。若设备枚举为 `19D2:0256` 但脚本在 `BootROM Sync` 超时，通常是未彻底断电造成的“假在线”：重新彻底拔掉 USB 等待至少 2 秒，再短接插回，不要直接重复运行脚本。

### 已运行 v10 且 SSH 可用

v10 的 zloader 在每次复位或冷启动时先提供约 8 秒 USB 启动窗口；没有电脑接管会自动进入 Linux。设备正常运行且 SSH 可用时，脚本会先监听，再请求设备重启并自动加载恢复平台：

```powershell
python .\boot_to_bootloader.py --host 10.11.11.1
```

默认使用 `admin` 和发行镜像的初始 SSH 密码；系统密码已改时请加 `--user`/`--password`，或改用下面的手动方式。

### 已运行 v10、启动窗口开启但 SSH 不可用

先运行监听，看到等待提示后再手动重新上电或插拔（默认监听超时 60 秒）：

```powershell
python .\boot_to_bootloader.py --wait-only
```

若已用 `zloader_usb_boot.py restore` 关闭了 8 秒启动窗口，则需改用上面的首次刷机短接方式。

### 确认已进入恢复平台

加载完成后，Windows 应出现 RNDIS `0D00:0721`。将对应网卡设为静态 `10.11.11.100/24`（网关留空，浏览器绕过代理），打开 [Web Failsafe](http://10.11.11.1/) 或访问[版本](http://10.11.11.1/version)与[分区表](http://10.11.11.1/get_partitions)：

- 页面应显示 **固件刷写、备份导出、闪存分区** 三个页签；`/version` 应包含 `U-Boot 2027.01 [R1869Y Web Failsafe v8]`。
- 若仍显示插件管理页面，说明设备处于正常 Linux，并非恢复平台，不要刷写。
- 若加载阶段一直停留在 `19D2:0256` 且没有恢复平台响应，先彻底拔掉 USB 等待约 2 秒后重新监听/短接；不要在恢复平台无响应时盲刷。

## 导出本机备份

首次刷机必须在写入任何数据之前完成本项。

1. 进入 **备份导出**，选择 **下载完整镜像**。将文件保存在电脑上，建议用设备标识和日期区分备份。
2. 确认完整镜像大小为 **8,388,608 字节**，再计算 SHA-256。建议重复导出一次，对比两份文件。
3. 单独备份所需配置与个人数据。保留原始镜像及校验值，避免覆盖仓库 `backup/` 下的存档。

```powershell
$backup = Read-Host '本机完整备份的文件路径'
if ((Get-Item -LiteralPath $backup).Length -ne 8388608) { throw '备份长度不符' }
Get-FileHash -LiteralPath $backup -Algorithm SHA256
```

项目记录中单独读取 `/backup?part=zloader` 曾出现挂起。需要 mtd0 时请保留完整镜像，避免单独请求该分区。

## 确认目标和文件

进入 **闪存分区**，确认已识别实际分区表。v10 最终布局的两个关键位置如下。

| 分区 | 起始偏移 | 大小 |
| --- | --- | ---: |
| mtd4 · rootfs | `0x408000` | 576 KiB |
| mtd5 · userdata | `0x498000` | 3,488 KiB |

恢复平台版本号为 **v8**，与固件版本号分开。部分选择卡片上仍显示旧布局的 640 / 3,424 KiB。优先核对 **闪存分区** 中实读的偏移和大小。如果提示未检测到分区表，页面会显示默认值，此时不要按默认值进行分区更新。

检查下载文件与[同版本校验清单](../../release/v10/checksums.txt)。例如验证 rootfs 时，可运行以下只读命令。验证整片时将文件名改为 `flash_v10_full_8MiB.bin`。

```powershell
$dir = '..\..\release\v10'
$name = 'mtd4_rootfs_clean_576k.bin'
Get-FileHash -LiteralPath (Join-Path $dir $name) -Algorithm SHA256
Select-String -LiteralPath (Join-Path $dir 'checksums.txt') -SimpleMatch $name
```

只在输出与清单的 `sha256=` 一致时继续。本目录的 Python 写入脚本会直接开始操作，不另弹出确认框。请在网页和脚本之间选一种方式，避免重复写入。

## 仅更新 rootfs

适用于分区表已符合 v10 最终布局的设备。目标文件 `mtd4_rootfs_clean_576k.bin` 应为 **589,824 字节**。旧版 640 KiB 和过渡期的 3,424 KiB userdata 布局都不能据此判断为兼容。

**网页方式。** 在 **固件刷写** 中选 **根文件系统**，选定文件并点击 **上传并校验**。检查目标、字节数及页面显示的 MD5，核对清单后再点 **确认刷写**。

**脚本方式。** [flash_rootfs_chunk.py](flash_rootfs_chunk.py) 先擦除，再写入，最后读取整个 rootfs 并与输入逐字节比较。

```powershell
python .\flash_rootfs_chunk.py ..\..\release\v10\mtd4_rootfs_clean_576k.bin
```

等待网页显示回读成功，或脚本明确输出 `ROOTFS_VERIFY_OK`。仅看到进程退出不能证明成功。若出现 `ROOTFS_VERIFY_MISMATCH`，保留供电和恢复环境，先检查镜像、分区及日志。

此操作保留 userdata 分区。启动时若内置资源版本变化，系统会覆盖同名的控制台静态文件和 `web.xil`。请先备份定制页面。其他用户配置如 `wifi.cfg` 和 Web 登录配置会保留。

## 整片刷写

> [!WARNING]
> 整片写入不可保留现有用户分区。首次刷机必须使用整片镜像；`rootfs` 仅适用于已采用 v10 最终布局的设备。当前 v10 整片已经离线校验，尚无该文件完整刷写的实机验证记录。请确认已有本机备份，并接受原有 4G 功能不可用的限制。

**网页方式。** 在 **固件刷写** 中选择 **整片镜像**，上传 `flash_v10_full_8MiB.bin`。核对目标、8,388,608 字节和 MD5，确认刷写后等待回读成功。

**脚本方式。** [flash_full.py](flash_full.py) 上传并检查长度和 MD5，再分两步擦除、写入。成功时打印 `DONE`。

```powershell
python .\flash_full.py ..\..\release\v10\flash_v10_full_8MiB.bin
```

整片包含六个分区和四个预装插件。`frpc` 是可选包，需另行安装。写入完成后不会自动返回管理控制台。

## 使用本机备份回滚

确认完整备份来自本机，大小和 SHA-256 均与导出时的记录一致。再次备份当前需要保留的内容。以下命令会覆盖全部闪存，使用的是先前导出的文件。

```powershell
$backup = Read-Host '已确认的本机原始备份路径'
python .\flash_full.py "$backup"
```

仓库中的 `backup/flash_full_8MiB.bin` 是项目原机存档，可能包含设备专属数据。不要把其他设备的存档当作本机备份。`mtd0_v10_table_orig.bin` 仅用于切换启动窗口，无法恢复原厂系统。

## 写入完成后

1. 确认写入和校验确已完成，断开 USB 和其他供电，等待约 2 秒后重新上电。
2. 进入 v10 时，等待 `19D2:0581` 枚举，按[首次连接](../../docs/USER-GUIDE.md#首次连接)检查登录、插件、分区和网络。回滚原厂后按原系统的方式检查设备。
3. 如果加载阶段一直停留在 `19D2:0256`，且没有开始擦写，可彻底断电后重新监听。刷写过程中遇到错误，先保留当前会话与日志，避免盲目重试。

### 可选操作 · 调整 USB 启动窗口

[zloader_usb_boot.py](zloader_usb_boot.py) 在恢复环境下写入整个 32 KiB mtd0。仅在已核对 v10 最终布局且已有其他可靠恢复入口时考虑关闭窗口。关闭后，软件监听方式可能无法再次接管。

- `enable` 开启窗口，写入 `mtd0_v10_table.bin`，第三个字节为 `0x58`。
- `restore` 关闭窗口，写入 `mtd0_v10_table_orig.bin`，第三个字节为 `0x5A`。

两者均使用 v10 分区表。脚本省略参数时默认执行 `restore`，请勿将无参数调用用作检测。

## 验证范围

- 当前发布的 rootfs 已有单独写入、回读一致和冷启动记录。默认 userdata 及对应的整片镜像未做同版本的完整刷写验证。可对照[项目实测记录](../../docs/TODO-后续待办事项.md)中的摘要确认版本。
- 当前恢复程序 `u-boot-diag.bin` 为 P2，117,608 字节。已记录 RAM 启动、页面、动态分区与只读备份测试。现有记录不足以确认所有写入测试使用的具体恢复程序版本。
- 当前源码的 `/flash_chunk` 重试判断包含模式、地址、长度、内容摘要与可选的 `nonce`。rootfs 脚本为每次操作生成新值。不同版本的行为请以对应源码和二进制为准。
