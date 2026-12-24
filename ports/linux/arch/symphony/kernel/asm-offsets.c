// SPDX-License-Identifier: GPL-2.0-only
#include <linux/kbuild.h>
#include <linux/stddef.h>
#include <asm/ptrace.h>

int main(void)
{
	OFFSET(SYM_FRAME_USP, symphony_trap_frame, usp);
	OFFSET(SYM_FRAME_EPC, symphony_trap_frame, epc);
	OFFSET(SYM_FRAME_FLAGS, symphony_trap_frame, flags);
	OFFSET(SYM_FRAME_R1, symphony_trap_frame, r13_to_r1[12]);
	DEFINE(SYM_FRAME_SIZE, sizeof(struct symphony_trap_frame));
	OFFSET(SYM_PT_FROM_USER, pt_regs, from_user);
	OFFSET(SYM_PT_ORIG_R1, pt_regs, orig_r1);
	DEFINE(SYM_PT_SIZE, sizeof(struct pt_regs));
	return 0;
}
