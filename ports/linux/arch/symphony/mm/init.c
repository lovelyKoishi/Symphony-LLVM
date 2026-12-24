// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/mm.h>
#include <asm/page.h>
#include <asm/pgtable.h>
#include <asm/tlbflush.h>

pgd_t swapper_pg_dir[PTRS_PER_PGD] __aligned(PAGE_SIZE);
unsigned long empty_zero_page[PAGE_SIZE / sizeof(unsigned long)] __aligned(PAGE_SIZE);

void __init paging_init(void)
{
	unsigned long zone_limits[MAX_NR_ZONES] = { 0 };

	memset(swapper_pg_dir, 0, sizeof(swapper_pg_dir));
	memset(empty_zero_page, 0, sizeof(empty_zero_page));
	flush_tlb_all();
	symphony_write_asid(0);

	zone_limits[ZONE_NORMAL] = max_low_pfn;
	free_area_init(zone_limits);
}

pgprot_t vm_get_page_prot(unsigned long vm_flags)
{
	unsigned long prot = _PAGE_PRESENT | _PAGE_USER;

	if (!(vm_flags & (VM_READ | VM_WRITE | VM_EXEC)))
		return PAGE_NONE;

	prot |= _PAGE_ACCESSED;
	if (vm_flags & VM_READ)
		prot |= _PAGE_READ;
	if (vm_flags & VM_EXEC)
		prot |= _PAGE_EXEC | _PAGE_READ;
	if (vm_flags & VM_WRITE) {
		prot |= _PAGE_READ;
		if (vm_flags & VM_SHARED)
			prot |= _PAGE_WRITE | _PAGE_DIRTY;
	}
	return __pgprot(prot);
}
