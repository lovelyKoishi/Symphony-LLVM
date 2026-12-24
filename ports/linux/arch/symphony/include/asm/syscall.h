/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_SYSCALL_H
#define _ASM_SYMPHONY_SYSCALL_H

#include <linux/err.h>
#include <asm/ptrace.h>

struct task_struct;
long symphony_rt_sigreturn(void);

static inline int syscall_get_nr(struct task_struct *task, struct pt_regs *regs)
{
	return regs->orig_r1;
}

static inline void syscall_rollback(struct task_struct *task, struct pt_regs *regs)
{
	regs_return_value(regs) = regs->orig_r1;
}

static inline long syscall_get_error(struct task_struct *task, struct pt_regs *regs)
{
	unsigned long value = regs_return_value(regs);

	return IS_ERR_VALUE(value) ? (long)value : 0;
}

static inline long syscall_get_return_value(struct task_struct *task,
					    struct pt_regs *regs)
{
	return regs_return_value(regs);
}

static inline void syscall_set_return_value(struct task_struct *task,
					    struct pt_regs *regs,
					    int error, long value)
{
	regs_return_value(regs) = error ? error : value;
}

static inline void syscall_get_arguments(struct task_struct *task,
					 struct pt_regs *regs,
					 unsigned long *args)
{
	unsigned int i;

	for (i = 0; i < 6; ++i)
		args[i] = regs->frame.r13_to_r1[11 - i];
}

static inline int syscall_get_arch(struct task_struct *task)
{
	/* Symphony has no assigned ELF machine identifier. */
	return 0;
}

#endif
