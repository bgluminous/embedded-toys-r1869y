# 构建 R1869Y v10 固件

[项目首页](../../README.md) · [插件开发](../../docs/XIL-PACKAGE-FORMAT.md) · [恢复平台开发](../../src/recovery/README.md) · [刷机与回滚](../flash/README.md)

本指南从仓库内的基准镜像、预编译程序和源码组装 8 MiB 整片。它保留原厂 U-Boot 和部分原厂二进制。恢复平台单独构建。**刷入 v10 后，原有 4G 功能将无法使用。**

以下命令均在仓库根目录的 Windows PowerShell 中执行。构建会直接更新 `release/` 下的同名文件。若要保留发行副本，请在单独的工作副本中执行。

## 选择构建任务

| 变更 | 需要做什么 |
| --- | --- |
| 只看网页效果 | 运行 [preview_web.py](preview_web.py)，本地打开[离线预览](../../docs/plugin-web-preview.html) |
| 修改控制台前端 | [重打网页包](#更新控制台)。写入固件时继续执行完整构建 |
| 修改插件 | 更新对应 `PLUGIN.CFG` 版本并重新打包。预装插件变更还要重新生成镜像 |
| 修改 `init_v3`、`plugin-mgr` 或 `webd` | 准备 Zig，再执行[完整构建](#完整构建) |
| 修改恢复平台 | 按[恢复平台开发指南](../../src/recovery/README.md)处理，与 Linux 镜像分开构建 |

## 构建环境

- **基础环境**需要 Python 3 和 OpenSSL。Windows 版 [SquashFS 工具](../../resources/sqfs-ng/bin/)及[基准输入](../../resources/inputs/v9_base/)已随仓库提供。脚本在 `OPENSSL` 环境变量、Git for Windows 的 `usr/bin/openssl.exe` 及 `PATH` 中查找 OpenSSL。
- **重编 C 程序**需要 Zig。`make_rootfs_v3.py` 优先使用 `ZIG` 指定的可执行文件路径，未设置时在 `PATH` 查找 `zig`。找到可用路径时会改写 `resources/prebuilt/` 中的三个程序，否则使用已有文件。留意输出中的 `ZIG not found`，以免误用旧程序。
- **重打网页包**需要 Python 的 `minify-html` 和 Node.js、Terser。未改变网页且已有匹配的 ZIP 时，读取网页资源仅需 Python 标准库。

可用以下命令查看工具位置。需要指定版本时，将 `ZIG` 或 `OPENSSL` 设为可执行文件的完整路径。

```powershell
python --version
Get-Command -Name zig,openssl -ErrorAction SilentlyContinue
Test-Path -LiteralPath .\resources\sqfs-ng\bin\gensquashfs.exe
```

## 完整构建

先完成需要的[网页打包](#更新控制台)和[可选 FRPC 编译](#可选-frpc-编译)。普通构建使用仓库内已有的 Web 资源及插件程序。

```powershell
python .\tools\build\make_rootfs_v3.py
if ($LASTEXITCODE -ne 0) { throw 'rootfs build failed' }

python .\tools\build\make_plugin_packages.py
if ($LASTEXITCODE -ne 0) { throw 'plugin build failed' }

python .\tools\build\build_v10_images.py
if ($LASTEXITCODE -ne 0) { throw 'image build failed' }
```

1. [make_rootfs_v3.py](make_rootfs_v3.py) 准备 `init_v3`、`plugin-mgr`、`webd`，把网页和同版 `web.xil` 放进只读根文件系统，再生成 `build/out/mtd4_rootfs_clean_576k.bin`。交叉编译目标为 `arm-linux-musleabi`，使用 `generic+v7a`。
2. [make_plugin_packages.py](make_plugin_packages.py) 用最新的 `resources/prebuilt/webd` 和 [Web 插件目录](../../src/plugins/web/) 组装 `web.xil`，同时打包其余插件，直接输出到 [release/packages/](../../release/packages/)。此步放在 rootfs 之后，避免把旧的 Web 服务装进 userdata。
3. [build_v10_images.py](build_v10_images.py) 读取 rootfs 和基准镜像，更新 mtd0 分区表，并调用 [make_userdata_jffs2.py](make_userdata_jffs2.py) 生成与校验预置的 JFFS2。分区、整片和校验清单都直接写入 [release/v10/](../../release/v10/)。

构建 rootfs 时会为 `/etc/shadow` 生成随机盐，因此重复构建的 rootfs 和整片摘要可能不同。脚本末尾会输出所用的系统密码，分享日志前请移除该行。

### 核对产物

```powershell
python .\tools\xil_pack.py list .\release\packages
$seed = (Get-FileHash -LiteralPath .\build\work\web.xil -Algorithm SHA256).Hash
$pkg = (Get-FileHash -LiteralPath .\release\packages\web.xil -Algorithm SHA256).Hash
if ($seed -ne $pkg) { throw 'web.xil mismatch' }
Get-FileHash -LiteralPath .\release\v10\flash_v10_full_8MiB.bin -Algorithm SHA256
```

- 对照[插件清单](../../release/packages/checksums.txt)和[固件清单](../../release/v10/checksums.txt)，逐项检查本次生成的文件。整片必须是 8,388,608 字节。`mtd0_v10_table_orig.bin` 是关闭 USB 启动窗口用的替代文件，不应再拼到整片末尾。
- 当前发行版 rootfs 的 SquashFS 文件占 564 KiB，分区为 576 KiB，余量 12 KiB。镜像尾部以 `0xff` 补齐。脚本拒绝超过分区容量的输出。
- 默认用户分区内应只有四个预装包和 `wifi.cfg` 这五项初始插件文件。`frpc.xil` 作为独立包提供。新增插件默认单独发布。
- 发布前检查分发内容和 Git 历史。原机备份、SSH 主机密钥和设备配置需要单独处理。当前 SSH 插件从自身目录装入主机密钥，核查时也要检查打包后的内容。

## 更新控制台

静态页面和后端服务分开交付。修改 [src/web/](../../src/web/) 的 HTML、CSS 或 JS 后执行以下命令。工具安装在本地构建目录，不需要全局安装 Terser。

```powershell
python -m pip install minify-html==0.18.1
npm install --prefix .\build\web-tools --ignore-scripts --no-audit --no-fund terser@5.44.1
python .\tools\build\pack_web.py --terser .\build\web-tools\node_modules\terser\bin\terser
python .\tools\build\preview_web.py
```

[pack_web.py](pack_web.py) 将 `index.html`、`style.css`、`app.js` 放在 [plugin-web.zip](../../resources/prebuilt/plugin-web.zip) 根目录。当前版本 ZIP 为 29,186 字节，解压后合计 78,985 字节。ZIP 注释保存源文件指纹。指纹或文件列表不匹配时，构建会改用未压缩的网页源码，可能导致 rootfs 超限。

- **只更新页面**时，备份设备的 `/mnt/userdata/srv/web/`，解压 ZIP 后将三个文件直接放入此目录，刷新浏览器。避免多套一层文件夹。
- **更新服务端**时，使用同版本的 `web.xil`，从插件管理页上传后重载。`webd` 默认监听 80 端口。更新服务端不会单独替换静态页。
- **随固件分发**时，系统内置资源分别放在 `/usr/share/web/` 和 `/usr/share/packages/web.xil`。[启动脚本](../../resources/overlay/etc/init.d/boot) 根据内容计算标记。`/mnt/userdata/srv/.web_seeded` 缺失或变化时，覆盖用户分区内同名网页文件和 Web 包。其他用户配置保留。

[preview_web.py](preview_web.py) 直接读取网页源码，注入模拟数据。它适合检查交互，不能替代压缩包、设备接口和实机验证。

## 可选 FRPC 编译

仅在修改 [FRPC 源码](../../src/frpc/) 时需要这一步。先准备 Zig，按[版本规则](../../docs/XIL-PACKAGE-FORMAT.md#版本与发布)更新插件版本。完成后再运行打包脚本。

```powershell
$zigPath = $env:ZIG
if (-not $zigPath) { $zigPath = (Get-Command zig -ErrorAction Stop).Source }
& $zigPath cc -target arm-linux-musleabi -mcpu=generic+v7a -Os -static -s -pthread `
  -o .\resources\prebuilt\frpc .\src\frpc\frpc.c .\src\frpc\frpc_crypto.c .\src\frpc\frpc_yamux.c
if ($LASTEXITCODE -ne 0) { throw 'FRPC build failed' }
Copy-Item -LiteralPath .\resources\prebuilt\frpc -Destination .\src\plugins\frpc\frpc -Force
```

用 `Get-FileHash -LiteralPath .\src\plugins\frpc\frpc -Algorithm SHA256` 计算新程序的摘要，将其填入 `src/plugins/frpc/PLUGIN.CFG` 的 `sha256=frpc:…`。只发布独立插件时，运行 `python .\tools\build\make_plugin_packages.py` 即可。脚本会同时刷新五个包和清单。FRPC 不在 `make_userdata_jffs2.py` 的默认 `PLUGIN_IDS` 中。

## 分区布局

v10 最终布局使用 32 KiB 擦除块，六个分区连续占满 256 块。表中的偏移以闪存起点为基准。

| 分区 | 起始偏移 | KiB / 块数 | 内容 |
| --- | --- | ---: | --- |
| mtd0 | 0x000000 | 32 / 1 | zloader 与分区表 |
| mtd1 | 0x008000 | 32 / 1 | nvrofs，只读 SquashFS |
| mtd2 | 0x010000 | 160 / 5 | 原厂 U-Boot |
| mtd3 | 0x038000 | 3,904 / 122 | imagefs，合并后的 JFFS2 |
| mtd4 | 0x408000 | 576 / 18 | rootfs，只读 SquashFS |
| mtd5 | 0x498000 | 3,488 / 109 | userdata，可写 JFFS2 |

mtd0 的 `0x58` 与 `0x5A` 变体使用相同的分区布局。v10 最终版把原有的 64 KiB 间隙并入 userdata。按项目记录，mtd3 的 imagefs 占用约 98.9%，仅剩约 1.3 个擦除块，继续缩小会挤占 JFFS2 垃圾回收空间。旧布局及分区调整记录见[启动链笔记](../../docs/NOTES-启动链踩坑记录.md)。

根文件系统必须预建 `/mnt/nvrofs`、`/mnt/imagefs`、`/mnt/userdata` 挂载点，保留 `/etc_rw`、`/var`、`/cache` 指向用户分区的符号链接。内核初始化依赖可写的 `/etc_rw/psnv`。

## 工程索引

| 位置 | 用途 |
| --- | --- |
| [src/](../../src/) | 启动程序、插件管理器、Web 服务、Wi-Fi、ADB 适配和解压代码 |
| [src/plugins/](../../src/plugins/) | 各插件的入口、清单、依赖和自带页面 |
| [src/recovery/](../../src/recovery/) | 恢复平台改动快照，独立于 Linux 镜像 |
| [resources/inputs/v9_base/](../../resources/inputs/v9_base/) | 两个 zloader 基准、mtd1、mtd2、mtd3 |
| [resources/vendor/](../../resources/vendor/) | 原厂程序、固件和库 |
| [resources/prebuilt/](../../resources/prebuilt/) | 预编译程序和匹配网页源码的 ZIP |
| [resources/overlay/](../../resources/overlay/) | 系统配置、启动脚本、RNDIS 和 DHCP 设置 |
| [tools/flash/](../flash/) | USB 加载器、恢复程序及设备操作脚本 |
| `build/work/`、`build/out/` | 构建时生成的中间文件，Git 忽略 |
| [release/](../../release/) | 分区、整片、插件包与校验清单 |

[资源布局报告](../../docs/resource-layout-report.html)、[插件实测报告](../../docs/v10-plugin-report.html)和[原厂 U-Boot 分析](../../docs/stock-uboot-reverse-report.html)可下载后离线查看。报告保留当时的布局与版本，判断当前发行文件请查对应清单。
