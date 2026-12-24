/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_MMU_CONTEXT_H
#define _ASM_SYMPHONY_MMU_CONTEXT_H

#include <asm/current.h>

struct mm_struct;

#ifdef CONFIG_MMU
#include <asm/tlbflush.h>

void symphony_switch_mm(struct mm_struct *prev, struct mm_struct *next);

static inline void switch_mm(struct mm_struct *prev, struct mm_struct *next,
			     struct task_struct *task)
{
	symphony_switch_mm(prev, next);
}

#define init_new_context init_new_context
static inline int init_new_context(struct task_struct *tsk, struct mm_struct *mm)
{
	mm->context.asid = 0;
	return 0;
}

#define activate_mm(prev, next)		switch_mm((prev), (next), current)
#else
static inline void switch_mm(struct mm_struct *prev, struct mm_struct *next,
			     struct task_struct *task)
{
	/* All tasks use the same physical addresses. */
}
#endif

#include <asm-generic/mm_hooks.h>
#include <asm-generic/mmu_context.h>

#endif
