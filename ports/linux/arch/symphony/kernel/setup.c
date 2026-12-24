// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/memblock.h>
#include <linux/mm.h>
#include <linux/panic.h>
#include <linux/pfn.h>
#include <linux/seq_file.h>
#include <linux/sizes.h>
#include <asm/page.h>
#include <asm/pgtable.h>
#include <asm/sections.h>
#include <asm/text_console.h>
#include "console.h"

unsigned long memory_start;
unsigned long memory_end;
#ifndef CONFIG_MMU
void *symphony_zero_page;
#endif

void __init setup_arch(char **cmdline)
{
	const unsigned long framebuffer_size = PAGE_ALIGN(SYMPHONY_TEXT_BYTES);
	unsigned long framebuffer;

#ifdef CONFIG_MMU
	memory_start = PAGE_ALIGN(__pa(_end));
#else
	memory_start = PAGE_ALIGN((unsigned long)_end);
#endif
	memory_end = CONFIG_SYMPHONY_RAM_MIB * (unsigned long)SZ_1M;
	framebuffer = memory_end - framebuffer_size;
	if (memory_start >= framebuffer)
		panic("Symphony: kernel and reserved RAM exceed installed RAM");

	if (memblock_add(0, memory_end) || memblock_reserve(0, memory_start) ||
	    memblock_reserve(framebuffer, framebuffer_size))
		panic("Symphony: failed to register boot memory");
	symphony_register_boot_console(framebuffer);
#ifndef CONFIG_MMU
	symphony_zero_page = memblock_alloc(PAGE_SIZE, PAGE_SIZE);
	if (!symphony_zero_page)
		panic("Symphony: failed to allocate the shared zero page");
#endif

	*cmdline = boot_command_line;
	min_low_pfn = 0;
	max_pfn = max_low_pfn = PFN_DOWN(memory_end);
	set_max_mapnr(max_low_pfn);
	high_memory = __va(memory_end);
#ifdef CONFIG_MMU
	/* Keep user stack in TLB indices 768..1023 so direct-mapped unified TLB never livelocks with text. */
	randomize_va_space = 0;
	paging_init();
#else
	{
		unsigned long zone_limits[MAX_NR_ZONES] = { 0 };

		zone_limits[ZONE_NORMAL] = max_low_pfn;
		free_area_init(zone_limits);
	}
#endif
}

void __init mem_init(void)
{
	memblock_free_all();
}

#ifdef CONFIG_PROC_FS
static void *symphony_cpuinfo_start(struct seq_file *file, loff_t *pos)
{
	return *pos == 0 ? SEQ_START_TOKEN : NULL;
}

static void *symphony_cpuinfo_next(struct seq_file *file, void *entry,
				  loff_t *pos)
{
	++*pos;
	return NULL;
}

static void symphony_cpuinfo_stop(struct seq_file *file, void *entry)
{
}

static int symphony_cpuinfo_show(struct seq_file *file, void *entry)
{
	seq_puts(file, "processor\t: 0\nmodel name\t: Symphony\n");
	return 0;
}

const struct seq_operations cpuinfo_op = {
	.start = symphony_cpuinfo_start,
	.next = symphony_cpuinfo_next,
	.stop = symphony_cpuinfo_stop,
	.show = symphony_cpuinfo_show,
};
#endif
