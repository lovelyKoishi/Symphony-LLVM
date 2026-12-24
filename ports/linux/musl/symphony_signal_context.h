/* SPDX-License-Identifier: MIT */
typedef struct sigcontext {
	struct {
		unsigned long r[13];
		unsigned long sp, pc, flags;
	} regs;
} mcontext_t;

struct sigaltstack {
	void *ss_sp;
	int ss_flags;
	size_t ss_size;
};

typedef struct __ucontext {
	unsigned long uc_flags;
	struct __ucontext *uc_link;
	stack_t uc_stack;
	mcontext_t uc_mcontext;
	sigset_t uc_sigmask;
} ucontext_t;
