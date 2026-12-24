/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_PGTABLE_H
#define _ASM_SYMPHONY_PGTABLE_H

#include <asm/page.h>

#ifdef CONFIG_MMU

#include <asm-generic/pgtable-nopmd.h>

/* Two-level 32-bit paging: 10-bit PGD x 10-bit PTE x 12-bit offset = 4 GiB */
#define PGDIR_SHIFT		22
#define PGDIR_SIZE		(1UL << PGDIR_SHIFT)
#define PGDIR_MASK		(~(PGDIR_SIZE - 1))

#define PTRS_PER_PGD		1024
#define PTRS_PER_PTE		1024
#define USER_PTRS_PER_PGD	(TASK_SIZE / PGDIR_SIZE)

/* PTE bits matching Symphony MMU v1 TLB_ENTRY[23:0]:
 *   [19:0]  PPN (up to 4 GiB physical RAM)
 *   [20]    R (read)
 *   [21]    W (write)
 *   [22]    X (exec)
 *   [23]    U (user)
 *   [24]    PRESENT (software)
 *   [25]    ACCESSED / young (software)
 *   [26]    DIRTY (software)
 *   [27]    GLOBAL / kernel (software)
 */
#define _PAGE_PFN_MASK		0x000FFFFFUL
#define _PAGE_READ		(1UL << 20)
#define _PAGE_WRITE		(1UL << 21)
#define _PAGE_EXEC		(1UL << 22)
#define _PAGE_USER		(1UL << 23)
#define _PAGE_PRESENT		(1UL << 24)
#define _PAGE_ACCESSED		(1UL << 25)
#define _PAGE_DIRTY		(1UL << 26)
#define _PAGE_GLOBAL		(1UL << 27)
#define _PAGE_CHG_MASK		(_PAGE_PFN_MASK | _PAGE_ACCESSED | _PAGE_DIRTY)

#define PAGE_NONE		__pgprot(_PAGE_PRESENT | _PAGE_ACCESSED)
#define PAGE_SHARED		__pgprot(_PAGE_PRESENT | _PAGE_USER | _PAGE_READ | _PAGE_WRITE | _PAGE_ACCESSED)
#define PAGE_SHARED_EXEC	__pgprot(_PAGE_PRESENT | _PAGE_USER | _PAGE_READ | _PAGE_WRITE | _PAGE_EXEC | _PAGE_ACCESSED)
#define PAGE_COPY		__pgprot(_PAGE_PRESENT | _PAGE_USER | _PAGE_READ | _PAGE_ACCESSED)
#define PAGE_COPY_EXEC		__pgprot(_PAGE_PRESENT | _PAGE_USER | _PAGE_READ | _PAGE_EXEC | _PAGE_ACCESSED)
#define PAGE_READONLY		__pgprot(_PAGE_PRESENT | _PAGE_USER | _PAGE_READ | _PAGE_ACCESSED)
#define PAGE_READONLY_EXEC	__pgprot(_PAGE_PRESENT | _PAGE_USER | _PAGE_READ | _PAGE_EXEC | _PAGE_ACCESSED)
#define PAGE_KERNEL		__pgprot(_PAGE_PRESENT | _PAGE_GLOBAL | _PAGE_READ | _PAGE_WRITE | _PAGE_ACCESSED | _PAGE_DIRTY)
#define PAGE_KERNEL_EXEC	__pgprot(_PAGE_PRESENT | _PAGE_GLOBAL | _PAGE_READ | _PAGE_WRITE | _PAGE_EXEC | _PAGE_ACCESSED | _PAGE_DIRTY)
#define PAGE_KERNEL_RO		__pgprot(_PAGE_PRESENT | _PAGE_GLOBAL | _PAGE_READ | _PAGE_ACCESSED)

#define __P000	PAGE_NONE
#define __P001	PAGE_READONLY
#define __P010	PAGE_COPY
#define __P011	PAGE_COPY
#define __P100	PAGE_READONLY_EXEC
#define __P101	PAGE_READONLY_EXEC
#define __P110	PAGE_COPY_EXEC
#define __P111	PAGE_COPY_EXEC

#define __S000	PAGE_NONE
#define __S001	PAGE_READONLY
#define __S010	PAGE_SHARED
#define __S011	PAGE_SHARED
#define __S100	PAGE_READONLY_EXEC
#define __S101	PAGE_READONLY_EXEC
#define __S110	PAGE_SHARED_EXEC
#define __S111	PAGE_SHARED_EXEC

#ifndef __ASSEMBLY__
#include <linux/mm_types.h>
#include <asm/tlbflush.h>

extern pgd_t swapper_pg_dir[PTRS_PER_PGD];

#define pte_ERROR(e) \
	pr_err("%s:%d: bad pte %08lx.\n", __FILE__, __LINE__, pte_val(e))
#define pgd_ERROR(e) \
	pr_err("%s:%d: bad pgd %08lx.\n", __FILE__, __LINE__, pgd_val(e))

static inline int pte_none(pte_t pte)		{ return !pte_val(pte); }
static inline int pte_present(pte_t pte)	{ return !!(pte_val(pte) & _PAGE_PRESENT); }
static inline int pte_write(pte_t pte)		{ return !!(pte_val(pte) & _PAGE_WRITE); }
static inline int pte_dirty(pte_t pte)		{ return !!(pte_val(pte) & _PAGE_DIRTY); }
static inline int pte_young(pte_t pte)		{ return !!(pte_val(pte) & _PAGE_ACCESSED); }

static inline pte_t pte_wrprotect(pte_t pte)	{ return __pte(pte_val(pte) & ~_PAGE_WRITE); }
static inline pte_t pte_mkwrite(pte_t pte)	{ return __pte(pte_val(pte) | _PAGE_WRITE); }
static inline pte_t pte_mkclean(pte_t pte)	{ return __pte(pte_val(pte) & ~_PAGE_DIRTY); }
static inline pte_t pte_mkdirty(pte_t pte)	{ return __pte(pte_val(pte) | _PAGE_DIRTY); }
static inline pte_t pte_mkold(pte_t pte)	{ return __pte(pte_val(pte) & ~_PAGE_ACCESSED); }
static inline pte_t pte_mkyoung(pte_t pte)	{ return __pte(pte_val(pte) | _PAGE_ACCESSED); }
static inline pte_t pte_modify(pte_t pte, pgprot_t newprot)
{
	return __pte((pte_val(pte) & _PAGE_CHG_MASK) |
		     (pgprot_val(newprot) & ~_PAGE_CHG_MASK));
}

static inline unsigned long pte_pfn(pte_t pte)	{ return pte_val(pte) & _PAGE_PFN_MASK; }
static inline pte_t pfn_pte(unsigned long pfn, pgprot_t prot)
{
	return __pte((pfn & _PAGE_PFN_MASK) | (pgprot_val(prot) & ~_PAGE_PFN_MASK));
}
#define mk_pte(page, prot)	pfn_pte(page_to_pfn(page), (prot))
#define pte_page(x)		pfn_to_page(pte_pfn(x))

static inline void set_pte(pte_t *ptep, pte_t pteval)
{
	*ptep = pteval;
}

static inline void set_pte_at(struct mm_struct *mm, unsigned long addr,
			      pte_t *ptep, pte_t pteval)
{
	set_pte(ptep, pteval);
}

static inline void pte_clear(struct mm_struct *mm, unsigned long addr, pte_t *ptep)
{
	set_pte_at(mm, addr, ptep, __pte(0));
}

/* PMD is folded into PGD (2-level paging): pmd_val stores physical address of PTE page | _PAGE_PRESENT */
static inline void set_pmd(pmd_t *pmdp, pmd_t pmdval)
{
	*pmdp = pmdval;
}

static inline int pmd_none(pmd_t pmd)		{ return !pmd_val(pmd); }
static inline int pmd_present(pmd_t pmd)	{ return !!(pmd_val(pmd) & _PAGE_PRESENT); }
static inline int pmd_bad(pmd_t pmd)		{ return !(pmd_val(pmd) & _PAGE_PRESENT); }
static inline void pmd_clear(pmd_t *pmdp)	{ set_pmd(pmdp, __pmd(0)); }

static inline unsigned long pmd_page_vaddr(pmd_t pmd)
{
	return (unsigned long)__va(pmd_val(pmd) & PAGE_MASK);
}

static inline struct page *pmd_page(pmd_t pmd)
{
	return virt_to_page(pmd_page_vaddr(pmd));
}

#define pte_offset_kernel(dir, addr) \
	((pte_t *)pmd_page_vaddr(*(dir)) + (((addr) >> PAGE_SHIFT) & (PTRS_PER_PTE - 1)))

#define pmd_pfn(pmd)		((pmd_val(pmd) & PAGE_MASK) >> PAGE_SHIFT)

static inline void update_mmu_cache(struct vm_area_struct *vma,
				    unsigned long address, pte_t *ptep)
{
	symphony_update_tlb(vma->vm_mm, address, *ptep);
}

#define kern_addr_valid(addr)	(1)
#define io_remap_pfn_range(vma, vaddr, pfn, size, prot) \
	remap_pfn_range(vma, vaddr, pfn, size, prot)

/* Swap entries unused (CONFIG_ARCH_NO_SWAP=y) */
#define __swp_type(x)		(0)
#define __swp_offset(x)		(0)
#define __swp_entry(type, off)	((swp_entry_t) { 0 })
#define __pte_to_swp_entry(pte)	((swp_entry_t) { 0 })
#define __swp_entry_to_pte(x)	(__pte(0))

void __init paging_init(void);

#endif /* !__ASSEMBLY__ */

#else /* !CONFIG_MMU */

#include <asm-generic/pgtable-nopud.h>

/* A flat physical address space has no hardware page tables. */
#define PAGE_KERNEL	__pgprot(0)
#define swapper_pg_dir	((pgd_t *)0)

#endif /* CONFIG_MMU */

#endif
