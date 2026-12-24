/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_PGALLOC_H
#define _ASM_SYMPHONY_PGALLOC_H

#ifdef CONFIG_MMU

#include <linux/mm.h>
#include <linux/slab.h>
#include <asm/pgtable.h>

#define __HAVE_ARCH_PGD_FREE
#include <asm-generic/pgalloc.h>

static inline pgd_t *pgd_alloc(struct mm_struct *mm)
{
	pgd_t *pgd = (pgd_t *)__get_free_page(GFP_KERNEL | __GFP_ZERO);

	if (pgd) {
		/* Share kernel vmalloc/KSEG top-level entries with swapper_pg_dir */
		memcpy(pgd + USER_PTRS_PER_PGD,
		       swapper_pg_dir + USER_PTRS_PER_PGD,
		       (PTRS_PER_PGD - USER_PTRS_PER_PGD) * sizeof(pgd_t));
	}
	return pgd;
}

static inline void pgd_free(struct mm_struct *mm, pgd_t *pgd)
{
	free_page((unsigned long)pgd);
}

static inline void pmd_populate_kernel(struct mm_struct *mm, pmd_t *pmdp,
				       pte_t *ptep)
{
	set_pmd(pmdp, __pmd((__pa(ptep) & PAGE_MASK) | _PAGE_PRESENT));
}

static inline void pmd_populate(struct mm_struct *mm, pmd_t *pmdp,
				pgtable_t ptep)
{
	set_pmd(pmdp, __pmd((page_to_phys(ptep) & PAGE_MASK) | _PAGE_PRESENT));
}

#define __pte_free_tlb(tlb, pte, addr)		\
do {						\
	pgtable_pte_page_dtor(pte);		\
	tlb_remove_page((tlb), (pte));		\
} while (0)

#endif /* CONFIG_MMU */
#endif
