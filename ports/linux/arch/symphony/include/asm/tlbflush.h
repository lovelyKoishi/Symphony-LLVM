/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_TLBFLUSH_H
#define _ASM_SYMPHONY_TLBFLUSH_H

#ifdef CONFIG_MMU

#include <linux/mm_types.h>

unsigned int symphony_read_badaddr(void);
void symphony_write_asid(unsigned int asid);
void symphony_tlb_write(unsigned int idx, unsigned int tag, unsigned int entry);

void symphony_update_tlb(struct mm_struct *mm, unsigned long addr, pte_t pte);
void flush_tlb_all(void);
void flush_tlb_mm(struct mm_struct *mm);
void flush_tlb_page(struct vm_area_struct *vma, unsigned long addr);
void flush_tlb_range(struct vm_area_struct *vma, unsigned long start,
		     unsigned long end);
void flush_tlb_kernel_range(unsigned long start, unsigned long end);

#else
#include <asm-generic/tlbflush.h>
#endif

#endif
