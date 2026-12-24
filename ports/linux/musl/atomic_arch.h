/* SPDX-License-Identifier: MIT */
#include "symphony_linux.h"
#include <sys/syscall.h>

#define a_crash a_crash
static inline __attribute__((noreturn)) void a_crash(void)
{
	symphony_linux_syscall(SYS_exit_group, 127, 0, 0, 0, 0, 0);
	__builtin_unreachable();
}

#define a_cas a_cas
static inline int a_cas(volatile int *p, int expected, int desired)
{
	int observed;

	if (symphony_linux_syscall(SYS_symphony_cmpxchg, (unsigned long)p,
				  expected, desired, (unsigned long)&observed, 0, 0))
		a_crash();
	return observed;
}
