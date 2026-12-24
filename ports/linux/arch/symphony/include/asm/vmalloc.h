/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_VMALLOC_H
#define _ASM_SYMPHONY_VMALLOC_H

#ifdef CONFIG_MMU
#define VMALLOC_START	0x60000000UL
#define VMALLOC_END	0x7F000000UL
#else
/* The NOMMU allocator needs no virtual mapping helpers. */
#define VMALLOC_START	0UL
#define VMALLOC_END	(~0UL)
#endif

#endif
