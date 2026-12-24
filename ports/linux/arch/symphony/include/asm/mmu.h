/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_MMU_H
#define _ASM_SYMPHONY_MMU_H

#ifdef CONFIG_MMU
typedef struct {
	unsigned int asid;
} mm_context_t;
#else
#include <asm-generic/mmu.h>
#endif

#endif
