R1869Y (ZX297520V3) 原厂 Flash 完整备份
========================================

生成时间：2026-12-22（在任何写入/重分区之前）
来源：设备 /dev/mtd0 .. /dev/mtd5 只读分区直读（原厂系统状态，未刷写过）
本目录为冗余副本（原件同时保存在 Temp\opencode\r1869y\）。

文件                  Flash 偏移   大小(字节)   MTD/名称     MD5
mtd0_zloader.bin      0x000000     32768        mtd0 zloader aef9af62e5e019dfba489cd8b3f621e5
mtd1.bin              0x008000     229376       mtd1 nvrofs  46e298a0429d9d89dcfad4350480a656
mtd2_uboot.bin        0x040000     163840       mtd2 uboot   8edf4b305ae84497e3011dc47b4bf257
mtd3.bin              0x068000     4456448      mtd3 imagefs 72832376050efb82a3119ae59beede85
mtd4_rootfs.bin       0x4a8000     3047424      mtd4 rootfs  facb8fea6170ecd6fb6b18264e81d600
mtd5.bin              0x790000     458752       mtd5 userdata bd8eefd07ffccba8fb197472766cf8aa
flash_full_8MiB.bin   0x000000     8388608      整片拼接      md5 f91bf33deebb8aa4d829de8142f9e551
                                                    sha256 8f13178c57752148d5b32332424cc8d7ee98cb8824fcb11d0b203991e4e1c378

校验：checksums.txt（每文件 md5/sha256）
布局：1+7+5+136+93+14 块 × 32KB = 256 块 = 8MiB；原厂分区表在 mtd0 偏移 0x2000（8 项 × 40B，magic "vHY1WF7520"）。

说明：
- 备份时 mtd3 最后 32KB 块仍是原厂状态（含 12 字节 cleanmarker）。之后做过一次“擦除最后一个 32KB 块”的写入测试（当时尚未刷 mtd4），设备 flash 的 mtd3 末块可能与备份不同；等 Loader/U-Boot RAM 工具打通后会再做一次整片 dump 并与 flash_full_8MiB.bin 对比确认。
- 恢复：可用开放 RAM 工具（Web Failsafe U-Boot 的整片/分区刷写）或 /usr/sbin/mtdflash 写回对应偏移。整片恢复前不要擦除 mtd0。

原厂 cmdline：
root=/dev/mtdblock4 rootfstype=squashfs console=ttyS1,921600 no_console_suspend mtdparts=spi-nor-dt:32k@0x0(zloader),224k@0x8000(nvrofs),160k@0x40000(uboot),4352k@0x68000(imagefs),2976k@0x4a8000(rootfs),448k@0x790000(userdata) boot_reason=0 SIM=2 system=normal

2026-12-22 追加：Web Failsafe U-Boot 整片回读 flash_dump_20261222_uboot_failsafe.bin（8MB，md5=888bec7d1d2219b86cccdf577cb35583）与 flash_full_8MiB.bin 对比：mtd0/mtd1/mtd2/mtd4 完全一致；mtd3 仅块 0x440000 有 JFFS2 元数据更新、块 0x4A0000（上次测试擦除的末块）cleanmarker 消失；mtd5 为多次原厂启动后的当前运行配置（JFFS2 重排）。
