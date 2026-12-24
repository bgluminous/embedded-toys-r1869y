# R1869Y stock U-Boot（mtd2）逆向分析产物

分析对象：`backup/mtd2_uboot.bin`（= `firmware/v10/mtd2_uboot_stock_160k.bin`），只读离线分析，未改设备 Flash。

## 产物

- `stock_uboot_decompressed.bin`：mtd2 解压后的真正 stock U-Boot，235,340 B，MD5 `58547e5668b621f068e4e7b2ac3decfa`，SHA-256 `181febf2585bfcc71fa0db8af92814ba25b9fe2c27e7c7c1c054ff218dc076d4`（旧临时文件 `uboot_gz_payload.bin` 内容完全一致）。
- 详细报告：`docs/stock-uboot-reverse-report.html`（单文件离线 HTML，无外链）。

## 关键结论

1. mtd2 容器：`0x000–0x17F` 为 `sImageHeader`（RSA-1024 E/N + HashY，384 B）；`0x180` 为 U-Boot Legacy Header（magic `0x27051956`，size `0x24540`=148,800，load=ep=`0x21EF0000`，hcrc/dcrc 均校验通过）；`0x1C0–0x246FF` 为 11,992 B gzip 自解压 stub + 136,764 B gzip（解压为 235,340 B）；尾部 `0x24700–0x27FFF` 14,592 B 为 0xFF。
2. 解压后 U-Boot 版本 `U-Boot 2011.09 (Jun 30 2023 - 16:05:34) for ZXIC`，GCC 4.9.4 Buildroot 2015.08.1，板级源码 `board/zte/zx297520v3/zx297520v3_ufi_mini.c`，链接/运行基址 `0x21DF0000`，BSS 结束 `0x21E3004C`。
3. 启动流程：`board_init_r()` → `sys_entry()` → `uboot_init_func()`（含 `efuse_init`/`boot_reason_init`）→ `boot_entry()`；正常分支加载 imagefs 的 `cpuap` LZMA 分段并设置 `bootcmd=" bootm 0x..."`；若 imagefs `/fotaflag` 为 `FOTA-RECOVERY` 则 `POWER_ON_FOTA` 分支加载 `recovery` 镜像（AP/Linux 格式，不是裸机 P2）。`main_loop()` 的 `abortboot()` 被注释，`bootdelay=0`，正常自动启动。
4. zloader 对 mtd2 强制验签：读取 `uboot` 分区，校验 legacy header，按 `ih_load`/`ih_ep` 装载，然后 `secure_verify()`：
   - 先算前缀前 0x100 字节（RSA E+N）的 MD5；仅当 `(EFUSE_BYPASS&1)==0`、`(secure_flag&0xFF)==0xFF` 且 `puk_hash[0..3]` 至少一个非 0 时使用 `0x121B040+4` 的 eFuse puk_hash；否则使用 zloader 内置常量 `9b711b7155b5c21d01074c2ca25f9bcf`（即 stock E+N MD5 `711b719b1dc2b5552c4c0701cf9b5fa2` 的字内反转）。两种路径都要求公钥哈希匹配。
   - 再用 RSA-1024 校验 `uiHashY` 与已装载镜像（`ih_load-0x40` 起 `ih_size+0x40` 字节）的 MD5；失败打印 `Secure verify fail!` 并拒绝加载。
   - 因此直接替换或修改 mtd2（P2 封装、修改 stock U-Boot）都会被 zloader 拒绝；mtd0 里 zloader 头也带 RSA 字段，BootROM 是否强制校验 zloader 本体仍需确认。

## 复现

```python
import zlib, hashlib
u = open(r'backup/mtd2_uboot.bin', 'rb').read()
payload = u[0x1c0:0x1c0+0x24540]
gz = payload[payload.find(b'\x1f\x8b\x08'):]
out = zlib.decompress(gz, 16 + zlib.MAX_WBITS)
assert len(out) == 235340
assert hashlib.md5(out).hexdigest() == '58547e5668b621f068e4e7b2ac3decfa'
```

（gzip 流从 mtd2 文件偏移 0x3098 开始，长度 136,764 B；payload 尾部另有 44 B stub 数据/GOT。）
