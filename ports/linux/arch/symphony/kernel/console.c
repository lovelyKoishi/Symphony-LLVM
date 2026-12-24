// SPDX-License-Identifier: GPL-2.0-only
#include <linux/console.h>
#include <linux/init.h>
#include <linux/spinlock.h>
#include <asm/page.h>
#include <asm/text_console.h>
#include "console.h"

void symphony_screen(unsigned int setting, unsigned int value);
static struct symphony_text_console screen_text;
static DEFINE_RAW_SPINLOCK(screen_lock);

void symphony_console_write_bytes(const char *buffer, unsigned int count)
{
	unsigned long flags;

	raw_spin_lock_irqsave(&screen_lock, flags);
	symphony_text_write(&screen_text, buffer, count);
	raw_spin_unlock_irqrestore(&screen_lock, flags);
}

static void symphony_console_write(struct console *console,
				    const char *buffer, unsigned int count)
{
	symphony_console_write_bytes(buffer, count);
}

static struct console symphony_boot_console = {
	.name = "ttySY",
	.write = symphony_console_write,
	.device = symphony_console_device,
	.flags = CON_PRINTBUFFER,
	.index = 0,
};

void __init symphony_register_boot_console(unsigned long framebuffer)
{
	symphony_text_init(&screen_text, (volatile symphony_text_cell *)__va(framebuffer));
	symphony_screen(0, SYMPHONY_TEXT_MODE);
	symphony_screen(1, framebuffer);
	if (SYMPHONY_TEXT_MODE == 0) {
		symphony_screen(2, 0xffffff);
		symphony_screen(3, 0);
		symphony_screen(4, 0);
	}
	register_console(&symphony_boot_console);
}
