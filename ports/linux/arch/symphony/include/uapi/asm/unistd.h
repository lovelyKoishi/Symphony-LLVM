/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#define __ARCH_WANT_STAT64
#define __ARCH_WANT_TIME32_SYSCALLS

#include <asm-generic/unistd.h>

#ifndef __NR_symphony_set_thread_area
#define __NR_symphony_set_thread_area (__NR_arch_specific_syscall + 0)
#endif
#ifndef __NR_symphony_cmpxchg
#define __NR_symphony_cmpxchg (__NR_arch_specific_syscall + 1)
#endif
