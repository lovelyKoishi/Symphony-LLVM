/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_UACCESS_H
#define _ASM_SYMPHONY_UACCESS_H

#ifdef CONFIG_MMU
#include <asm/processor.h>

#define access_ok(addr, size) ({					\
	unsigned long __a = (unsigned long)(addr);			\
	unsigned long __s = (unsigned long)(size);			\
	(__a < TASK_SIZE) && (__s <= TASK_SIZE - __a);			\
})
#endif

#include <asm-generic/uaccess.h>

#endif
