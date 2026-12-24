// SPDX-License-Identifier: GPL-2.0-only
#include <linux/mm.h>
#include <linux/panic.h>
#include <linux/sched/signal.h>
#include <linux/uaccess.h>
#include <asm/pgtable.h>
#include <asm/ptrace.h>
#include <asm/tlbflush.h>

#define CAUSE_ITLB_FAULT	4U
#define CAUSE_DTLB_LOAD_FAULT	5U
#define CAUSE_DTLB_STORE_FAULT	6U
#define CAUSE_PRIV_FAULT	7U

static pte_t *walk_pte(struct mm_struct *mm, unsigned long addr)
{
	pgd_t *pgd = pgd_offset(mm, addr);
	p4d_t *p4d;
	pud_t *pud;
	pmd_t *pmd;

	if (pgd_none(*pgd) || pgd_bad(*pgd))
		return NULL;
	p4d = p4d_offset(pgd, addr);
	pud = pud_offset(p4d, addr);
	pmd = pmd_offset(pud, addr);
	if (pmd_none(*pmd) || pmd_bad(*pmd))
		return NULL;
	return pte_offset_kernel(pmd, addr);
}

void symphony_do_page_fault(struct pt_regs *regs, unsigned int cause)
{
	unsigned long addr = symphony_read_badaddr();
	struct mm_struct *mm = (addr >= TASK_SIZE) ? &init_mm : current->mm;
	struct vm_area_struct *vma;
	unsigned int flags = FAULT_FLAG_DEFAULT;
	vm_fault_t fault;
	pte_t *ptep;
	unsigned long need_perm;

	if (cause == CAUSE_PRIV_FAULT) {
		if (user_mode(regs)) {
			pr_info("Symphony: user PRIV_FAULT pid=%d PC=%08lx SP=%08lx BADADDR=%08lx\n",
				current->pid, instruction_pointer(regs),
				user_stack_pointer(regs), addr);
			force_sig_fault(SIGSEGV, SEGV_ACCERR, (void __user *)addr);
			return;
		}
		panic("Symphony: kernel privilege fault at PC=%08lx BADADDR=%08lx",
		      instruction_pointer(regs), addr);
	}

	if (!mm)
		goto bad_area_nosemaphore;

	/* Fast path: if PTE is already present with required permissions, refill TLB directly. */
	need_perm = (cause == CAUSE_ITLB_FAULT) ? _PAGE_EXEC :
		    (cause == CAUSE_DTLB_STORE_FAULT) ? _PAGE_WRITE : _PAGE_READ;
	if (user_mode(regs))
		need_perm |= _PAGE_USER;

	ptep = walk_pte(mm, addr);
	if (ptep && pte_present(*ptep) &&
	    (pte_val(*ptep) & need_perm) == need_perm) {
		pte_t pte = pte_mkyoung(*ptep);
		if (cause == CAUSE_DTLB_STORE_FAULT)
			pte = pte_mkdirty(pte);
		set_pte_at(mm, addr, ptep, pte);
		symphony_update_tlb(mm, addr, pte);
		return;
	}

	if (addr >= TASK_SIZE)
		goto bad_area_nosemaphore;

	if (user_mode(regs))
		flags |= FAULT_FLAG_USER;
	if (cause == CAUSE_DTLB_STORE_FAULT)
		flags |= FAULT_FLAG_WRITE;
	if (cause == CAUSE_ITLB_FAULT)
		flags |= FAULT_FLAG_INSTRUCTION;

	mmap_read_lock(mm);
	vma = find_vma(mm, addr);
	if (!vma)
		goto bad_area;
	if (vma->vm_start > addr) {
		if (!(vma->vm_flags & VM_GROWSDOWN) || expand_downwards(vma, addr))
			goto bad_area;
	}

	if (cause == CAUSE_ITLB_FAULT && !(vma->vm_flags & VM_EXEC))
		goto bad_area;
	if (cause == CAUSE_DTLB_STORE_FAULT && !(vma->vm_flags & VM_WRITE))
		goto bad_area;
	if (cause == CAUSE_DTLB_LOAD_FAULT && !(vma->vm_flags & (VM_READ | VM_EXEC)))
		goto bad_area;

	fault = handle_mm_fault(vma, addr, flags, regs);
	mmap_read_unlock(mm);

	if (unlikely(fault & VM_FAULT_ERROR)) {
		if (fault & VM_FAULT_OOM) {
			pagefault_out_of_memory();
			return;
		}
		goto bad_area_nosemaphore;
	}

	ptep = walk_pte(mm, addr);
	if (ptep && pte_present(*ptep))
		symphony_update_tlb(mm, addr, *ptep);
	return;

bad_area:
	mmap_read_unlock(mm);
bad_area_nosemaphore:
	if (user_mode(regs)) {
		force_sig_fault(SIGSEGV, SEGV_MAPERR, (void __user *)addr);
		return;
	}
	panic("Symphony: unhandled kernel page fault cause=%u PC=%08lx BADADDR=%08lx",
	      cause, instruction_pointer(regs), addr);
}
