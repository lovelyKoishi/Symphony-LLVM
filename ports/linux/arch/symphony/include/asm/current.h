/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_CURRENT_H
#define _ASM_SYMPHONY_CURRENT_H

#include <asm/rwonce.h>

struct task_struct;
extern struct task_struct *symphony_current_task;

#define current READ_ONCE(symphony_current_task)

#endif
