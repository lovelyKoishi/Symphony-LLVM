/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_PROCESSOR_H
#define _ASM_SYMPHONY_PROCESSOR_H

#include <linux/compiler.h>
#include <asm/ptrace.h>

#ifdef CONFIG_MMU
#define TASK_SIZE		0x60000000UL
/* Place mmap/TLS at TLB indices 512..767, disjoint from text/data (16..511) and stack (768..1023). */
#define TASK_UNMAPPED_BASE	0x20200000UL
#else
#define TASK_SIZE		(~0UL)
#define TASK_UNMAPPED_BASE	0
#endif

#define STACK_TOP		TASK_SIZE
#define STACK_TOP_MAX		STACK_TOP
#define KSTK_ESP(task)		user_stack_pointer(task_pt_regs(task))
#define KSTK_EIP(task)		instruction_pointer(task_pt_regs(task))

struct thread_struct {
	unsigned long ksp;
	int (*start)(void *);
	void *start_arg;
};

struct task_struct;
unsigned long __get_wchan(struct task_struct *task);
void start_thread(struct pt_regs *regs, unsigned long pc, unsigned long sp);

#define INIT_THREAD { .ksp = (unsigned long)init_stack + THREAD_SIZE }

static inline void cpu_relax(void)
{
	barrier();
}

#endif
