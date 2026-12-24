/* SPDX-License-Identifier: MIT */
#ifndef SYMPHONY_LINUX_H
#define SYMPHONY_LINUX_H

long symphony_linux_syscall(unsigned long number, unsigned long a,
			    unsigned long b, unsigned long c, unsigned long d,
			    unsigned long e, unsigned long f);

/* Read the current value, including after set_thread_area. */
void *symphony_linux_thread_pointer(void);
long symphony_linux_clone(int (*entry)(void *), void *stack, unsigned long flags,
			  void *arg, int *parent_tid, int *child_tid, void *tls);

/* The loader provides a relocated initial image; zero the rest of the block. */
#define SYMPHONY_LINUX_TLS_ALIGNMENT 64
const void *symphony_linux_tls_template(void);
unsigned long symphony_linux_tls_data_size(void);
unsigned long symphony_linux_tls_size(void);

typedef unsigned long symphony_linux_jmp_buf[5];
int symphony_linux_setjmp(symphony_linux_jmp_buf) __attribute__((returns_twice));
void symphony_linux_longjmp(symphony_linux_jmp_buf, int) __attribute__((noreturn));

#endif
