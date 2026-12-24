// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/panic.h>
#include <linux/syscalls.h>
#include <linux/sched/task.h>
#include <linux/uaccess.h>
#include <asm/ptrace.h>
#include <asm/syscall.h>
#include <asm/timer.h>
#include <asm/unistd.h>
#include "console.h"

void symphony_dispatch_exception(struct pt_regs *regs, unsigned int cause);
#ifdef CONFIG_MMU
void symphony_do_page_fault(struct pt_regs *regs, unsigned int cause);
#endif
void __init init_IRQ(void);

void __init init_IRQ(void)
{
	/* The reset entry installs the fixed CPU vector before start_kernel. */
}

static long symphony_cmpxchg(u32 __user *address, u32 expected, u32 value,
			     u32 __user *observed)
{
	unsigned long irq_flags;
	u32 previous;
	int error;

	if (!IS_ALIGNED((unsigned long)address, sizeof(*address)))
		return -EINVAL;
	/* UP with no preemption. An IRQ must not split the read and write. */
	local_irq_save(irq_flags);
	error = get_user(previous, address);
	if (!error && previous == expected)
		error = put_user(value, address);
	local_irq_restore(irq_flags);
	return error ? error : put_user(previous, observed);
}

static long symphony_syscall(struct pt_regs *regs, unsigned long number,
			     const unsigned long *a)
{
	switch (number) {
	case __NR_restart_syscall:
		return sys_restart_syscall();
	case __NR_getcwd:
		return sys_getcwd((char __user *)a[0], a[1]);
	case __NR_dup:
		return sys_dup(a[0]);
	case __NR_dup3:
		return sys_dup3(a[0], a[1], a[2]);
	case __NR_fcntl64:
		return sys_fcntl64(a[0], a[1], a[2]);
	case __NR_ioctl:
		return sys_ioctl(a[0], a[1], a[2]);
	case __NR_mknodat:
		return sys_mknodat(a[0], (const char __user *)a[1], a[2], a[3]);
	case __NR_mkdirat:
		return sys_mkdirat(a[0], (const char __user *)a[1], a[2]);
	case __NR_unlinkat:
		return sys_unlinkat(a[0], (const char __user *)a[1], a[2]);
	case __NR_symlinkat:
		return sys_symlinkat((const char __user *)a[0], a[1],
				     (const char __user *)a[2]);
	case __NR_linkat:
		return sys_linkat(a[0], (const char __user *)a[1], a[2],
				  (const char __user *)a[3], a[4]);
	case __NR_mount:
		return sys_mount((char __user *)a[0], (char __user *)a[1],
				 (char __user *)a[2], a[3], (void __user *)a[4]);
	case __NR_faccessat:
		return sys_faccessat(a[0], (const char __user *)a[1], a[2]);
	case __NR_chdir:
		return sys_chdir((const char __user *)a[0]);
	case __NR_fchdir:
		return sys_fchdir(a[0]);
	case __NR_fchmod:
		return sys_fchmod(a[0], a[1]);
	case __NR_fchmodat:
		return sys_fchmodat(a[0], (const char __user *)a[1], a[2]);
	case __NR_fchownat:
		return sys_fchownat(a[0], (const char __user *)a[1], a[2], a[3], a[4]);
	case __NR_fchown:
		return sys_fchown(a[0], a[1], a[2]);
	case __NR_openat:
		return sys_openat(a[0], (const char __user *)a[1], a[2], a[3]);
	case __NR_close:
		return sys_close(a[0]);
	case __NR_pipe2:
		return sys_pipe2((int __user *)a[0], a[1]);
	case __NR_getdents64:
		return sys_getdents64(a[0], (struct linux_dirent64 __user *)a[1], a[2]);
	case __NR_read:
		return ksys_read(a[0], (char __user *)a[1], a[2]);
	case __NR_write:
		return ksys_write(a[0], (const char __user *)a[1], a[2]);
	case __NR_readv:
		return sys_readv(a[0], (const struct iovec __user *)a[1], a[2]);
	case __NR_writev:
		return sys_writev(a[0], (const struct iovec __user *)a[1], a[2]);
	case __NR_ppoll:
		return sys_ppoll_time32((struct pollfd __user *)a[0], a[1],
					(struct old_timespec32 __user *)a[2],
					(const sigset_t __user *)a[3], a[4]);
	case __NR_llseek:
		return sys_llseek(a[0], a[1], a[2], (loff_t __user *)a[3], a[4]);
	case __NR_readlinkat:
		return sys_readlinkat(a[0], (const char __user *)a[1], (char __user *)a[2], a[3]);
	case __NR_fstatat64:
		return sys_fstatat64(a[0], (const char __user *)a[1],
				     (struct stat64 __user *)a[2], a[3]);
	case __NR_fstat64:
		return sys_fstat64(a[0], (struct stat64 __user *)a[1]);
	case __NR_utimensat:
		return sys_utimensat_time32(a[0], (const char __user *)a[1],
					   (struct old_timespec32 __user *)a[2], a[3]);
	case __NR_utimensat_time64:
		return sys_utimensat(a[0], (const char __user *)a[1],
				     (struct __kernel_timespec __user *)a[2], a[3]);
	case __NR_exit:
		do_exit((a[0] & 0xff) << 8);
	case __NR_exit_group:
		do_group_exit((a[0] & 0xff) << 8);
	case __NR_set_tid_address:
		return sys_set_tid_address((int __user *)a[0]);
	case __NR_setitimer:
		return sys_setitimer(a[0], (struct __kernel_old_itimerval __user *)a[1],
				     (struct __kernel_old_itimerval __user *)a[2]);
	case __NR_nanosleep:
		return sys_nanosleep_time32((struct old_timespec32 __user *)a[0],
					     (struct old_timespec32 __user *)a[1]);
	case __NR_clock_nanosleep:
		return sys_clock_nanosleep_time32(a[0], a[1],
						   (struct old_timespec32 __user *)a[2],
						   (struct old_timespec32 __user *)a[3]);
	case __NR_clock_gettime64:
		return sys_clock_gettime(a[0], (struct __kernel_timespec __user *)a[1]);
	case __NR_clock_nanosleep_time64:
		return sys_clock_nanosleep(a[0], a[1], (const struct __kernel_timespec __user *)a[2],
					   (struct __kernel_timespec __user *)a[3]);
	case __NR_syslog:
		return sys_syslog(a[0], (char __user *)a[1], a[2]);
	case __NR_kill:
		return sys_kill(a[0], a[1]);
	case __NR_sigaltstack:
		return sys_sigaltstack((const stack_t __user *)a[0], (stack_t __user *)a[1]);
	case __NR_rt_sigaction:
		return sys_rt_sigaction(a[0], (const struct sigaction __user *)a[1],
					(struct sigaction __user *)a[2], a[3]);
	case __NR_rt_sigprocmask:
		return sys_rt_sigprocmask(a[0], (sigset_t __user *)a[1],
					  (sigset_t __user *)a[2], a[3]);
	case __NR_rt_sigreturn:
		return symphony_rt_sigreturn();
	case __NR_setgid:
		return sys_setgid(a[0]);
	case __NR_setuid:
		return sys_setuid(a[0]);
	case __NR_setpgid:
		return sys_setpgid(a[0], a[1]);
	case __NR_setsid:
		return sys_setsid();
	case __NR_uname:
		return sys_newuname((struct new_utsname __user *)a[0]);
	case __NR_getpid:
		return sys_getpid();
	case __NR_getppid:
		return sys_getppid();
	case __NR_getuid:
		return sys_getuid();
	case __NR_geteuid:
		return sys_geteuid();
	case __NR_getgid:
		return sys_getgid();
	case __NR_getegid:
		return sys_getegid();
	case __NR_gettid:
		return sys_gettid();
	case __NR_prctl:
		return sys_prctl(a[0], a[1], a[2], a[3], a[4]);
	case __NR_sysinfo:
		return sys_sysinfo((struct sysinfo __user *)a[0]);
	case __NR_brk:
		return sys_brk(a[0]);
	case __NR_munmap:
		return sys_munmap(a[0], a[1]);
	case __NR_clone:
		return sys_clone(a[0], a[1], (int __user *)a[2],
				 (int __user *)a[3], a[4]);
	case __NR_execve:
		return sys_execve((const char __user *)a[0],
				  (const char __user *const __user *)a[1],
				  (const char __user *const __user *)a[2]);
	case __NR_mmap2:
		return sys_mmap_pgoff(a[0], a[1], a[2], a[3], a[4], a[5]);
	case __NR_symphony_set_thread_area:
		regs_thread_pointer(regs) = a[0];
		return 0;
	case __NR_symphony_cmpxchg:
		return symphony_cmpxchg((u32 __user *)a[0], a[1], a[2],
					(u32 __user *)a[3]);
	case __NR_futex:
		return sys_futex_time32((u32 __user *)a[0], a[1], a[2],
					(struct old_timespec32 __user *)a[3],
					(u32 __user *)a[4], a[5]);
	case __NR_futex_time64:
		return sys_futex((u32 __user *)a[0], a[1], a[2],
				 (const struct __kernel_timespec __user *)a[3],
				 (u32 __user *)a[4], a[5]);
	case __NR_wait4:
		return sys_wait4(a[0], (int __user *)a[1], a[2],
				 (struct rusage __user *)a[3]);
	case __NR_renameat2:
		return sys_renameat2(a[0], (const char __user *)a[1], a[2],
				     (const char __user *)a[3], a[4]);
	case __NR_statx:
		return sys_statx(a[0], (const char __user *)a[1], a[2], a[3],
				 (struct statx __user *)a[4]);
	default:
		return -ENOSYS;
	}
}

void symphony_dispatch_exception(struct pt_regs *regs, unsigned int cause)
{
	unsigned long args[6];
	long result;

	if (!cause) {
		symphony_user_return_work(regs);
		return;
	}
	if (cause == 1) {
		symphony_timer_interrupt(regs);
		return;
	}
	if (cause == 2) {
		symphony_keyboard_interrupt();
		return;
	}
#ifdef CONFIG_MMU
	if (cause >= 4 && cause <= 7) {
		symphony_do_page_fault(regs, cause);
		if (user_mode(regs))
			symphony_user_return_work(regs);
		return;
	}
#endif
	if (cause != 3 || !user_mode(regs))
		panic("Symphony: unexpected exception %u at %lx", cause,
		      instruction_pointer(regs));

	regs->orig_r1 = regs_return_value(regs);
	syscall_get_arguments(current, regs, args);
	result = symphony_syscall(regs, regs->orig_r1, args);
	regs_return_value(regs) = result;
	symphony_user_return_work(regs);
}
