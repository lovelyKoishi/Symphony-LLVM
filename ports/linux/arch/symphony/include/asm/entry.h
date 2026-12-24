/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_ENTRY_H
#define _ASM_SYMPHONY_ENTRY_H

#ifndef __ASSEMBLY__
/* Match the push order at the fixed exception vector. */
struct symphony_trap_frame {
	unsigned long usp;
	unsigned long epc;
	unsigned long flags;
	unsigned long r13_to_r1[13];
};

struct symphony_switch_frame {
	unsigned long resume_pc;
	unsigned long frame_pointer;
	unsigned long return_pc;
};

static inline unsigned long symphony_initial_ksp(void *stack_top,
						 unsigned long resume_pc)
{
	struct symphony_switch_frame *frame = stack_top;

	--frame;
	frame->resume_pc = resume_pc;
	frame->frame_pointer = 0;
	frame->return_pc = 0;
	return (unsigned long)frame;
}
#endif

#endif
