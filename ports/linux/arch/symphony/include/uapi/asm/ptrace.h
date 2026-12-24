/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef _UAPI_ASM_SYMPHONY_PTRACE_H
#define _UAPI_ASM_SYMPHONY_PTRACE_H

#include <linux/types.h>

struct user_regs_struct {
	__u32 r[13];	/* r1 through r13 */
	__u32 sp;
	__u32 pc;
	__u32 flags;
};

#endif
