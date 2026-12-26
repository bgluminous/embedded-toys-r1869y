> [!CAUTION]
> **刷入本固件后，R1869Y 原有的 4G 功能将无法使用。**
> 如果你仍需通过 SIM 卡使用 4G 上网，请勿刷入。

# ![R1869Y v10 · ZX297520V3 · 8 MiB SPI NOR · Linux](docs/assets/r1869y.svg)

<p align="center">
  <a href="#固件下载"><strong>固件下载</strong></a>&thinsp;·&thinsp;<a href="#首次刷机"><strong>首次刷机</strong></a>&thinsp;·&thinsp;<a href="#插件下载"><strong>插件下载</strong></a>&thinsp;·&thinsp;<a href="#快速上手"><strong>快速上手</strong></a>&thinsp;·&thinsp;<a href="#项目文档"><strong>文档</strong></a>
</p>

**R1869Y 随身 WiFi 的轻量级 Linux 固件。** 用 USB 连接电脑，即可在浏览器中配置 Wi-Fi、管理插件、查看资源占用和实时日志。系统无法启动时，可通过独立的 Web Failsafe 备份和恢复闪存。

<p align="center">
  <a href="#flash-prompt"><img src="docs/assets/agent-flash.svg" width="50%" alt="AI 刷机引导 · 查看提示词"></a><a href="#plugin-prompt"><img src="docs/assets/agent-plugin.svg" width="50%" alt="AI 插件开发 · 查看提示词"></a>
</p>

<p align="center">
  <a href="#console-manage"><strong>插件管理</strong></a>　·　
  <a href="#console-monitor"><strong>系统监控</strong></a>　·　
  <a href="#console-files"><strong>文件管理</strong></a>
</p>

<details name="console-view" open>
<summary><strong>插件管理</strong> · 运行状态、自动启动与实时日志</summary>

<a name="console-manage"></a>
![插件管理界面，显示插件列表、启用状态、资源趋势和实时日志](docs/assets/console.png)

</details>

<details name="console-view">
<summary><strong>系统监控</strong> · 资源趋势、内存明细与闪存分区</summary>

<a name="console-monitor"></a>
![系统监控界面，显示 CPU 和内存曲线、插件内存用量及六个闪存分区](docs/assets/console-monitor.png)

</details>

<details name="console-view">
<summary><strong>文件管理</strong> · 目录占用、文件上传与下载</summary>

<a name="console-files"></a>
![文件管理界面，显示用户存储、当前目录占用、插件包和配置文件](docs/assets/console-files.png)

</details>

[查看图集](docs/console.html) · [离线体验控制台](docs/plugin-web-preview.html) · 下载仓库后用浏览器打开。截图使用模拟数据，包含可选的 FRPC 插件和示例文件。

## 固件下载

**仅适用于搭载 XM25QU64C 8 MiB SPI NOR 的 R1869Y，不支持 4G 联网。** 首次从原厂或其他系统刷入 v10 必须使用**整片镜像**，并按[首次刷机](#首次刷机)操作；`rootfs` 仅用于已采用 v10 最终分区布局的设备更新。写入前先导出并保存**这台设备自己的**整片备份。整片刷写会覆盖分区表、配置和所有用户数据。

| v10 | 大小 | 适用场景 |
| --- | ---: | --- |
| [整片](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/v10/flash_v10_full_8MiB.bin) | 8&nbsp;MiB | 写入全部六个分区，预装四个插件 |
| [rootfs](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/v10/mtd4_rootfs_clean_576k.bin) | 576&nbsp;KiB | 已用 v10 最终布局，仅更新系统和控制台，保留用户分区 |

**验证进度**　rootfs 已在实机上单独刷写、回读并冷启动验证。整片镜像已通过离线校验，尚未完成实机整片刷写验证。

<details>
<summary>高级下载 · 其他分区与启动窗口</summary>

以下文件适用于 [v10 分区布局](tools/build/README.md#分区布局)。两份 mtd0 都保留 v10 分区表，区别是是否开启 USB 启动窗口。

| 下载 | KiB | 写入内容 |
| --- | ---: | --- |
| [zloader](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/v10/mtd0_v10_table.bin) | 32 | mtd0 · 开启约 8 秒的 USB 启动窗口 |
| [无窗口](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/v10/mtd0_v10_table_orig.bin) | 32 | mtd0 · 关闭窗口，替代默认 zloader |
| [nvrofs](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/v10/mtd1_nvrofs_squashfs_32k.bin) | 32 | mtd1 · 只读 NV 基线 |
| [U-Boot](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/v10/mtd2_uboot_stock_160k.bin) | 160 | mtd2 · 原厂引导程序 |
| [imagefs](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/v10/mtd3_imagefs_merged_3904k.bin) | 3,904 | mtd3 · 内核及配套固件 |
| [userdata](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/v10/mtd5_userdata_default_3488k.bin) | 3,488 | mtd5 · 默认用户分区，写入会覆盖现有数据 |

</details>

[固件 SHA-256](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/v10/checksums.txt) · [固件目录](release/v10/) · [刷机与回滚](tools/flash/README.md)

## 首次刷机

适用于原厂固件或尚未采用 v10 最终分区布局的设备。首次刷机必须写入**整片镜像** `flash_v10_full_8MiB.bin`（覆盖全部 8 MiB 闪存和所有用户数据，且原有 4G 功能不可用）；不要用 `rootfs` 镜像做首次刷机。完整说明见[刷机与回滚](tools/flash/README.md)。

> [!WARNING]
> 原厂 zloader 没有 v10 的 8 秒 USB 启动窗口：`boot_to_bootloader.py --host` 依赖已运行 v10 的 SSH，单独运行 `boot_to_bootloader.py --wait-only` 也不会让原厂设备进入 BootLoader。首次必须通过硬件短接触发 BootROM `19D2:0256`：拆机短接 XM25QU64C 的 **pin2（DO/IO1）与 GND**。无法确认引脚或操作条件时请停止操作。

<details>
<summary><img src="docs/assets/ai-agent.svg" alt="AI Agent" width="100" height="30" align="absmiddle">　<strong>刷机引导</strong> · 展开复制提示词</summary>

<a name="flash-prompt"></a>
在项目根目录启动 Agent，复制下面的完整代码块。也可以直接告诉它「请按 README 里的刷机提示词，一步步带我刷机」。

```plaintext
请用中文引导我给 R1869Y 刷入 v10 固件。
GitHub 项目 bgluminous/embedded-toys-r1869y
先读本地同一版本的 AGENTS.md、README.md 和
tools/flash/README.md。若无法读取，
请让我提供文档，不要猜测命令或引脚。

每次只给一步，说明操作和成功标志。
等我反馈再继续，不要索取密码或备份文件。
切换 USB 模式、RAM 实测或更改设备状态前，
先说明影响，用 question 逐次取得明确确认。

1. 先说明刷入后原有 4G 功能将无法使用，
   整片刷写会清空所有数据。确认我接受后，
   核对电脑系统、设备型号、闪存和当前固件。
   如果仍需 4G 或硬件不符，请停止。

2. 按设备状态引导我准备环境、加载恢复平台
   并配置 USB 网卡。拆机前先说明风险，
   无法确认引脚就停止。核对 USB 标识和
   /version，确认已进入 Web Failsafe v8。

3. 将本机整片备份保存到电脑，核对大小为
   8,388,608 字节，记录路径和 SHA-256。
   不可用仓库里的备份代替本机备份。

4. 首次刷入只能选整片镜像。仅更新系统时，
   必须先确认实读分区表符合 v10 最终布局，
   才能选 rootfs。按同版本的校验清单
   release/v10/checksums.txt
   核对镜像大小和 SHA-256。检查失败就停止。

5. 写入前列出设备、镜像、覆盖范围、
   校验结果和备份路径。等我明确确认后，
   再指导我选一种方式刷写，不要替我擦写。
   全程保持供电和 USB 连接。出错保留现场，
   不要自动重试或回滚。

6. 写入和校验成功后，引导我冷启动、
   登录控制台、修改默认密码并检查插件和网络。
   最后说明如何用本机备份回滚。

现在请从第 1 步开始。
```

</details>

1. **准备电脑环境。** Windows 安装 Python 3，在仓库根目录安装依赖后进入 `tools/flash`（后续命令均在此目录执行）：
   ```powershell
   python -m pip install requests pyusb pyserial paramiko
   Set-Location .\tools\flash
   $env:PYTHONIOENCODING = 'utf-8'
   ```
2. **短接进入 BootLoader 并加载恢复平台。** 彻底拔掉设备 USB，等待约 2 秒。先在电脑启动 USB 监听：
   ```powershell
   python .\boot_to_bootloader.py --wait-only
   ```
   在保持 XM25QU64C **pin2（DO/IO1）与 GND 短接**的状态下把 USB 插回设备，约 1 秒后松开短接。脚本会捕获 `19D2:0256`，把 `openloader.bin` 和 `u-boot-diag.bin` 加载到 RAM（不写 Flash），随后启动 Web Failsafe。恢复平台的 USB 为 RNDIS `0D00:0721`，把电脑上对应 RNDIS 网卡设为 `10.11.11.100/24`（网关留空，浏览器绕过代理），打开 [http://10.11.11.1/](http://10.11.11.1/) 或访问 `/version`，确认显示 **Web Failsafe v8** 及“固件刷写 / 备份导出 / 闪存分区”页签。若看到插件管理页面，说明设备仍在正常 Linux，**不要刷写**。
   - 若设备显示 `19D2:0256` 但脚本在 `BootROM Sync` 超时，通常是设备未彻底断电导致的“假在线”：重新彻底拔掉 USB 等待至少 2 秒，再重复监听与短接插回。
3. **导出并校验本机整片备份（必须先做）。** 在 Web Failsafe 打开 **备份导出** → **下载完整镜像**，保存为**本机**原始备份（8,388,608 字节），计算并记录 SHA-256；建议导出两次对比。不要用仓库 `backup/` 中原机存档代替本机备份，也不要覆盖它：
   ```powershell
   $backup = Read-Host '本机整片备份路径'
   if ((Get-Item -LiteralPath $backup).Length -ne 8388608) { throw '备份长度不符' }
   Get-FileHash -LiteralPath $backup -Algorithm SHA256
   ```
   可在 **闪存分区** 页确认实读分区表；在写入前不要做其他分区操作。
4. **核对整片镜像并刷写。** 确认 `release/v10/flash_v10_full_8MiB.bin` 为 8,388,608 字节，SHA-256 与 `release/v10/checksums.txt` 一致。然后在 Web Failsafe 打开 **固件刷写** → **整片镜像**，选择该文件上传并确认；或使用脚本上传、擦除、写入并等待打印 `DONE`：
   ```powershell
   python .\flash_full.py ..\..\release\v10\flash_v10_full_8MiB.bin
   ```
   刷写过程中保持 USB 与供电，不要拔线或断电。
5. **冷启动并首次连接。** 等待页面显示“刷写与回读校验成功”或脚本输出 `DONE` 后，彻底拔掉 USB 等待约 2 秒再插回。设备会先停留在 `19D2:0256` 约 8 秒（无电脑接管时自动继续），随后枚举为 `19D2:0581` 并启动 v10。按下方[快速上手](#快速上手)连接 [http://10.11.11.1/](http://10.11.11.1/)，用初始密码 `r1869y` 登录并立即修改密码。整片刷入后 zloader 已开启 USB 启动窗口，后续更新可改用 `boot_to_bootloader.py --host 10.11.11.1`（SSH 可用时）或 `--wait-only` 配合重新上电进入恢复平台。
6. **回滚原厂。** 重新按第 2 步进入恢复平台，确认使用的是第 3 步导出的**本机** 8 MiB 原始备份，再在 **固件刷写 → 整片镜像** 写回，或执行 `python .\flash_full.py "<本机备份路径>"`。

## 插件下载

在 **插件管理** 中上传 `.xil` 或拖入列表即可安装。更新运行中的插件后，点击 **重载** 应用新版本。

| 插件包 | KiB | 用途 |
| --- | ---: | --- |
| [wifi.xil](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/packages/wifi.xil)&nbsp;v6 | 481.3 | 连接 2.4 GHz Wi-Fi，支持固定 MAC、局域网访问、DHCP 和静态 IPv4 |
| [web.xil](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/packages/web.xil)&nbsp;v10 | 52.0 | Web 管理服务与设备 API |
| [adb.xil](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/packages/adb.xil)&nbsp;v2 | 50.8 | USB 调试与命令行 |
| [ssh.xil](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/packages/ssh.xil)&nbsp;v1 | 235.0 | Dropbear 远程终端 |
| [frpc.xil](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/packages/frpc.xil)&nbsp;v1 | 71.2 | 可选的 TCP 反向代理，需单独安装 |

整片镜像预装 `wifi`、`web`、`adb` 和 `ssh`。Wi-Fi 仅支持连接现有网络（STA）。网页静态资源与 `web.xil` 分开更新，详见[控制台更新说明](tools/build/README.md#更新控制台)。

[插件 SHA-256](https://raw.githubusercontent.com/bgluminous/embedded-toys-r1869y/main/release/packages/checksums.txt) · [插件目录](release/packages/) · [安装与配置](docs/USER-GUIDE.md#管理插件)

> 下载直链指向 GitHub 的 `main` 分支。请用同一版本的清单核对文件大小和 SHA-256。使用本地副本时，清单就在各下载目录中。

<details>
<summary><img src="docs/assets/ai-agent.svg" alt="AI Agent" width="100" height="30" align="absmiddle">　<strong>插件开发</strong> · 展开复制提示词</summary>

<a name="plugin-prompt"></a>
在项目根目录启动 Agent，复制下面的完整代码块。可以在末尾补充需求，例如「每分钟采集一次可用内存，在控制台显示最近 10 条记录，重启后清空」。

```plaintext
请用中文协助我为 R1869Y v10 开发 .xil 插件。
GitHub 项目 bgluminous/embedded-toys-r1869y
先读 AGENTS.md、docs/XIL-PACKAGE-FORMAT.md
和 tools/build/README.md，再从 src/plugins/
中选一个功能相近的插件作为参考。

如果我还没描述需求，先问我想解决什么问题、
怎样算完成。已有信息不用重复问。

1. 确认是新建还是修改插件，明确插件 ID、
   启动方式、配置项和是否需要控制台界面。
   只追问影响实现的细节，随后简述方案并动手。

2. 在 src/plugins/<id>/ 下实现插件。
   保持 ID、目录名和包名一致，准备 PLUGIN.CFG
   和前台运行的入口脚本。更新已有插件时，
   保留用户配置，递增版本并更新相关文件摘要。

3. 复用设备现有工具，减少内存占用和轮询。
   编译原生程序时沿用项目的 ARM 工具链。
   按需提供 default.cfg、ui.html、panel.js。
   有配置时读取 $PLUGIN_CFG。临时文件放在
   $PLUGIN_CACHE，缓存上限为 128 KiB。

4. 用 tools/xil_pack.py 执行 pack，
   在 build/ 下生成 <id>.xil，再执行
   verify 和 inspect，检查清单和文件。
   包内最多 64 个文件，包大小和解压后的负载
   各不超过 2 MiB。不要覆盖 release/ 的产物。

5. 在电脑上测试正常流程、缺失配置和异常输入。
   交付源码、包路径、版本、大小和 SHA-256，
   说明安装、配置、重载、查看日志和回退方法。
   列明已验证的结果和仍需实机确认的项目。

默认只做本地开发和离线验证。RAM 实测、安装、
热更新、重启等设备操作前，先说明每一步的影响，
用 question 逐次取得我的明确确认。不要推送。
```

</details>

## 快速上手

适用于已经完成首次刷机、正在运行 v10 的设备。

1. **连接设备。** 用可传输数据的 USB 线连接电脑，等待约 8 秒的 USB 启动窗口结束并进入 v10，系统会枚举 RNDIS 与 ADB。
2. **配置 USB 网卡。** 将 RNDIS 网卡设为 `10.11.11.100/24`（掩码 `255.255.255.0`），网关留空。设备地址为 `10.11.11.1`。
3. **登录控制台。** 打开 [http://10.11.11.1/](http://10.11.11.1/)，初始管理密码为 `r1869y`（仍为默认值时登录页会自动填入）。登录后先点右上角的锁形按钮修改密码。

控制台使用 HTTP，ADB 提供 root 终端。请在可信的 USB 网络中管理设备，避免将管理端口暴露到公网。

## 项目文档

| 指南 | 可以查到 |
| --- | --- |
| [控制台](docs/USER-GUIDE.md) | 连接设备、配网、文件管理、监控和故障排查 |
| [刷机](tools/flash/README.md) | 加载恢复平台、导出备份、选择镜像和回滚 |
| [构建](tools/build/README.md) | 工程结构、固件打包、网页更新和闪存分区 |
| [插件](docs/XIL-PACKAGE-FORMAT.md) | 插件开发、XIL 格式、命令行和面板扩展 |
| [恢复端](src/recovery/README.md) | Web Failsafe 源码、页面压缩、重建与验证 |

调试启动过程可查阅[启动链记录](docs/NOTES-启动链踩坑记录.md)。历史报告中的版本和分区参数以记录当时为准。
