// SPDX-License-Identifier: GPL-2.0
/*
 * P2: minimal console for the RAM-loaded R1869Y recovery platform.
 *
 * Drop the generic console/stdio/DM-serial stacks (~4 KB) but keep the
 * recovery logs: write directly to the BootROM-initialized PL011 debug UART
 * (uart1 @ 0x1408000, 8N1, TXFF polling). The U-Boot DTS marks uart1
 * skip-init, so no clock/baud reconfiguration is required here.
 */
#include <asm/io.h>
#include <console.h>
#include <serial.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdio_dev.h>

#define P2_UART_DR	0x1408000
#define P2_UART_FR	(P2_UART_DR + 0x18)
#define P2_UART_TXFF	(1 << 5)

static inline void p2_uart_putc(char c)
{
	while (readl((void __iomem *)P2_UART_FR) & P2_UART_TXFF)
		;
	writel((u8)c, (void __iomem *)P2_UART_DR);
}

static inline void p2_uart_putc_nl(char c)
{
	if (c == '\n')
		p2_uart_putc('\r');
	p2_uart_putc(c);
}

void debug_uart_init(void)
{
	/* uart1 is marked skip-init in the board DTS; BootROM set it up. */
}

void putc(const char c)
{
	p2_uart_putc_nl(c);
}

void puts(const char *s)
{
	while (*s)
		p2_uart_putc_nl(*s++);
}

void flush(void)
{
}

int getchar(void)
{
	return -1;
}

int tstc(void)
{
	return 0;
}

void fputc(int file, const char c)
{
}

void fputs(int file, const char *s)
{
}

void fflush(int file)
{
}

int fprintf(int file, const char *fmt, ...)
{
	return 0;
}

int ftstc(int file)
{
	return 0;
}

int fgetc(int file)
{
	return -1;
}

int serial_init(void)
{
	return 0;
}

int serial_initialize(void)
{
	return 0;
}

int serial_printf(const char *fmt, ...)
{
	return 0;
}

int ctrlc(void)
{
	return 0;
}

int had_ctrlc(void)
{
	return 0;
}

void clear_ctrlc(void)
{
}

int disable_ctrlc(int disable)
{
	return 0;
}

int confirm_yesno(void)
{
	return 0;
}

int stdio_register(struct stdio_dev *dev)
{
	return 0;
}

int stdio_init_tables(void)
{
	return 0;
}

int stdio_add_devices(void)
{
	return 0;
}

int stdio_deregister_dev(struct stdio_dev *dev, int force)
{
	return 0;
}

struct stdio_dev *stdio_get_by_name(const char *name)
{
	return NULL;
}
