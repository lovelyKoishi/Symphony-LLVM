/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_ELF_H
#define _ASM_SYMPHONY_ELF_H

/* Object layout for kernel ELF metadata. */
#define EM_SYMPHONY		0x5359
#define ELF_ARCH		EM_SYMPHONY
#define ELF_CLASS		ELFCLASS32
#define ELF_DATA		ELFDATA2MSB
#define ELF_EXEC_PAGESIZE	4096
#define ELF_ET_DYN_BASE		(TASK_SIZE / 3 * 2)
#define ELF_HWCAP		(0)
#define ELF_PLATFORM		("symphony")
#define ELF_CORE_EFLAGS		0
#define elf_check_arch(x)	((x)->e_machine == EM_SYMPHONY)

#ifndef __ASSEMBLY__
#include <asm/ptrace.h>

typedef struct user_regs_struct elf_gregset_t;
typedef struct { } elf_fpregset_t;

static inline void symphony_copy_core_regs(elf_gregset_t *dest,
					  const struct pt_regs *regs)
{
	unsigned int i;

	for (i = 0; i < 13; ++i)
		dest->r[i] = regs->frame.r13_to_r1[12 - i];
	dest->sp = regs->frame.usp;
	dest->pc = regs->frame.epc;
	dest->flags = regs->frame.flags;
}

#define ELF_CORE_COPY_REGS(dest, regs) symphony_copy_core_regs(&(dest), (regs));
#define ELF_CORE_COPY_FPREGS(task, dest) 0
#endif

#endif
