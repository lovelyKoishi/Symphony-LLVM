/* SPDX-License-Identifier: MIT */
#include <sched.h>
#include <stdarg.h>
#include "symphony_linux.h"

int __clone(int (*entry)(void *), void *stack, int flags, void *arg, ...)
{
	int *parent_tid = 0, *child_tid = 0;
	void *tls = 0;

	if (flags & (CLONE_PARENT_SETTID | CLONE_PIDFD | CLONE_SETTLS |
		     CLONE_CHILD_SETTID | CLONE_CHILD_CLEARTID)) {
		va_list args;
		va_start(args, arg);
		parent_tid = va_arg(args, int *);
		tls = va_arg(args, void *);
		child_tid = va_arg(args, int *);
		va_end(args);
	}
	return symphony_linux_clone(entry, stack, flags, arg, parent_tid, child_tid, tls);
}
