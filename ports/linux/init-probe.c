// SPDX-License-Identifier: MIT
#include "symphony_linux.h"

typedef unsigned long word;
typedef long (*transfer_fn)(word, void *, word);

/* Symphony uses the asm-generic 32-bit Linux system call numbers. */
enum {
	sys_openat = 56, sys_close = 57, sys_pipe2 = 59, sys_read = 63, sys_write = 64,
	sys_exit = 93, sys_set_tid_address = 96, sys_setitimer = 103,
	sys_kill = 129, sys_sigaltstack = 132,
	sys_rt_sigaction = 134, sys_rt_sigprocmask = 135, sys_getpid = 172,
	sys_gettid = 178, sys_brk = 214, sys_munmap = 215,
	sys_clone = 220, sys_execve = 221, sys_mmap2 = 222,
	sys_set_thread_area = 244, sys_wait4 = 260,
};

static unsigned int image_word = 29;
static _Thread_local volatile unsigned int tls_value = 17;
static _Thread_local volatile unsigned int tls_zero
	__attribute__((aligned(SYMPHONY_LINUX_TLS_ALIGNMENT)));
static _Thread_local unsigned int *volatile tls_pointer = &image_word;
static void *parent_tp;
static unsigned char child_tls[128] __attribute__((aligned(SYMPHONY_LINUX_TLS_ALIGNMENT)));
static unsigned char handler_tls[SYMPHONY_LINUX_TLS_ALIGNMENT]
	__attribute__((aligned(SYMPHONY_LINUX_TLS_ALIGNMENT)));
static int clear_tid;

static long set_thread_area(void *pointer)
{
	return symphony_linux_syscall(sys_set_thread_area, (word)pointer, 0, 0, 0, 0, 0);
}

static long read_console(word fd, void *buffer, word size)
{
	return symphony_linux_syscall(sys_read, fd, (word)buffer, size, 0, 0, 0);
}

static long write_console(word fd, void *buffer, word size)
{
	return symphony_linux_syscall(sys_write, fd, (word)buffer, size, 0, 0, 0);
}

static char message[] = "Symphony /init OK\n";
static char *volatile banner = message;
static transfer_fn volatile writer = write_console;
static volatile unsigned int started;
static char line[32];

static volatile unsigned int caught[2];
static volatile int restart_pipe = -1;
static char alternate_stack[4096] __attribute__((aligned(8)));

static void catch_signal(int number, const int *info, const void *context)
{
	char marker = '!';
	word address = (word)&marker;

	if (info && *info == number && context &&
	    __builtin_thread_pointer() == parent_tp && tls_value == 31 && tls_zero == 59 &&
	    address >= (word)alternate_stack &&
	    address < (word)alternate_stack + sizeof(alternate_stack)) {
		if (number == 10 && !set_thread_area(handler_tls) &&
		    symphony_linux_thread_pointer() == handler_tls)
			++caught[0];
		if (number == 14) {
			++caught[1];
			if (restart_pipe >= 0)
				write_console(restart_pipe, &marker, 1);
		}
	}
}

static int check_signals(void)
{
	static char signal_ok[] = "Symphony signal OK\n";
	struct {
		void (*handler)(int, const int *, const void *);
		word flags;
		word mask[2];
	} action = {catch_signal, 0x08000004, {0, 0}};
	struct {
		void *address;
		int flags;
		word size;
	} alt = {alternate_stack, 0, sizeof(alternate_stack)};
	long timer[4] = {0, 0, 0, 20000};
	word blocked[2] = {1 << 9, 0};
	int descriptors[2];
	char byte;

	/* SA_ONSTACK | SA_SIGINFO. */
	if (symphony_linux_syscall(sys_sigaltstack, (word)&alt, 0, 0, 0, 0, 0) ||
	    symphony_linux_syscall(sys_rt_sigaction, 10, (word)&action, 0, 8, 0, 0) ||
	    symphony_linux_syscall(sys_rt_sigaction, 14, (word)&action, 0, 8, 0, 0))
		return 10;
	if (symphony_linux_syscall(sys_rt_sigprocmask, 0, (word)blocked, 0, 8, 0, 0) ||
	    symphony_linux_syscall(sys_kill, 1, 10, 0, 0, 0, 0) || caught[0] ||
	    symphony_linux_syscall(sys_rt_sigprocmask, 1, (word)blocked, 0, 8, 0, 0) ||
	    caught[0] != 1 || symphony_linux_thread_pointer() != parent_tp ||
	    tls_value != 31 || tls_zero != 59)
		return 11;

	if (symphony_linux_syscall(sys_setitimer, 0, (word)timer, 0, 0, 0, 0))
		return 12;
	for (word remaining = 1000000; remaining && !caught[1]; --remaining)
		;
	if (caught[1] != 1)
		return 13;

	if (symphony_linux_syscall(sys_pipe2, (word)descriptors, 0, 0, 0, 0, 0) ||
	    symphony_linux_syscall(sys_setitimer, 0, (word)timer, 0, 0, 0, 0))
		return 14;
	if (read_console(descriptors[0], &byte, 1) != -4 || caught[1] != 2)
		return 15;
	/* With SA_RESTART, the handler feeds the pipe and read() retries. */
	restart_pipe = descriptors[1];
	action.flags |= 0x10000000;
	if (symphony_linux_syscall(sys_rt_sigaction, 14, (word)&action, 0, 8, 0, 0) ||
	    symphony_linux_syscall(sys_setitimer, 0, (word)timer, 0, 0, 0, 0) ||
	    read_console(descriptors[0], &byte, 1) != 1 || byte != '!' || caught[1] != 3)
		return 16;
	restart_pipe = -1;
	if (symphony_linux_syscall(sys_close, descriptors[0], 0, 0, 0, 0, 0) ||
	    symphony_linux_syscall(sys_close, descriptors[1], 0, 0, 0, 0, 0))
		return 17;
	write_console(1, signal_ok, sizeof(signal_ok) - 1);
	return 0;
}

static __attribute__((noinline, noreturn)) void exec_child(char *path, char **envp)
{
	char *args[] = { path, "child", 0 };

	if (symphony_linux_thread_pointer() != child_tls ||
	    tls_value != 17 || tls_zero || tls_pointer != &image_word) {
		symphony_linux_syscall(sys_exit, 126, 0, 0, 0, 0, 0);
		__builtin_unreachable();
	}
	tls_value = 23;
	tls_zero = 5;
	symphony_linux_syscall(sys_execve, (word)path, (word)args, (word)envp, 0, 0, 0);
	symphony_linux_syscall(sys_exit, 127, 0, 0, 0, 0, 0);
	__builtin_unreachable();
}

static volatile unsigned int preempt_stage;
static unsigned char preempt_stack[4096] __attribute__((aligned(8)));

static int preempt_child(void *unused)
{
	(void)unused;
	preempt_stage = 1;
	while (preempt_stage != 2)
		;
	preempt_stage = 3;
	return 11;
}

static int check_preemption(void)
{
	static char preempt_ok[] = "Symphony preemption OK\n";
	int status;
	/* CLONE_VM | SIGCHLD, with a separate user stack. */
	long pid = symphony_linux_clone(preempt_child, preempt_stack + sizeof(preempt_stack),
					0x111, 0, 0, 0, 0);

	if (pid < 0)
		return 20;
	/* Neither task enters the kernel while waiting for the other. */
	while (preempt_stage != 1)
		;
	preempt_stage = 2;
	while (preempt_stage != 3)
		;
	if (symphony_linux_syscall(sys_wait4, pid, (word)&status, 0, 0, 0, 0) != pid ||
	    status != 11 << 8)
		return 21;
	write_console(1, preempt_ok, sizeof(preempt_ok) - 1);
	return 0;
}

static int check_process(char *path, char **envp)
{
	static char process_ok[] = "Symphony process OK\n";
	char magic[4];
	int status = 0;
	long fd, mapping, pid, length;
	const unsigned char *template = symphony_linux_tls_template();
	word initialized = symphony_linux_tls_data_size();
	word size = symphony_linux_tls_size();

	if (symphony_linux_syscall(sys_getpid, 0, 0, 0, 0, 0, 0) != 1)
		return 3;
	fd = symphony_linux_syscall(sys_openat, -100, (word)path, 0, 0, 0, 0);
	if (fd < 0)
		return 4;
	length = read_console(fd, magic, sizeof(magic));
	if (symphony_linux_syscall(sys_close, fd, 0, 0, 0, 0, 0) ||
	    length != sizeof(magic) || magic[0] != 'b' || magic[1] != 'F' ||
	    magic[2] != 'L' || magic[3] != 'T')
		return 5;
	if (symphony_linux_syscall(sys_brk, 0, 0, 0, 0, 0, 0) <= 0)
		return 6;
	/* MAP_PRIVATE | MAP_ANONYMOUS, PROT_READ | PROT_WRITE. */
	mapping = symphony_linux_syscall(sys_mmap2, 0, 4096, 3, 0x22, -1, 0);
	if (mapping <= 0 || *(volatile char *)mapping != 0)
		return 7;
	*(volatile char *)mapping = 42;
	if (symphony_linux_syscall(sys_munmap, mapping, 4096, 0, 0, 0, 0))
		return 8;

	if (!template || !initialized || initialized >= size || size > sizeof(child_tls))
		return 19;
	for (word offset = 0; offset < size; ++offset)
		child_tls[offset] = offset < initialized ? template[offset] : 0;

	/* CLONE_VM | CLONE_VFORK | CLONE_SETTLS | SIGCHLD. */
	pid = symphony_linux_syscall(sys_clone, 0x84111, 0, 0, 0, (word)child_tls, 0);
	if (pid == 0)
		exec_child(path, envp);
	if (pid < 0 || symphony_linux_syscall(sys_wait4, pid, (word)&status, 0, 0, 0, 0) != pid ||
	    status != 7 << 8 || symphony_linux_thread_pointer() != parent_tp ||
	    tls_value != 31 || tls_zero != 59)
		return 9;
	write_console(1, process_ok, sizeof(process_ok) - 1);
	return 0;
}

int main(int argc, char **argv, char **envp)
{
	static char child_ok[] = "Symphony exec OK\n";
	static char tls_ok[] = "Symphony TLS OK\n";
	int error;

	parent_tp = symphony_linux_thread_pointer();
	if (argc < 1 || argv[0][0] != '/' || !envp || started || !parent_tp ||
	    (word)&tls_zero % SYMPHONY_LINUX_TLS_ALIGNMENT ||
	    tls_value != 17 || tls_zero || tls_pointer != &image_word || *tls_pointer != 29)
		return 1;
	started = 1;
	if (argc == 2 && argv[1][0] == 'c') {
		write_console(1, child_ok, sizeof(child_ok) - 1);
		return 7;
	}
	if (writer(1, banner, sizeof(message) - 1) != sizeof(message) - 1)
		return 2;
	tls_value = 31;
	tls_zero = 59;
	if (symphony_linux_syscall(sys_set_tid_address, (word)&clear_tid, 0, 0, 0, 0, 0) != 1 ||
	    symphony_linux_syscall(sys_gettid, 0, 0, 0, 0, 0, 0) != 1)
		return 18;
	error = check_process(argv[0], envp);
	if (error)
		return error;
	error = check_preemption();
	if (error)
		return error;
	error = check_signals();
	if (error)
		return error;
	write_console(1, tls_ok, sizeof(tls_ok) - 1);

	for (;;) {
		long length = read_console(0, line, sizeof(line));

		if (length > 0)
			writer(1, line, length);
	}
}
