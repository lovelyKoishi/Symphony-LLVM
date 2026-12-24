/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SYMPHONY_KERNEL_CONSOLE_H
#define SYMPHONY_KERNEL_CONSOLE_H

#include <linux/init.h>

struct console;
struct tty_driver;

void __init symphony_register_boot_console(unsigned long framebuffer);
void symphony_console_write_bytes(const char *buffer, unsigned int count);
struct tty_driver *symphony_console_device(struct console *console, int *index);
void symphony_keyboard_interrupt(void);

#endif
