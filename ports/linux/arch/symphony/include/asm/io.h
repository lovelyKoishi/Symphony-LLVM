/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_IO_H
#define _ASM_SYMPHONY_IO_H

#include <linux/types.h>
#include <asm/page.h>

#ifdef CONFIG_MMU
#define ioremap ioremap
static inline void __iomem *ioremap(phys_addr_t offset, size_t size)
{
	if (offset >= 0xFFFF0000UL)
		return (void __iomem *)(unsigned long)offset;
	return (void __iomem *)__va(offset);
}

#define iounmap iounmap
static inline void iounmap(volatile void __iomem *addr)
{
}
#endif

#include <asm-generic/io.h>

#endif
