/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2026 Wifi Chan Lab
 * Platform: Sanechip ZX297520V3 (Cortex-A53, 32-bit AArch32)
 * R1869Y (ZX297520V3) onboard SPI NOR Flash Controller Interface
 * Device-specific: XM25QU64C 8MB SPI NOR (64KB erase block)
 */

#ifndef _ZX_FLASH_H_
#define _ZX_FLASH_H_

#include <linux/types.h>
#include <failsafe/fw_type.h>

#define FLASH_TYPE_UNKNOWN  0
#define FLASH_TYPE_NOR      1

struct zx_flash_desc {
	int type;             /* FLASH_TYPE_NOR or FLASH_TYPE_UNKNOWN */
	u8 manuf_id;
	u16 chip_id;
	char model[32];
	u32 total_size;       /* Flash capacity in bytes (8MB for R1869Y) */
	u32 page_size;        /* Page program size (256B for SPI NOR) */
	u32 erase_size;       /* Erase block size (64KB for SPI NOR) */
	u32 block_count;
	int initialized;
};

/* Flash subsystem initialization & probing */
int zx_flash_init(void);

/* Flash query APIs */
u32 zx_flash_get_size(void);
const char *zx_flash_get_name(void);
int zx_flash_get_info_str(char *buf, size_t maxlen);
int zx_flash_get_part_count(void);
int zx_flash_get_partition_info(u32 idx, char *name, u32 *offset, u32 *size);
int zx_flash_find_partition(const char *name, u32 *offset, u32 *size);
int zx_flash_has_partition_table(void);

/*
 * Called periodically from the long erase/write loops so a board can keep a
 * link (e.g. the USB RNDIS gadget) serviced while the flash is busy.  Weak
 * no-op by default.  An override must only pump the controller itself, never
 * the protocol/request layer, or it would re-enter the request handler that
 * is currently executing inside the loop.
 */
void zx_flash_poll(void);

/* Low-level Flash R/W/Erase APIs */
int zx_flash_read(u32 addr, void *buf, size_t len);
int zx_flash_erase(u32 addr, size_t len);
int zx_flash_write(u32 addr, const void *buf, size_t len);

const char *zx_flash_get_last_error(void);

/* High-level Failsafe Firmware Flashing API */

/*
 * zx_flash_write_slice() stage selector.
 *
 * The web UI drives flashing in two passes: it first walks the whole image with
 * ZX_FLASH_OP_ERASE, then walks it again with ZX_FLASH_OP_WRITE.  Keeping the
 * two passes separate means a slice is never left half-erased waiting on the
 * write, and the progress bar can report erase and program time independently.
 * Pass both bits (or just omit the selector callers that predate this) to run
 * the legacy erase-then-program-in-one-call behaviour.
 */
#define ZX_FLASH_OP_ERASE	0x1
#define ZX_FLASH_OP_WRITE	0x2
#define ZX_FLASH_OP_BOTH	(ZX_FLASH_OP_ERASE | ZX_FLASH_OP_WRITE)

int zx_flash_write_slice(const void *data, size_t total, failsafe_fw_t fw,
			 const char *custom_part, u32 offset, u32 len, int op,
			 u32 *erase_ms, u32 *write_ms);

#endif /* _ZX_FLASH_H_ */
