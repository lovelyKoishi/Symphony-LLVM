// SPDX-License-Identifier: GPL-2.0-only
#include <linux/ptrace.h>
#include <linux/sched.h>
#include <linux/sched/debug.h>
#include <linux/sched/task.h>
#include <linux/string.h>
#include <asm/current.h>
#include <asm/switch_to.h>
#include <asm/thread_info.h>

extern struct task_struct init_task;

struct task_struct *symphony_current_task = &init_task;

unsigned long init_stack[THREAD_SIZE / sizeof(unsigned long)]
	__attribute__((aligned(THREAD_SIZE)));

unsigned long symphony_switch_context(unsigned long *save_ksp,
				      unsigned long load_ksp, unsigned long last);
void __noreturn symphony_return_to_user(struct pt_regs *regs);

struct task_struct *__switch_to(struct task_struct *prev, struct task_struct *next)
{
	WRITE_ONCE(symphony_current_task, next);
	return (struct task_struct *)symphony_switch_context(&prev->thread.ksp,
							   next->thread.ksp,
							   (unsigned long)prev);
}

static void __noreturn ret_from_fork(struct task_struct *prev)
{
	struct task_struct *task;

	schedule_tail(prev);
	task = current;
	if (task->thread.start) {
		int result = task->thread.start(task->thread.start_arg);

		if (task->flags & PF_KTHREAD)
			do_exit(result);
	}
	symphony_user_return_work(task_pt_regs(task));
	symphony_return_to_user(task_pt_regs(task));
}

int copy_thread(struct task_struct *task, const struct kernel_clone_args *args)
{
	struct pt_regs *regs = task_pt_regs(task);

	task->thread.start = args->fn;
	task->thread.start_arg = args->fn_arg;
	if (args->fn) {
		memset(regs, 0, sizeof(*regs));
	} else {
		*regs = *current_pt_regs();
		regs_return_value(regs) = 0;
		if (args->stack)
			regs->frame.usp = args->stack;
		if (args->flags & CLONE_SETTLS)
			regs_thread_pointer(regs) = args->tls;
	}
	task->thread.ksp = symphony_initial_ksp(regs, (unsigned long)ret_from_fork);
	regs->orig_r1 = -1;
	return 0;
}

void start_thread(struct pt_regs *regs, unsigned long pc, unsigned long sp)
{
	memset(regs, 0, sizeof(*regs));
	regs->from_user = 1;
	regs->orig_r1 = -1;
	regs->frame.epc = pc;
	regs->frame.usp = sp;
}

unsigned long __get_wchan(struct task_struct *task)
{
	/* A wait address requires unwinding the saved kernel stack. */
	return 0;
}

void flush_thread(void)
{
	/* start_thread clears the user thread pointer with the rest of the frame. */
}

void ptrace_disable(struct task_struct *child)
{
	/* Symphony has no hardware single-step state. */
}

long arch_ptrace(struct task_struct *child, long request, unsigned long addr,
		unsigned long data)
{
	return ptrace_request(child, request, addr, data);
}

void show_regs(struct pt_regs *regs)
{
	const struct symphony_trap_frame *frame = &regs->frame;
	unsigned int i;

	pr_info("Symphony: PC=%08lx SP=%08lx flags=%08lx mode=%s\n",
		(unsigned long)frame->epc, (unsigned long)frame->usp,
		(unsigned long)frame->flags, user_mode(regs) ? "user" : "kernel");
	for (i = 0; i < ARRAY_SIZE(frame->r13_to_r1); i++)
		pr_info("r%u=%08lx\n", 13 - i, frame->r13_to_r1[i]);
}

void show_stack(struct task_struct *task, unsigned long *sp, const char *loglvl)
{
	if (!task)
		task = current;
	if (!sp)
		sp = task == current ? (unsigned long *)&sp :
				      (unsigned long *)READ_ONCE(task->thread.ksp);
	printk("%sSymphony: %s[%d] kernel SP=%p\n", loglvl, task->comm,
	       task_pid_nr(task), sp);
}
