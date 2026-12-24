/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ASM_SYMPHONY_TIMER_H
#define _ASM_SYMPHONY_TIMER_H

#define SYMPHONY_TIMER_SHIFT	20
#define SYMPHONY_TIMER_TICK_NS	(1UL << SYMPHONY_TIMER_SHIFT)
#define SYMPHONY_NS_PER_SEC	1000000000UL

static inline unsigned long symphony_periodic_ticks(unsigned long *phase,
						    unsigned long hz)
{
	unsigned long divisor = hz * SYMPHONY_TIMER_TICK_NS;
	unsigned long ticks = SYMPHONY_NS_PER_SEC / divisor;

	*phase += SYMPHONY_NS_PER_SEC % divisor;
	if (*phase >= divisor) {
		*phase -= divisor;
		++ticks;
	}
	return ticks;
}

struct pt_regs;
void symphony_timer_interrupt(struct pt_regs *regs);

#endif
