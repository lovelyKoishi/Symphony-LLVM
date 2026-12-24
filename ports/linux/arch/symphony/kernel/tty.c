// SPDX-License-Identifier: GPL-2.0-only
#include <linux/err.h>
#include <linux/hardirq.h>
#include <linux/tty.h>
#include <linux/tty_driver.h>
#include <linux/tty_flip.h>
#include <asm/keyboard.h>
#include <asm/text_console.h>
#include "console.h"

#ifdef CONFIG_MMU
unsigned int symphony_read_event(void);
void symphony_set_events(unsigned int mask);
#else
unsigned int symphony_keyboard(void);
#endif

static struct tty_port symphony_port;
static const struct tty_port_operations symphony_port_ops;
static struct tty_driver *symphony_tty;
static unsigned int shift_down;
static unsigned int ctrl_down;

static int symphony_tty_install(struct tty_driver *driver, struct tty_struct *tty)
{
	int result = tty_port_install(&symphony_port, driver, tty);

	if (!result) {
		tty->winsize.ws_row = SYMPHONY_TEXT_HEIGHT;
		tty->winsize.ws_col = SYMPHONY_TEXT_WIDTH;
	}
	return result;
}

static int symphony_tty_open(struct tty_struct *tty, struct file *file)
{
	return tty_port_open(&symphony_port, tty, file);
}

static void symphony_tty_close(struct tty_struct *tty, struct file *file)
{
	tty_port_close(&symphony_port, tty, file);
}

static int symphony_tty_write(struct tty_struct *tty, const unsigned char *buffer,
			      int count)
{
	symphony_console_write_bytes((const char *)buffer, count);
	return count;
}

static unsigned int symphony_tty_write_room(struct tty_struct *tty)
{
	return 4096;
}

static const struct tty_operations symphony_tty_ops = {
	.install = symphony_tty_install,
	.open = symphony_tty_open,
	.close = symphony_tty_close,
	.write = symphony_tty_write,
	.write_room = symphony_tty_write_room,
};

struct tty_driver *symphony_console_device(struct console *console, int *index)
{
	*index = 0;
	return READ_ONCE(symphony_tty);
}

void symphony_keyboard_interrupt(void)
{
	unsigned int event;
	unsigned char byte;

	irq_enter();
#ifdef CONFIG_MMU
	{
		unsigned int raw = symphony_read_event();
		unsigned int ev_type = raw >> 24;

		if (ev_type == 0)
			event = 256U | (raw & 255U);
		else if (ev_type == 1)
			event = raw & 255U;
		else
			event = 0;
	}
#else
	event = symphony_keyboard();
#endif
	if (READ_ONCE(symphony_tty)) {
		byte = IS_ENABLED(CONFIG_SYMPHONY_CONSOLE_ASCII32) ? symphony_tty_arrow(event) : 0;
		if (byte) {
			const unsigned char sequence[] = { '\033', '[', byte };

			if (tty_buffer_request_room(&symphony_port, sizeof(sequence)) ==
			    sizeof(sequence) && tty_insert_flip_string(&symphony_port, sequence,
								       sizeof(sequence)))
				tty_flip_buffer_push(&symphony_port);
		} else {
			byte = symphony_tty_key_mods(event, &shift_down, &ctrl_down);
			if (byte && tty_insert_flip_char(&symphony_port, byte, TTY_NORMAL))
				tty_flip_buffer_push(&symphony_port);
		}
	}
	irq_exit();
}

static int __init symphony_tty_init(void)
{
	struct tty_driver *driver;
	int result;

	driver = tty_alloc_driver(1, TTY_DRIVER_REAL_RAW);
	if (IS_ERR(driver))
		return PTR_ERR(driver);
	tty_port_init(&symphony_port);
	symphony_port.ops = &symphony_port_ops;
	driver->driver_name = "symphony";
	driver->name = "ttySY";
	driver->type = TTY_DRIVER_TYPE_SERIAL;
	driver->subtype = SERIAL_TYPE_NORMAL;
	driver->init_termios = tty_std_termios;
	driver->init_termios.c_cflag |= CLOCAL;
	tty_set_operations(driver, &symphony_tty_ops);
	tty_port_link_device(&symphony_port, driver, 0);
	result = tty_register_driver(driver);
	if (result) {
		tty_port_destroy(&symphony_port);
		tty_driver_kref_put(driver);
		return result;
	}
	WRITE_ONCE(symphony_tty, driver);
#ifdef CONFIG_MMU
	/* Listen to key_down (bit 0) and key_up (bit 1) for Shift tracking. */
	symphony_set_events(3);
#endif
	return 0;
}
device_initcall(symphony_tty_init);
