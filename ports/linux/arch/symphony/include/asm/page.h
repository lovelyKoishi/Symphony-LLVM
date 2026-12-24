/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_PAGE_H
#define _ASM_SYMPHONY_PAGE_H

#ifdef CONFIG_MMU

#include <linux/const.h>

#define PAGE_SHIFT	12
#define PAGE_SIZE	(_AC(1, UL) << PAGE_SHIFT)
#define PAGE_MASK	(~(PAGE_SIZE - 1))

#define PAGE_OFFSET	_AC(0x80000000, UL)
#define ARCH_PFN_OFFSET	0UL

#ifndef __ASSEMBLY__
#include <linux/string.h>

typedef struct { unsigned long pte; } pte_t;
typedef struct { unsigned long pgd; } pgd_t;
typedef struct { unsigned long pgprot; } pgprot_t;
typedef struct page *pgtable_t;

#define pte_val(x)	((x).pte)
#define pgd_val(x)	((x).pgd)
#define pgprot_val(x)	((x).pgprot)

#define __pte(x)	((pte_t) { (x) })
#define __pgd(x)	((pgd_t) { (x) })
#define __pgprot(x)	((pgprot_t) { (x) })

#define __pa(x)		((unsigned long)(x) - PAGE_OFFSET)
#define __va(x)		((void *)((unsigned long)(x) + PAGE_OFFSET))

#define phys_to_pfn(paddr)	((unsigned long)(paddr) >> PAGE_SHIFT)
#define pfn_to_phys(pfn)	((phys_addr_t)(pfn) << PAGE_SHIFT)
#define virt_to_pfn(kaddr)	(__pa(kaddr) >> PAGE_SHIFT)
#define pfn_to_virt(pfn)	__va((pfn) << PAGE_SHIFT)

#define virt_to_page(kaddr)	pfn_to_page(virt_to_pfn(kaddr))
#define page_to_virt(page)	pfn_to_virt(page_to_pfn(page))
#define page_to_phys(page)	pfn_to_phys(page_to_pfn(page))

extern unsigned long max_low_pfn;
#define pfn_valid(pfn)		((pfn) < max_low_pfn)
#define virt_addr_valid(kaddr)	((unsigned long)(kaddr) >= PAGE_OFFSET && \
				 virt_to_pfn(kaddr) < max_low_pfn)

extern unsigned long empty_zero_page[PAGE_SIZE / sizeof(unsigned long)];
#define ZERO_PAGE(vaddr)	virt_to_page(empty_zero_page)

static inline void clear_page(void *page)
{
	memset(page, 0, PAGE_SIZE);
}

static inline void copy_page(void *to, void *from)
{
	memcpy(to, from, PAGE_SIZE);
}

#define clear_user_page(page, vaddr, pg)	clear_page(page)
#define copy_user_page(to, from, vaddr, pg)	copy_page(to, from)

#define VM_DATA_DEFAULT_FLAGS	VM_DATA_FLAGS_TSK_EXEC

#include <asm-generic/memory_model.h>
#include <asm-generic/getorder.h>

#endif /* !__ASSEMBLY__ */

#else /* !CONFIG_MMU */

#include <asm-generic/page.h>

#ifndef __ASSEMBLY__
extern void *symphony_zero_page;
#define ZERO_PAGE(vaddr) virt_to_page(symphony_zero_page)
#endif

#endif /* CONFIG_MMU */

#endif
