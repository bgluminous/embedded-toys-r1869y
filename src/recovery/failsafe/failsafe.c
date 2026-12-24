// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2026 Wifi Chan Lab
 * Platform: Sanechip ZX297520V3 (Cortex-A53, 32-bit AArch32)
 * Web Failsafe & Firmware Upgrade Manager
 */

#include <command.h>
#include <dm.h>
#include <errno.h>
#include <env.h>
#include <malloc.h>
#include <net.h>
#include <time.h>
#include <net/mtk_tcp.h>
#include <net/mtk_httpd.h>
#include <u-boot/md5.h>
#include <linux/stringify.h>
#include <vsprintf.h>
#include <version.h>
#include <version_string.h>
#include <linux/delay.h>
#include <asm/global_data.h>
#include <failsafe/fw_type.h>
#include <linux/usb/gadget.h>

#include "fs.h"
#include "zx_flash.h"
#include "dhcpd.h"

DECLARE_GLOBAL_DATA_PTR;

static u32 upload_data_id;
static const void *upload_data;
static size_t upload_size;
static int upgrade_success;
static failsafe_fw_t fw_type;
static char custom_part_buf[32];
/*
 * Designated DRAM window for uploaded firmware.
 *
 * Starts at 0x20800000 (above the 0x20000000..0x2043FFFF companion-core
 * reservation) and dynamically expands up to 512KB below U-Boot's own
 * malloc heap / stack (giving ~19.25MB on 32MB DDR and ~51MB on 64MB DDR).
 */
#define ZX_UPLOAD_BUFFER_ADDR   0x20800000
#define ZX_UPLOAD_BUFFER_SIZE   (10 * 1024 * 1024)

#ifdef CONFIG_SKIP_RELOCATE
extern char __image_copy_start[];
#endif

void *httpd_get_upload_buffer_ptr(size_t size)
{
	return (void *)ZX_UPLOAD_BUFFER_ADDR;
}

size_t httpd_get_upload_buffer_size(void)
{
	ulong limit = 0;

	if (gd) {
		if (gd->malloc_base > ZX_UPLOAD_BUFFER_ADDR)
			limit = gd->malloc_base;
		else if (gd->start_addr_sp > ZX_UPLOAD_BUFFER_ADDR)
			limit = gd->start_addr_sp;
		else if (gd->relocaddr > ZX_UPLOAD_BUFFER_ADDR)
			limit = gd->relocaddr;
#ifdef CONFIG_SKIP_RELOCATE
		/* In-place P0 build: keep the upload window below U-Boot's own image. */
		if ((gd->flags & GD_FLG_SKIP_RELOC) &&
		    (ulong)__image_copy_start > ZX_UPLOAD_BUFFER_ADDR &&
		    limit > (ulong)__image_copy_start)
			limit = (ulong)__image_copy_start;
#endif
	}

	/* Leave 512KB guard below U-Boot stack/heap */
	if (limit > ZX_UPLOAD_BUFFER_ADDR + (512 * 1024)) {
		size_t dyn_size = (size_t)(limit - ZX_UPLOAD_BUFFER_ADDR - (512 * 1024));

		dyn_size &= ~(size_t)0xFFFF;
		if (dyn_size > ZX_UPLOAD_BUFFER_SIZE)
			return dyn_size;
	}

	return ZX_UPLOAD_BUFFER_SIZE;
}

/*
 * Long NOR erase/write operations run synchronously from the network receive
 * path, so nothing pumps the USB device controller while they are busy and the
 * host drops the RNDIS link mid-operation.  Pump only the UDC: that services
 * endpoint 0 (RNDIS control/keepalive, link status) and the data endpoints,
 * but never mtk_tcp/httpd -- so it cannot re-enter the request handler we are
 * currently executing inside.
 */
static struct udevice *failsafe_udc;
static int failsafe_udc_resolved;
static int failsafe_httpd_running;

void zx_flash_poll(void)
{
	if (!failsafe_httpd_running)
		return;

	if (!failsafe_udc_resolved) {
		struct udevice *eth;

		failsafe_udc_resolved = 1;
		eth = eth_get_dev_by_name("usb_ether");
		if (eth)
			failsafe_udc = eth->parent;
	}

	if (failsafe_udc)
		dm_usb_gadget_handle_interrupts(failsafe_udc);

	mtk_tcp_keepalive_poll();
}

static void text_response(struct httpd_response *response, int code,
			  const char *text)
{
	response->status = HTTP_RESP_STD;
	response->info.code = code;
	response->info.connection_close = 1;
	response->info.content_type = "text/plain; charset=utf-8";
	response->data = text;
	response->size = strlen(text);
}

static void file_handler(enum httpd_uri_handler_status status,
			 struct httpd_request *request,
			 struct httpd_response *response)
{
	const struct fs_desc *file;
	const char *uri;
	const u8 *data;

	if (status != HTTP_CB_NEW)
		return;

	/* Only registered routes can select assets. The empty route is the 404. */
	uri = request->urih->uri;
	file = *uri ? fs_find_file(uri[1] ? uri + 1 : "index.html") : NULL;
	response->info.code = file ? 200 : 404;
	if (!file)
		file = fs_find_file("404.html");
	if (!file) {
		text_response(response, 404, "Error: 404 file not found");
		return;
	}

	response->status = HTTP_RESP_STD;
	response->info.connection_close = 1;
	response->info.content_type = "text/html; charset=utf-8";
	if (!strcmp(uri, "/style.css"))
		response->info.content_type = "text/css";
	else if (!strcmp(uri, "/main.js"))
		response->info.content_type = "application/javascript";

	data = file->data;
	response->data = file->data;
	response->size = file->size;
	if (file->size >= 2 && data[0] == 0x1f && data[1] == 0x8b)
		response->info.extra_header = "Content-Encoding: gzip\r\n";
}

static void version_handler(enum httpd_uri_handler_status status,
			    struct httpd_request *request,
			    struct httpd_response *response)
{
	static char ver_buf[256];

	if (status != HTTP_CB_NEW)
		return;

	snprintf(ver_buf, sizeof(ver_buf),
		 "U-Boot %d.%02d [R1869Y Web Failsafe v8]\n"
		 "Board: R1869Y (Sanechip ZX297520V3, Cortex-A53 32-bit AArch32)\n"
		 "Flash: XM25QU64C 8MB SPI NOR\n"
		 "Version: %s\n",
		 U_BOOT_VERSION_NUM, U_BOOT_VERSION_NUM_PATCH, version_string);

	text_response(response, 200, ver_buf);
}

static void flash_info_handler(enum httpd_uri_handler_status status,
			       struct httpd_request *request,
			       struct httpd_response *response)
{
	static char info_buf[256];

	if (status != HTTP_CB_NEW)
		return;

	zx_flash_get_info_str(info_buf, sizeof(info_buf));

	text_response(response, 200, info_buf);
}

#define BACKUP_CHUNK_SIZE       (1024 * 1024)   /* 1MB streaming buffer for maximum throughput */

/*
 * The download (backup) stream shares the same DRAM window as the firmware
 * upload instead of keeping a second private reservation, so the board only
 * has to account for one multi-megabyte buffer.
 *
 * BACKUP_CHUNK_BUF_ADDR is therefore an alias of ZX_UPLOAD_BUFFER_ADDR, not a
 * standalone address (it used to be 0x20600000).
 *
 * Consequence: an upload and a download must never be in flight at the same
 * time -- a backup chunk read would overwrite a POST body being received, and
 * a POST body would overwrite a chunk being streamed out.  backup_handler()
 * enforces this: it refuses to start while an upload is active, and aborts an
 * in-flight stream if an upload begins underneath it.
 */
#define BACKUP_CHUNK_BUF_ADDR   ZX_UPLOAD_BUFFER_ADDR

struct backup_stream_state {
	u32 cur_offset;
	u32 end_offset;
	int active;
	char hdr_buf[256];
	u8 *chunk_buf;
};
static struct backup_stream_state g_bk;

static void backup_handler(enum httpd_uri_handler_status status,
			   struct httpd_request *request,
			   struct httpd_response *response)
{
	if (status == HTTP_CB_CLOSED) {
		g_bk.active = 0;
		return;
	}

	if (status == HTTP_CB_NEW) {
		char part_name[32] = "full";
		const char *q = request->query;
		u32 offset = 0, size = 0;
		int ret;

		/*
		 * Upload and backup share one DRAM window, so refuse to start a
		 * download while a POST body is still being received into it.
		 */
		if (httpd_is_uploading()) {
			printf("[BACKUP STREAM]: REFUSED, upload in progress (shared buffer busy)\n");
			text_response(response, 503,
				      "Error: Busy - firmware upload in progress, retry when it finishes");
			return;
		}

		g_bk.chunk_buf = (u8 *)BACKUP_CHUNK_BUF_ADDR;

		if (q) {
			const char *p = strstr(q, "part=");
			if (p) {
				char *amp;
				p += 5;
				strncpy(part_name, p, sizeof(part_name) - 1);
				part_name[sizeof(part_name) - 1] = '\0';
				amp = strchr(part_name, '&');
				if (amp)
					*amp = '\0';
			}
		}

		if (!strcmp(part_name, "full") || !strcmp(part_name, "raw")) {
			offset = 0;
			size = zx_flash_get_size();
			if (size == 0) {
				text_response(response, 400,
					      "Error: Flash not detected or size is 0");
				return;
			}
		} else {
			ret = zx_flash_find_partition(part_name, &offset, &size);
			if (ret != 0 || size == 0) {
				text_response(response, 404,
					      "Error: Partition not found or flash not detected");
				return;
			}
		}

		printf("[BACKUP STREAM]: Starting 1MB stream '%s' @ 0x%08X (size: 0x%08X, %u KB)...\n",
		       part_name, offset, size, size / 1024);

		g_bk.cur_offset = offset;
		g_bk.end_offset = offset + size;
		g_bk.active = 1;

		int hlen = snprintf(g_bk.hdr_buf, sizeof(g_bk.hdr_buf),
				    "HTTP/1.1 200 OK\r\n"
				    "Content-Type: application/octet-stream\r\n"
				    "Content-Length: %u\r\n"
				    "Content-Disposition: attachment; filename=\"r1869y_%s_backup.bin\"\r\n"
				    "Connection: close\r\n\r\n",
				    size, part_name);

		response->status = HTTP_RESP_CUSTOM;
		response->data = g_bk.hdr_buf;
		response->size = hlen;
		return;
	}

	if (status == HTTP_CB_RESPONDING) {
		/*
		 * An upload that started mid-download would be using the same DRAM
		 * window as the chunk below.  Stop the stream rather than ship a
		 * silently corrupted backup.
		 */
		if (g_bk.active && httpd_is_uploading()) {
			printf("[BACKUP STREAM]: ABORTED at 0x%08X, upload took over the shared buffer\n",
			       g_bk.cur_offset);
			response->status = HTTP_RESP_NONE;
			g_bk.active = 0;
			return;
		}

		if (g_bk.active && g_bk.cur_offset < g_bk.end_offset) {
			u32 rem = g_bk.end_offset - g_bk.cur_offset;
			u32 chunk = rem > BACKUP_CHUNK_SIZE ? BACKUP_CHUNK_SIZE : rem;

			if (zx_flash_read(g_bk.cur_offset, g_bk.chunk_buf, chunk) < 0) {
				printf("[BACKUP STREAM]: Read error at 0x%08X\n", g_bk.cur_offset);
				response->status = HTTP_RESP_NONE;
				g_bk.active = 0;
				return;
			}

			g_bk.cur_offset += chunk;
			response->status = HTTP_RESP_CUSTOM;
			response->data = (char *)g_bk.chunk_buf;
			response->size = chunk;
		} else {
			response->status = HTTP_RESP_NONE;
			g_bk.active = 0;
		}
	}
}

static void flash_chunk_handler(enum httpd_uri_handler_status status,
				struct httpd_request *request,
				struct httpd_response *response)
{
	static char resp_json[128];

	if (status != HTTP_CB_NEW)
		return;

	struct httpd_form_value *val_chunk = httpd_request_find_value(request, "chunk");
	struct httpd_form_value *val_part = httpd_request_find_value(request, "part");
	struct httpd_form_value *val_off = httpd_request_find_value(request, "offset");
	struct httpd_form_value *val_len = httpd_request_find_value(request, "len");
	struct httpd_form_value *val_mode = httpd_request_find_value(request, "mode");
	struct httpd_form_value *val_nonce = httpd_request_find_value(request, "nonce");
	int mode = 0;		/* 0 legacy erase+write, 1 erase-only, 2 write-only */

	if (val_mode) {
		if (!strncmp(val_mode->data, "erase", 5))
			mode = 1;
		else if (!strncmp(val_mode->data, "write", 5))
			mode = 2;
	}

	/*
	 * The erase pass carries no data body (it just burns the range), so it is
	 * identified by mode=erase plus an explicit length; every other mode still
	 * requires the chunk blob to program.
	 */
	if (!val_part || !val_off || (mode == 1 ? !val_len : !val_chunk)) {
		response->status = HTTP_RESP_STD;
		response->info.code = 400;
		response->info.connection_close = 1;
		response->info.content_type = "application/json";
		response->data = "{\"status\":\"error\",\"msg\":\"Missing parameters\"}";
		response->size = strlen(response->data);
		return;
	}

	char part_name[32] = {0};
	u32 len = val_part->size < sizeof(part_name) ? val_part->size : sizeof(part_name) - 1;
	memcpy(part_name, val_part->data, len);
	part_name[len] = '\0';

	u32 chunk_offset = simple_strtoul(val_off->data, NULL, 10);
	u32 part_base = 0, part_max_size = 0;

	if (!strcmp(part_name, "raw") || !strcmp(part_name, "full")) {
		part_base = 0;
		part_max_size = zx_flash_get_size();
	} else {
		if (zx_flash_find_partition(part_name, &part_base, &part_max_size) != 0) {
			response->status = HTTP_RESP_STD;
			response->info.code = 404;
			response->info.connection_close = 1;
			response->info.content_type = "application/json";
			response->data = "{\"status\":\"error\",\"msg\":\"Partition not found\"}";
			response->size = strlen(response->data);
			return;
		}
	}

	u32 chunk_len = (mode == 1) ? simple_strtoul(val_len->data, NULL, 10)
				    : val_chunk->size;
	u32 flash_addr;
	u32 bl_off = 0, bl_size = 0;
	int has_bootloader;

	/*
	 * Safety: reject anything that would run past the end of the target
	 * region.  part_max_size was computed above but never checked, so a chunk
	 * whose offset/length ran past the partition -- or past the end of the
	 * flash entirely -- used to be erased and written anyway.
	 */
	if (!part_max_size || chunk_offset >= part_max_size ||
	    chunk_len > part_max_size - chunk_offset) {
		printf("[FLASH_CHUNK]: REJECT out of range: '%s' off=0x%X len=0x%X region=0x%X\n",
		       part_name, chunk_offset, chunk_len, part_max_size);
		snprintf(resp_json, sizeof(resp_json),
			 "{\"status\":\"error\",\"msg\":\"Chunk out of range: offset 0x%X + length 0x%X exceeds region 0x%X\"}",
			 chunk_offset, chunk_len, part_max_size);
		response->status = HTTP_RESP_STD;
		response->info.code = 400;
		response->info.connection_close = 1;
		response->info.content_type = "application/json";
		response->data = resp_json;
		response->size = strlen(resp_json);
		return;
	}

	/*
	 * Safety: the web UI never offers the first-stage bootloader, so a request
	 * naming it can only come from a hand-crafted form.  Refuse it outright,
	 * and warn (without blocking) about a full/raw dump that legitimately
	 * spans the bootloader area.
	 */
	has_bootloader = (zx_flash_find_partition("zloader", &bl_off, &bl_size) == 0);

	if (!strcmp(part_name, "zloader")) {
		printf("[FLASH_CHUNK]: REJECT write to protected partition 'zloader'\n");
		snprintf(resp_json, sizeof(resp_json),
			 "{\"status\":\"error\",\"msg\":\"Partition 'zloader' is write-protected\"}");
		response->status = HTTP_RESP_STD;
		response->info.code = 403;
		response->info.connection_close = 1;
		response->info.content_type = "application/json";
		response->data = resp_json;
		response->size = strlen(resp_json);
		return;
	}

	if (has_bootloader && bl_size &&
	    chunk_offset < bl_off + bl_size && chunk_offset + chunk_len > bl_off)
		printf("[FLASH_CHUNK]: WARNING '%s' chunk [0x%X,0x%X) overlaps bootloader [0x%X,0x%X)\n",
		       part_name, chunk_offset, chunk_offset + chunk_len,
		       bl_off, bl_off + bl_size);

	flash_addr = part_base + chunk_offset;

	/* Build a cache key from content MD5 + optional host nonce, so a second
	 * same-size image in the same Failsafe session is not mistaken for a
	 * retry of the previous request. */
	char chunk_hash[33] = "";
	char nonce[65] = "";
	if (mode != 1 && val_chunk) {
		u8 hsum[16];
		MD5Context mctx;
		static const char hexchars[] = "0123456789abcdef";
		MD5Init(&mctx);
		MD5Update(&mctx, val_chunk->data, chunk_len);
		MD5Final(hsum, &mctx);
		for (int i = 0; i < 16; i++) {
			chunk_hash[i * 2] = hexchars[(hsum[i] >> 4) & 0xf];
			chunk_hash[i * 2 + 1] = hexchars[hsum[i] & 0xf];
		}
		chunk_hash[32] = '\0';
	}
	if (val_nonce && val_nonce->size > 0) {
		size_t nn = val_nonce->size < sizeof(nonce) - 1 ? val_nonce->size : sizeof(nonce) - 1;
		memcpy(nonce, val_nonce->data, nn);
		nonce[nn] = '\0';
	}

	/*
	 * Idempotent retry protection: if the host retried the exact same
	 * /flash_chunk request (same mode, address, length, content hash and
	 * nonce) because the previous HTTP response was lost, return the cached
	 * result immediately without re-erasing/re-writing.
	 */
	static int last_chunk_valid;
	static int last_chunk_mode;
	static u32 last_chunk_addr;
	static u32 last_chunk_len;
	static char last_chunk_hash[33];
	static char last_chunk_nonce[65];
	static ulong last_chunk_erase_ms;
	static ulong last_chunk_write_ms;

	if (last_chunk_valid && last_chunk_mode == mode &&
	    last_chunk_addr == flash_addr && last_chunk_len == chunk_len &&
	    !strcmp(last_chunk_hash, chunk_hash) && !strcmp(last_chunk_nonce, nonce)) {
		printf("[FLASH_CHUNK]: Retry detected for phys=0x%08X len=0x%X mode=%d hash=%.8s, returning cached OK\n",
		       flash_addr, chunk_len, mode, chunk_hash);
		snprintf(resp_json, sizeof(resp_json),
			 "{\"status\":\"ok\",\"mode\":%d,\"written\":%u,\"offset\":%u,"
			 "\"erase_ms\":%lu,\"write_ms\":%lu,\"cached\":1}",
			 mode, chunk_len, chunk_offset,
			 last_chunk_erase_ms, last_chunk_write_ms);
		response->status = HTTP_RESP_STD;
		response->info.code = 200;
		response->info.connection_close = 1;
		response->info.content_type = "application/json";
		response->data = resp_json;
		response->size = strlen(resp_json);
		return;
	}

	printf("[FLASH_CHUNK]: '%s' log_off=0x%X -> phys=0x%08X, len 0x%X (%u KB) mode=%d...\n",
	       part_name, chunk_offset, flash_addr, chunk_len, chunk_len / 1024, mode);

	/*
	 * Two-pass flashing: mode=erase burns the range without touching the data
	 * body, mode=write programs an already-erased range (so no second erase),
	 * and mode=0 keeps the legacy combined erase+write for older callers.
	 */
	ulong erase_ms = 0;
	ulong write_ms = 0;

	if (mode != 2) {
		ulong t_erase = get_timer(0);

		if (zx_flash_erase(flash_addr, chunk_len) != 0) {
			printf("[FLASH_CHUNK]: Erase failed @ 0x%08X: %s\n",
			       flash_addr, zx_flash_get_last_error());
			snprintf(resp_json, sizeof(resp_json),
				 "{\"status\":\"error\",\"msg\":\"Flash erase failed @ 0x%08X: %s\"}",
				 flash_addr, zx_flash_get_last_error());
			response->status = HTTP_RESP_STD;
			response->info.code = 500;
			response->info.connection_close = 1;
			response->info.content_type = "application/json";
			response->data = resp_json;
			response->size = strlen(resp_json);
			return;
		}
		erase_ms = get_timer(t_erase);
	}

	if (mode != 1) {
		ulong t_write = get_timer(0);

		if (zx_flash_write(flash_addr, val_chunk->data, chunk_len) != 0) {
			printf("[FLASH_CHUNK]: Write failed @ 0x%08X: %s\n",
			       flash_addr, zx_flash_get_last_error());
			snprintf(resp_json, sizeof(resp_json),
				 "{\"status\":\"error\",\"msg\":\"Flash write failed @ 0x%08X: %s\"}",
				 flash_addr, zx_flash_get_last_error());
			response->status = HTTP_RESP_STD;
			response->info.code = 500;
			response->info.connection_close = 1;
			response->info.content_type = "application/json";
			response->data = resp_json;
			response->size = strlen(resp_json);
			return;
		}
		write_ms = get_timer(t_write);
	}

	last_chunk_valid = 1;
	last_chunk_mode = mode;
	last_chunk_addr = flash_addr;
	last_chunk_len = chunk_len;
	strncpy(last_chunk_hash, chunk_hash, sizeof(last_chunk_hash) - 1);
	last_chunk_hash[sizeof(last_chunk_hash) - 1] = '\0';
	strncpy(last_chunk_nonce, nonce, sizeof(last_chunk_nonce) - 1);
	last_chunk_nonce[sizeof(last_chunk_nonce) - 1] = '\0';
	last_chunk_erase_ms = erase_ms;
	last_chunk_write_ms = write_ms;

	snprintf(resp_json, sizeof(resp_json),
		 "{\"status\":\"ok\",\"mode\":%d,\"written\":%u,\"offset\":%u,"
		 "\"erase_ms\":%lu,\"write_ms\":%lu}",
		 mode, chunk_len, chunk_offset, erase_ms, write_ms);

	response->status = HTTP_RESP_STD;
	response->info.code = 200;
	response->info.connection_close = 1;
	response->info.content_type = "application/json";
	response->data = resp_json;
	response->size = strlen(resp_json);
}

static void get_partitions_handler(enum httpd_uri_handler_status status,
				   struct httpd_request *request,
				   struct httpd_response *response)
{
	static char json_buf[2048];
	char *p = json_buf;
	u32 count, i;
	char name[32];
	u32 offset, size;

	if (status != HTTP_CB_NEW)
		return;

	count = zx_flash_get_part_count();
	p += snprintf(p, sizeof(json_buf) - (p - json_buf),
		      "{\"has_ptable\":%d,\"parts\":[",
		      zx_flash_has_partition_table());

	for (i = 0; i < count; i++) {
		if (zx_flash_get_partition_info(i, name, &offset, &size) == 0) {
			p += snprintf(p, sizeof(json_buf) - (p - json_buf),
				      "%s{\"name\":\"%s\",\"offset\":\"0x%08X\",\"size\":\"%u KB\"}",
				      (i > 0) ? "," : "", name, offset, size / 1024);
		}
	}
	p += snprintf(p, sizeof(json_buf) - (p - json_buf), "]}");

	response->status = HTTP_RESP_STD;
	response->data = json_buf;
	response->size = strlen(response->data);
	response->info.code = 200;
	response->info.connection_close = 1;
	response->info.content_type = "application/json; charset=utf-8";
}

static void upload_handler(enum httpd_uri_handler_status status,
			   struct httpd_request *request,
			   struct httpd_response *response)
{
	/* Preserve lookup priority, including the older firmware alias. */
	static const struct {
		char name[sizeof("firmware")];
		failsafe_fw_t type;
	} fields[] = {
		{ "full",     FW_TYPE_FULL },
		{ "rootfs",   FW_TYPE_ROOTFS },
		{ "imagefs",  FW_TYPE_IMAGEFS },
		{ "firmware", FW_TYPE_IMAGEFS },
		{ "uboot",    FW_TYPE_UBOOT },
		{ "nvrofs",   FW_TYPE_NVROFS },
		{ "userdata", FW_TYPE_USERDATA },
		{ "zloader",  FW_TYPE_ZLOADER },
		{ "custom",   FW_TYPE_CUSTOM },
	};
	static char md5_str[33] = "";
	static char resp[128];
	struct httpd_form_value *fw = NULL;
	struct httpd_form_value *custom = NULL;
	u8 md5_sum[16];
	int i;
	static const char hexchars[] = "0123456789abcdef";

	if (status != HTTP_CB_NEW)
		return;

	response->status = HTTP_RESP_STD;
	response->info.code = 200;
	response->info.connection_close = 1;
	response->info.content_type = "text/plain";

	for (i = 0; i < ARRAY_SIZE(fields); i++) {
		fw = httpd_request_find_value(request, fields[i].name);
		if (fw)
			break;
	}
	if (!fw) {
		response->data = "fail";
		response->size = strlen(response->data);
		return;
	}

	fw_type = fields[i].type;
	if (fw_type == FW_TYPE_CUSTOM) {
		custom = httpd_request_find_value(request, "custom_target");
		if (custom && custom->size > 0 && custom->size < sizeof(custom_part_buf)) {
			strncpy(custom_part_buf, (const char *)custom->data, custom->size);
			custom_part_buf[custom->size] = '\0';
		} else {
			strcpy(custom_part_buf, "0x00420000");
		}
	}

	upload_data_id = upload_id;
	upload_data = fw->data;
	upload_size = fw->size;

	/* Calculate MD5 checksum in 256KB slices while polling USB/TCP keep-alive */
	{
		MD5Context md5_ctx;
		const unsigned char *cur = (const unsigned char *)fw->data;
		size_t rem = fw->size;

		MD5Init(&md5_ctx);
		while (rem > 0) {
			size_t step = rem > (256 * 1024) ? (256 * 1024) : rem;

			MD5Update(&md5_ctx, cur, step);
			cur += step;
			rem -= step;
			zx_flash_poll();
		}
		MD5Final(md5_sum, &md5_ctx);
	}
	for (i = 0; i < 16; i++) {
		u8 hex = (md5_sum[i] >> 4) & 0xf;
		md5_str[i * 2] = hexchars[hex];
		hex = md5_sum[i] & 0xf;
		md5_str[i * 2 + 1] = hexchars[hex];
	}
	md5_str[32] = '\0';

	snprintf(resp, sizeof(resp), "%ld %s", (long)fw->size, md5_str);
	response->data = resp;
	response->size = strlen(response->data);
}

/*
 * Step sizes for /flash_step:
 * - FLASH_ERASE_STEP_SIZE (1MB): Pass 1 (total erase) slices large flash
 *   erases into 1MB keep-alive steps while still erasing the entire target
 *   region before Pass 2 begins.
 * - FLASH_STEP_SIZE (256KB): Pass 2 (write) programming granularity.
 */
#define FLASH_STEP_SIZE       (256 * 1024)
#define FLASH_ERASE_STEP_SIZE (1024 * 1024)

/*
 * Slice-by-slice programmer for the "upload, then confirm" path.
 *
 * The browser POSTs the whole image once to /upload (it lands in the shared DRAM
 * window), then repeatedly GETs /flash_step.  Each call processes one slice and
 * answers with a JSON progress record, so flashing.html can render a live
 * progress bar instead of an opaque spinner.  Because every request only does a
 * short burst of work, the USB/RNDIS link also stays fed (the flash loops pump
 * the gadget through zx_flash_poll()) and the response is a normal
 * Content-Length-delimited reply, so it always reaches the browser.
 *
 * The caller selects the stage with ?mode=erase or ?mode=write.  The browser
 * runs the erase pass first, then the write pass.  The erase pass burns the
 * whole region in a single request; the write pass then walks it in
 * FLASH_STEP_SIZE slices.  Omitting mode keeps the legacy combined
 * erase+write pass, which is also sliced.
 */
static void flash_step_handler(enum httpd_uri_handler_status status,
			       struct httpd_request *request,
			       struct httpd_response *response)
{
	static char resp_json[192];
	static u32 step_cursor;
	static u32 step_total;
	static int step_active;
	static int step_phase;		/* 0 legacy, 1 erase, 2 write */
	static u32 step_upload_id;
	static u32 last_step_offset;
	static u32 last_step_written;
	static u32 last_step_erase_ms;
	static u32 last_step_write_ms;
	static ulong last_step_elapsed_ms;
	static int last_step_valid;
	const char *q = request->query;
	const char *off_p = NULL;
	ulong t_start, ms;
	u32 slice;
	u32 erase_ms = 0, write_ms = 0;
	int phase = 0;
	int op;
	int ret;

	if (status == HTTP_CB_RESPONDING || status == HTTP_CB_CLOSED) {
		if (upgrade_success)
			mtk_tcp_reset_all_conn();
		return;
	}

	if (status != HTTP_CB_NEW)
		return;

	response->status = HTTP_RESP_STD;
	response->info.code = 200;
	response->info.connection_close = 1;
	response->info.content_type = "application/json";

	if (q) {
		if (strstr(q, "mode=erase"))
			phase = 1;
		else if (strstr(q, "mode=write"))
			phase = 2;
		off_p = strstr(q, "offset=");
	}

	if (upload_data_id != upload_id || !upload_data || !upload_size) {
		step_active = 0;
		snprintf(resp_json, sizeof(resp_json),
			 "{\"status\":\"error\",\"msg\":\"没有待写入的固件，请重新上传\"}");
		goto send;
	}

	/* A phase change (or new upload) restarts the per-phase cursor */
	if (!step_active || step_phase != phase || step_upload_id != upload_id) {
		step_total = upload_size;
		step_cursor = 0;
		step_phase = phase;
		step_upload_id = upload_id;
		step_active = 1;
		last_step_valid = 0;
	}

	/*
	 * Idempotent retry protection: if the browser retried the exact same
	 * slice (matching offset == last_step_offset) because the previous HTTP
	 * response was lost over USB RNDIS, return the cached progress record
	 * immediately instead of advancing or re-flashing the next slice.
	 */
	if (off_p) {
		u32 req_off = simple_strtoul(off_p + 7, NULL, 10);

		if (last_step_valid && req_off == last_step_offset &&
		    step_cursor == last_step_written)
			goto progress;
		if (req_off == 0 && step_cursor >= step_total) {
			step_cursor = 0;
			last_step_valid = 0;
		}
	}

	if (step_cursor >= step_total)
		goto progress;

	/*
	 * Pass 1 (phase == 1) performs a complete total erase across the target
	 * region in 1MB keep-alive steps (whilst zx_flash_poll() also sends
	 * USB RNDIS & TCP ACK keep-alives). Pass 2 (phase == 2) programs the
	 * image in 256KB slices.
	 */
	u32 cur_offset = step_cursor;
	u32 max_slice = (phase == 1) ? FLASH_ERASE_STEP_SIZE : FLASH_STEP_SIZE;
	slice = step_total - step_cursor;
	if (slice > max_slice)
		slice = max_slice;

	op = (phase == 1) ? ZX_FLASH_OP_ERASE :
	     (phase == 2) ? ZX_FLASH_OP_WRITE : ZX_FLASH_OP_BOTH;

	t_start = get_timer(0);
	ret = zx_flash_write_slice(upload_data, step_total, fw_type,
				   custom_part_buf, step_cursor, slice, op,
				   &erase_ms, &write_ms);
	ms = get_timer(t_start);

	if (ret) {
		step_active = 0;
		snprintf(resp_json, sizeof(resp_json),
			 "{\"status\":\"error\",\"msg\":\"%s失败: %s\"}",
			 (phase == 1) ? "擦除" : "写入",
			 zx_flash_get_last_error());
		response->info.code = 500;
		goto send;
	}

	step_cursor += slice;

	last_step_offset = cur_offset;
	last_step_written = step_cursor;
	last_step_erase_ms = erase_ms;
	last_step_write_ms = write_ms;
	last_step_elapsed_ms = ms;
	last_step_valid = 1;

	/*
	 * Only the write pass finishing means the image is actually programmed;
	 * the erase pass finishing just lets the browser start the write pass.
	 */
	if (step_cursor >= step_total && phase != 1)
		upgrade_success = 1;

progress:
	/* A retry returns the same progress and timing as the completed slice. */
	snprintf(resp_json, sizeof(resp_json),
		 "{\"status\":\"ok\",\"phase\":%d,\"written\":%u,\"total\":%u,\"done\":%u,"
		 "\"elapsed_ms\":%lu,\"erase_ms\":%u,\"write_ms\":%u}",
		 phase, step_cursor, step_total, (u32)(step_cursor >= step_total),
		 last_step_elapsed_ms, last_step_erase_ms, last_step_write_ms);

send:
	response->data = resp_json;
	response->size = strlen(resp_json);
}

#if IS_ENABLED(CONFIG_USB_ETHER)
extern int zx29_usb_ether_register(void);
#endif

int start_web_failsafe(void)
{
	static const struct httpd_uri_handler routes[] = {
		{ "/", file_handler },
		{ "/index.html", file_handler },
		{ "/flashing.html", file_handler },
		{ "/fail.html", file_handler },
		{ "/style.css", file_handler },
		{ "/main.js", file_handler },
		{ "/upload", upload_handler },
		{ "/flash_chunk", flash_chunk_handler },
		{ "/flash_step", flash_step_handler },
		{ "/version", version_handler },
		{ "/get_flash_info", flash_info_handler },
		{ "/backup", backup_handler },
		{ "/get_partitions", get_partitions_handler },
		{ "", file_handler },
	};
	struct httpd_instance *inst;
	size_t i;

#if IS_ENABLED(CONFIG_USB_ETHER)
	zx29_usb_ether_register();

	/* Explicitly find and select usb_ether device */
	struct udevice *udev = eth_get_dev_by_name("usb_ether");
	if (udev) {
		eth_set_dev(udev);
	}
#endif

	inst = httpd_find_instance(80);
	if (inst)
		httpd_free_instance(inst);

	inst = httpd_create_instance(80);
	if (!inst) {
		printf("Error: failed to create HTTP server instance on port 80!\n");
		return -1;
	}

	for (i = 0; i < ARRAY_SIZE(routes); i++)
		httpd_register_uri_handler(inst, routes[i].uri, routes[i].cb, NULL);

	printf("\nR1869Y Web Failsafe Recovery Server Running\n"
	       "USB RNDIS (0D00:0721) | http://%pI4/ | Flash: %s\n"
	       "Press Ctrl+C to abort\n\n", &net_ip, zx_flash_get_name());

	dhcpd_start();
	failsafe_httpd_running = 1;
	net_loop(MTK_TCP);
	failsafe_httpd_running = 0;
	dhcpd_stop();

	return 0;
}

int failsafe_main(void)
{
	int ret;

	/* Default static IP: 10.11.11.1 / 255.255.255.0 if not configured */
	if (net_ip.s_addr == 0) {
		net_ip = string_to_ip("10.11.11.1");
		net_netmask = string_to_ip("255.255.255.0");
	}

	upgrade_success = 0;
	ret = start_web_failsafe();

	if (upgrade_success) {
		printf("\n[+] R1869Y flash done, resetting device in 1s...\n");
		mdelay(1000);
		do_reset(NULL, 0, 0, NULL);
	}

	return ret;
}
