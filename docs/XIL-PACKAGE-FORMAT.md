# R1869Y 插件开发与 XIL 包格式

[项目首页](../README.md) · [安装与配置](USER-GUIDE.md#管理插件) · [固件构建](../tools/build/README.md) · [打包工具源码](../tools/xil_pack.py)

R1869Y 的 `.xil` 是带清单的单文件插件包。设备检查文件头的 `XIL1869Y` 标识和清单中的 `system=R1869Y`。同扩展名的其他格式不能直接安装。

## 从现有插件开始

在仓库根目录用 Python 3 打包 [Wi-Fi 插件](../src/plugins/wifi/)。以下例子在 `build/` 下生成测试包，不会替换 `release/` 中的文件。

```powershell
New-Item -ItemType Directory -Path .\build -Force | Out-Null
python .\tools\xil_pack.py pack .\src\plugins\wifi -o .\build\wifi.xil
python .\tools\xil_pack.py verify .\build\wifi.xil
python .\tools\xil_pack.py inspect .\build\wifi.xil
python .\tools\xil_pack.py unpack .\build\wifi.xil .\build\wifi-unpacked
python .\tools\xil_pack.py list .\release\packages
```

`verify` 检查文件头、清单、整体负载和各文件。`inspect` 列出元信息及文件表。解包时选择空目录。`list` 接受目录参数，适合检查一批插件。

新插件的最小源目录可只含 `PLUGIN.CFG` 和一个可执行的 `run.sh`。目录名、ID 与文件名保持一致，例如 `example/`、`example`、`example.xil`。下面是一份源清单示例。

```ini
name=example
version=1
entry=run.sh
autostart=0
```

入口应保持前台运行，使用 `$PLUGIN_DIR` 或脚本自身的目录定位资源。可以参考 [Wi-Fi 的启动脚本](../src/plugins/wifi/run.sh)。带配置的插件可加入 `cfg=1` 和 `cfg_default=default.cfg`，并将模板放入包中。

### 版本与发布

- 改动程序、脚本、依赖、默认配置、清单或界面时，在同一次变更中递增 `src/plugins/<id>/PLUGIN.CFG` 的 `version`。建议使用递增整数。只有内容完全不变的重新打包才沿用版本。
- 若源清单含 `sha256=文件名:摘要`，修改文件后需要同步更新对应摘要。打包工具会拒绝文件缺失或摘要不符的清单。可用 `(Get-FileHash -Algorithm SHA256 -LiteralPath <文件>).Hash.ToLowerInvariant()` 取得小写摘要。
- 新插件默认独立发布。默认 userdata 只含 `wifi`、`web`、`ssh`、`adb` 和 `wifi.cfg`。`frpc` 是独立可选包。改动预装插件时按[完整构建](../tools/build/README.md#完整构建)刷新打包结果、镜像和校验清单。
- [批量打包脚本](../tools/build/make_plugin_packages.py) 列出了当前五个包，新增目录不会自动加入。`web` 使用额外组装步骤，会把 `resources/prebuilt/webd` 放进包内，直接打包 `src/plugins/web/` 会漏掉服务程序。

## 运行与更新

### 文件位置

- `/mnt/userdata/plugins/` 是唯一的插件源目录，保存安装包和可选的同名 `.cfg` 配置文件。
- `$PLUGIN_DIR` 指向 `/tmp/plugins/<id>/` 中的当前内存副本，设备重启后清空。
- `$PLUGIN_CFG` 指向当前运行配置的快照。无配置时变量可能不存在。
- `$PLUGIN_CFG_DISK` 指向对应的本地配置文件，供管理和更新使用。
- `$PLUGIN_CACHE` 指向 `/mnt/userdata/cache/<id>/`，单插件 128 KiB。
- `/tmp/log/plugin-<id>.log` 记录标准输出和错误日志，设备重启后清空。

`PLUGIN_TMPDIR`、`TMPDIR`、`TMP`、`TEMP` 也指向独立缓存目录。管理器约每秒检查一次用量，超额时按修改时间清理最旧的普通文件，卸载时清除该目录。128 KiB 是缓存配额。运行内存另行统计，重启后不保留。旧版 U 盘插件源与 `PLUGIN_DATA` 环境变量已停用。

### 生效时机

1. 管理器校验包、必要时用 [puff](../src/puff.c) 解压，然后将文件放入内存。设备最多管理 16 个插件。同一 ID 有多个候选包时优先选择版本较高者，再比较修改时间。
2. 首次加载 `cfg=1` 的插件且没有同名配置时，管理器优先复制 `cfg_default`。没有模板则只写注释头。插件必须能处理尚未配置的情况。运行时读取 `$PLUGIN_CFG`，避免热更新意外改变正在使用的配置。
3. Web 上传包或保存配置会更新磁盘。若已有加载版本，`has_update` 标明尚未生效的变更。`restart` 重启内存版本，`reload` 重新读包和配置。新版本试运行期间会保留可回退的旧副本。
4. 有旧版本或声明健康端口时，管理器会做约 5 秒的试运行检查。启动退出或端口检查失败时，在有旧副本的情况下回退，记录失败版本，避免重复尝试。
5. 自动启动设置保存在 `/mnt/userdata/srv/plugin-mgr.state`，`id=enabled:autostart` 优先于包内默认值，兼容旧格式 `id=enabled`。开启自动启动会同时启用并启动。禁用会停止进程并关闭自动启动。单独关闭自动启动不打断当前进程。

### 设备命令

以下命令在设备终端运行。前四条用于查询或检查，后两条用于已复制新包后的扫描和重载。重载 Wi-Fi 会中断原有无线连接。

```sh
plugin-mgr ctl list
plugin-mgr ctl status wifi
plugin-mgr ctl log wifi 4096
plugin-mgr pkg verify /mnt/userdata/plugins/wifi.xil

plugin-mgr ctl scan
plugin-mgr ctl reload wifi
```

更多命令可在 [plugin-mgr.c](../src/plugin-mgr.c) 中查阅。`ctl install <包路径>` 执行安装，`ctl autostart <id> 0` 取消自动启动，`ctl uninstall <id>` 会一并删除同名配置。`pkg unpack <包路径> <目录>` 可供离线检查。

## 扩展控制台

[Wi-Fi](../src/plugins/wifi/) 和 [FRPC](../src/plugins/frpc/) 都带有各自的设置界面和状态扩展。将插件特有的逻辑留在包内，控制台只提供通用接口。

### 设置界面

- **文本配置**适用于只声明 `cfg=1` 的插件。控制台通过 `GET /api/config?id=<id>` 读取配置，以原始文本请求体 POST 到同一地址保存，最大 8 KiB。配置保存后按需触发 `reload`。
- **自定义页面**需要在包根目录放置 `ui.html`，并由运行中的插件通过 `/tmp/run/plugin-<id>.sock` 提供 HTTP 服务。`webd` 把 `/api/plugin/<id>/…` 转发给该套接字。控制台加载页面并在内嵌框架中显示。
- **上传与更新**使用 `POST /api/upload`，请求体是完整包。管理器校验成功后替换磁盘文件。返回 `pending=true` 时，检查 `loaded_version` 并提示用户重载。通用接口见[Web 接口说明](USER-GUIDE.md#web-接口)。

### 面板扩展

将 `panel.js` 放在包根目录。运行中的插件由 `GET /api/panel/<id>.js` 加载，脚本最大 64 KiB。控制台传入 `api` 对象。下面的扩展给插件工具栏增加一个可点击的设置入口，适用于已提供设置界面的插件。

```js
const button = document.createElement('button')
button.type = 'button'
button.textContent = api.id
button.addEventListener('click', () => api.openSettings())
api.mount('plugins-bar', button)
```

| 接口 | 行为 |
| --- | --- |
| `api.id`、`api.slots` | 当前插件 ID 和可用槽位 |
| `api.url(path)` | 生成插件自己的 HTTP 代理路径 |
| `api.mount(target, node, options)` | 在槽位、DOM 节点或 CSS 选择器处挂载内容 |
| `api.style(css)` | 注入扩展样式，建议限制到插件自己的类名 |
| `api.on(event, fn)` | 订阅 `plugins`、`view`、`connection` 或 `system`，返回取消订阅函数 |
| `api.openSettings(id)` | 打开设置，省略 ID 时使用当前插件 |
| `api.toast(message, bad)` | 显示短提示，第二个参数为真时显示错误 |
| `api.onCleanup(fn)` | 在卸载扩展时清理计时器或其他外部资源 |

命名槽位有 `header-left`、`header-right`、`plugins-bar`、`files-bar`、`page-top`、`page-bottom` 和 `footer`。默认挂载方式为 `append`，也支持 `prepend`、`before`、`after`、`replace`。传入字符串时按 HTML 解析，动态文本建议像示例一样用 `textContent`。

插件停止、重载或卸载时，控制台移除已登记的节点、样式与事件订阅。脚本也可以返回清理函数。实现参见 [makePluginApi](../src/web/app.js) 和 [Wi-Fi 状态扩展](../src/plugins/wifi/panel.js)。

## XIL1869Y v1 格式

文件依次为 **128 字节文件头 → UTF-8 清单 → 文件负载**。这里的格式版本固定为 1，和每次插件发布递增的 `version` 是两个字段。包总长、解压后负载各自不得超过 2 MiB。

### 文件头

多字节整数使用小端字节序。偏移和长度的单位均为字节。

| 偏移 | 长度 | 字段及约束 |
| ---: | ---: | --- |
| 0 | 8 | `magic`　ASCII `XIL1869Y` |
| 8 | 2 | `version`　固定 1 |
| 10 | 2 | `header_size`　固定 128 |
| 12 | 4 | `manifest_size`　1–16,384 |
| 16 | 4 | `file_count`　1–64，等于清单中的文件行数 |
| 20 | 4 | `flags`　bit 0 表示 raw DEFLATE，其他位为 0 |
| 24 | 8 | `payload_offset`　`128 + manifest_size` |
| 32 | 8 | `payload_size`　所有文件的未压缩长度之和 |
| 40 | 32 | `manifest_sha256`　清单原始字节的 SHA-256 |
| 72 | 32 | `payload_sha256`　未压缩负载的 SHA-256 |
| 104 | 8 | `stored_payload_size`　未压缩时为 0，压缩时为实际存储长度 |
| 112 | 16 | `reserved`　全部为 0 |

`flags=0` 时文件长度为 `payload_offset + payload_size`。压缩时文件长度为 `payload_offset + stored_payload_size`。压缩流不带 zlib 或 gzip 头，解压必须消耗整个流并得到恰好 `payload_size` 字节。打包器默认尝试压缩，仅在体积减小时使用压缩结果。`--no-compress` 可强制原样存储。

### 清单

UTF-8 文本按 LF 分行，每行一个 `key=value`。空行和以 `#` 或 `;` 开头的注释行会被忽略。`file` 行顺序也是解压后的文件拼接顺序。

| 键 | 必填 | 值 |
| --- | --- | --- |
| `format` | 是 | 固定 `1` |
| `system` | 是 | 固定 `R1869Y` |
| `id` | 是 | 匹配 `[A-Za-z0-9_-]{1,20}`，项目发布使用小写 |
| `name` | 否 | 最多 23 字节，默认为 ID |
| `version` | 否 | 最多 31 字节，缺省为 `0`。发布时明确填写 |
| `entry` | 是 | 包内可执行文件的相对路径，必须在文件表中 |
| `autostart` | 否 | 默认开启。`0`、`false`、`no` 或 `off` 表示关闭 |
| `health_port` | 否 | TCP 端口 1–65535。缺省或 0 仅检查进程 |
| `cfg` | 否 | 默认 0，值为 1 时使用同名外部配置 |
| `cfg_default` | 否 | 需要 `cfg=1`。包内模板必须出现在文件表中，最大 128 KiB |
| `file` | 是 | 每个文件一行，值为 `路径,权限,长度,SHA-256` |

路径为相对 POSIX 路径，最多 63 字节和四级。禁止空路径段、`.`、`..`、反斜杠、逗号、控制字符、符号链接和根目录的 `PLUGIN.CFG`。文件名按不区分大小写的方式检查重复。入口权限为 `0755`，其他文件允许 `0644` 或 `0755`。Windows 打包器统一使用 `0755`。

单文件摘要采用 64 位小写十六进制文本。文件头内两项摘要各占 32 个原始字节。包的完整性校验不能确认发布者身份，安装前仍需核对来源。
