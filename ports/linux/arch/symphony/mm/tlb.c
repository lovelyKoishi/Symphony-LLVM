// SPDX-License-Identifier: GPL-2.0-only
#include <linux/mm.h>
#include <linux/sched.h>
#include <asm/mmu_context.h>
#include <asm/pgtable.h>
#include <asm/tlbflush.h>

#define SYMPHONY_TLB_SIZE	1024U

static unsigned int next_asid = 1;

void flush_tlb_all(void)
{
	unsigned int i;

	for (i = 0; i < SYMPHONY_TLB_SIZE; ++i)
		symphony_tlb_write(i, 0, 0);
}

void flush_tlb_mm(struct mm_struct *mm)
{
	flush_tlb_all();
}

void flush_tlb_page(struct vm_area_struct *vma, unsigned long addr)
{
	unsigned int idx = (unsigned int)((addr >> PAGE_SHIFT) & (SYMPHONY_TLB_SIZE - 1));

	symphony_tlb_write(idx, 0, 0);
}

void flush_tlb_range(struct vm_area_struct *vma, unsigned long start,
		     unsigned long end)
{
	unsigned long addr;

	if (end - start >= (unsigned long)SYMPHONY_TLB_SIZE * PAGE_SIZE) {
		flush_tlb_all();
		return;
	}
	for (addr = start & PAGE_MASK; addr < end; addr += PAGE_SIZE)
		symphony_tlb_write((unsigned int)((addr >> PAGE_SHIFT) & (SYMPHONY_TLB_SIZE - 1)), 0, 0);
}

void flush_tlb_kernel_range(unsigned long start, unsigned long end)
{
	flush_tlb_range(NULL, start, end);
}

void symphony_update_tlb(struct mm_struct *mm, unsigned long addr, pte_t pte)
{
	unsigned int idx, asid, tag, entry;

	if (addr >= PAGE_OFFSET)
		return;
	idx = (unsigned int)((addr >> PAGE_SHIFT) & (SYMPHONY_TLB_SIZE - 1));
	if (!pte_present(pte)) {
		symphony_tlb_write(idx, 0, 0);
		return;
	}
	if (!mm || mm == &init_mm) {
		tag = (1U << 31) | (1U << 30) | (unsigned int)((addr >> 22) & 0x1FFU);
	} else {
		asid = mm->context.asid & 0xFFU;
		tag = (1U << 31) | (asid << 9) | (unsigned int)((addr >> 22) & 0x1FFU);
	}
	entry = (unsigned int)(pte_val(pte) & 0x00FFFFFFUL);
	symphony_tlb_write(idx, tag, entry);
}

void symphony_switch_mm(struct mm_struct *prev, struct mm_struct *next)
{
	if (!next || next == &init_mm) {
		symphony_write_asid(0);
		return;
	}
	if (next->context.asid == 0) {
		if (next_asid > 255) {
			flush_tlb_all();
			next_asid = 1;
		}
		next->context.asid = next_asid++;
	}
	symphony_write_asid(next->context.asid);
}
