// SPDX-License-Identifier: GPL-2.0-only
#include <linux/clockchips.h>
#include <linux/delay.h>
#include <linux/hardirq.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/reboot.h>
#include <asm/irq_regs.h>
#include <asm/timer.h>

void symphony_out(unsigned int value);
void __init time_init(void);

static unsigned long timer_phase;

void __delay(unsigned long loops)
{
	while (loops--)
		cpu_relax();
}

void __const_udelay(unsigned long xloops)
{
	u64 loops = (u64)xloops * loops_per_jiffy * HZ;

	__delay((loops >> 32) + !!xloops);
}

void __udelay(unsigned long usecs)
{
	while (usecs >= 1000) {
		__const_udelay(1000 * 0x10c7UL);
		usecs -= 1000;
	}
	__const_udelay(usecs * 0x10c7UL);
}

void __ndelay(unsigned long nsecs)
{
	while (nsecs >= 1000000) {
		__const_udelay(1000000 * 5UL);
		nsecs -= 1000000;
	}
	__const_udelay(nsecs * 5UL);
}

static int symphony_timer_periodic(struct clock_event_device *device)
{
	timer_phase = 0;
	symphony_out(symphony_periodic_ticks(&timer_phase, HZ));
	return 0;
}

static int symphony_timer_shutdown(struct clock_event_device *device)
{
	symphony_out(0);
	return 0;
}

static struct clock_event_device symphony_timer = {
	.name = "symphony-timer",
	.features = CLOCK_EVT_FEAT_PERIODIC,
	.rating = 100,
	.set_state_periodic = symphony_timer_periodic,
	.set_state_shutdown = symphony_timer_shutdown,
};

void __init time_init(void)
{
	BUILD_BUG_ON(HZ > SYMPHONY_NS_PER_SEC / SYMPHONY_TIMER_TICK_NS);
	clockevents_register_device(&symphony_timer);
}

void symphony_timer_interrupt(struct pt_regs *regs)
{
	struct pt_regs *previous;

	symphony_out(0);
	if (!clockevent_state_periodic(&symphony_timer))
		return;
	symphony_out(symphony_periodic_ticks(&timer_phase, HZ));

	previous = set_irq_regs(regs);
	irq_enter();
	symphony_timer.event_handler(&symphony_timer);
	irq_exit();
	set_irq_regs(previous);
}

void machine_halt(void)
{
	local_irq_disable();
	symphony_out(0);
	for (;;)
		cpu_relax();
}

void machine_power_off(void)
{
	do_kernel_power_off();
	machine_halt();
}

void machine_restart(char *cmd)
{
	do_kernel_restart(cmd);
	machine_halt();
}
