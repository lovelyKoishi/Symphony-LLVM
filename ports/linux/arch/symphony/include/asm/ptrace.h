/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_PTRACE_H
#define _ASM_SYMPHONY_PTRACE_H

#include <uapi/asm/ptrace.h>
#include <asm/entry.h>
#include <asm/thread_info.h>

struct pt_regs {
	struct symphony_trap_frame frame;
	/* Set by the entry path from the software execution mode. */
	unsigned long from_user;
	long orig_r1;
} __attribute__((aligned(8)));

#define user_mode(regs)		((regs)->from_user != 0)
#define instruction_pointer(regs)	((regs)->frame.epc)
#define instruction_pointer_set(regs, ip)	((regs)->frame.epc = (ip))
#define profile_pc(regs)		instruction_pointer(regs)
#define user_stack_pointer(regs)	((regs)->frame.usp)
#define regs_return_value(regs)		((regs)->frame.r13_to_r1[12])
#define regs_thread_pointer(regs)	((regs)->frame.r13_to_r1[4])

#define task_pt_regs(task) ((struct pt_regs *)((unsigned long)(task)->stack + THREAD_SIZE) - 1)
#define current_pt_regs()	task_pt_regs(current)

void show_regs(struct pt_regs *regs);
void symphony_user_return_work(struct pt_regs *regs);

#endif
