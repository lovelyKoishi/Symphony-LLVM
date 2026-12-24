/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_IRQFLAGS_H
#define _ASM_SYMPHONY_IRQFLAGS_H

#define SYMPHONY_STATUS_IE 1UL

unsigned long symphony_read_status(void);
void symphony_write_status(unsigned long status);

static inline unsigned long arch_local_save_flags(void)
{
	return symphony_read_status();
}

static inline int arch_irqs_disabled_flags(unsigned long flags)
{
	return !(flags & SYMPHONY_STATUS_IE);
}

static inline void arch_local_irq_disable(void)
{
	symphony_write_status(symphony_read_status() & ~SYMPHONY_STATUS_IE);
}

static inline void arch_local_irq_enable(void)
{
	symphony_write_status(symphony_read_status() | SYMPHONY_STATUS_IE);
}

static inline unsigned long arch_local_irq_save(void)
{
	unsigned long flags = symphony_read_status();

	symphony_write_status(flags & ~SYMPHONY_STATUS_IE);
	return flags;
}

static inline void arch_local_irq_restore(unsigned long flags)
{
	unsigned long status = symphony_read_status();

	symphony_write_status((status & ~SYMPHONY_STATUS_IE) |
			      (flags & SYMPHONY_STATUS_IE));
}

static inline int arch_irqs_disabled(void)
{
	return arch_irqs_disabled_flags(arch_local_save_flags());
}

#endif
