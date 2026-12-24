// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2026 Wifi Chan Lab
 * Platform: Sanechip ZX297520V3 (Cortex-A53, 32-bit AArch32)
 * Board Initialization & Boot Mode Dispatch
 */

#include <asm/io.h>
#include <dm.h>
#include <net.h>
#include <clk-uclass.h>
#include <dt-bindings/clk/zx297520v3.h>
#include <command.h>
#include <env.h>
#include <linux/delay.h>
#include <vsprintf.h>
#include <version.h>
#include <asm/global_data.h>
#if IS_ENABLED(CONFIG_FAILSAFE)
#include <failsafe/zx_flash.h>
#endif

extern int failsafe_main(void);

#define RM_MOD_CLKSEL		(0x13b000 + 0x3c)
#define RM_MOD_CLKDIV		(0x13b000 + 0x48)
#define RM_TIMER_SEL		1
#define RM_TIMER_DIV1		0

extern void zx_gic_secure_setup(void);

int board_early_init_f(void) {
	int val;

	writel_relaxed(readl_relaxed(RM_MOD_CLKSEL) | RM_TIMER_SEL, RM_MOD_CLKSEL);
	writel_relaxed((readl_relaxed(RM_MOD_CLKDIV) & (~0xf)) | RM_TIMER_DIV1, RM_MOD_CLKDIV);

	// setup arch timer:
	// setup frequency
	val = CFG_SYS_HZ_CLOCK;
	asm volatile("mcr p15, 0, %0, c14, c0, 0" : : "r" (val));

	// allow non-secure access
	asm volatile("mrc p15, 0, %0, c1, c1, 2" : "=r" (val));
	val |= BIT(10) | BIT(11);
	asm volatile("mcr p15, 0, %0, c1, c1, 2" : : "r" (val));

	asm volatile("mrc p15, 0, %0, c1, c1, 0" : "=r" (val));
	val |= BIT(10);
	asm volatile("mcr p15, 0, %0, c1, c1, 0" : : "r" (val));

	// just in case phys timer is not started
	val = 1;
	asm volatile("mcr p15, 0, %0, c14, c2, 1" : : "r" (val));

	zx_gic_secure_setup();

	return 0;
}

DECLARE_GLOBAL_DATA_PTR;

int board_init(void)
{
	/* Address of ATAGS boot parameters for Linux kernel */
	gd->bd->bi_boot_params = 0x20440100;
	gd->bd->bi_arch_number = 7523;
#if (U_BOOT_VERSION_NUM > 2026) || (U_BOOT_VERSION_NUM == 2026 && U_BOOT_VERSION_NUM_PATCH >= 7)
	gd->dram[0].start = 0x20440000;
	gd->dram[0].size  = 29097984; /* 0x01BB8000 (~27.75MB for AP Linux) */
#else
	gd->bd->bi_dram[0].start = 0x20440000;
	gd->bd->bi_dram[0].size  = 29097984; /* 0x01BB8000 (~27.75MB for AP Linux) */
#endif
	return 0;
}

#define SYS_SOC_CRM_BASE (0x0013b000)
#define SYS_SOC_MOD_CLKSEL (SYS_SOC_CRM_BASE + 0x54)
#define SYS_SOC_MOD_RSTEN  (SYS_SOC_CRM_BASE + 0x8c)
#define SYS_SOC_MOD_USBSTATECTRL (SYS_SOC_CRM_BASE + 0x90)

void zx29_usb_phy_init(void)
{
	/* 1. Reset USB 2.0 PHY and controller */
	writel(readl(SYS_SOC_MOD_RSTEN) | (0x3 << 5), SYS_SOC_MOD_RSTEN);
	udelay(20);

	/* 2. Select USB bus clock (156MHz) */
	writel(readl(SYS_SOC_MOD_CLKSEL) & ~0x3, SYS_SOC_MOD_CLKSEL);
	udelay(20);

	/* 3. Release USB PHY reset */
	writel(readl(SYS_SOC_MOD_RSTEN) | (1 << 4), SYS_SOC_MOD_RSTEN);
	udelay(100);
}

struct dwc2_udc;
void otg_phy_init(struct dwc2_udc *dev)
{
	zx29_usb_phy_init();
}

#if IS_ENABLED(CONFIG_USB_ETHER)
extern int usb_ether_init(void);

int zx29_usb_ether_register(void)
{
	static int registered = 0;
	if (registered)
		return 0;

	zx29_usb_phy_init();
	int ret = usb_ether_init();
	if (ret == 0) {
		registered = 1;
		printf("[USB RNDIS] USB Ethernet Gadget (RNDIS) initialized by default.\n");
		if (!env_get("ethact"))
			env_set("ethact", "usb_ether");
		return 0;
	} else {
		printf("[USB RNDIS] usb_ether_init returned %d\n", ret);
		return ret;
	}
}
#else
int zx29_usb_ether_register(void) { return 0; }
#endif

int board_late_init(void)
{
	struct udevice *clk_dev;
	int ret;

	ret = uclass_get_device_by_driver(UCLASS_CLK, DM_DRIVER_GET(zx297520v3_matrix_clk), &clk_dev);
	if (ret) {
		printf("bad uclass\n");
	} else {
		struct clk clk = { .id = ZX297520_CPU_WCLK, .dev = clk_dev };
		printf("CPU running at %lu MHz\n", clk_get_rate(&clk) / 1000000);
	}

#if IS_ENABLED(CONFIG_FAILSAFE)
	printf("\nR1869Y (ZX297520V3) Web Failsafe | 8MB SPI NOR (XM25QU64C), v8 layout\n"
	       "Web UI: http://10.11.11.1/\n");
	zx_flash_init();

	/* This RAM-loaded platform is dedicated to recovery/flashing only. */
	printf("[BOOT] Entering R1869Y Web Failsafe recovery mode...\n");
	failsafe_main();
#else
	printf("[BOOT] CONFIG_FAILSAFE is disabled\n");
#endif
	return 0;
}
