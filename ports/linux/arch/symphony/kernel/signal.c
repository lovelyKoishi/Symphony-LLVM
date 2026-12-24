// SPDX-License-Identifier: GPL-2.0-only
#include <linux/resume_user_mode.h>
#include <linux/sched/signal.h>
#include <linux/signal.h>
#include <linux/syscalls.h>
#include <linux/uaccess.h>
#include <asm/ptrace.h>
#include <asm/syscall.h>
#include <uapi/asm/ucontext.h>

#define SYMPHONY_SIGRETURN_GATE	0x60

struct rt_sigframe {
	siginfo_t info;
	struct ucontext context;
#ifdef CONFIG_MMU
	u32 retcode[2];
#endif
};

static int setup_signal_frame(struct ksignal *signal, struct pt_regs *regs)
{
	unsigned long sp = user_stack_pointer(regs);
	unsigned long stack = sigsp(sp, signal);
	bool alternate = stack != sp || on_sig_stack(sp);
	struct user_regs_struct *saved;
	struct rt_sigframe __user *frame;
	struct ucontext context = {};
	unsigned long __user *return_address;
	unsigned int i;

	if (stack < sizeof(*frame) + 4)
		return -EFAULT;
	stack = round_down(stack - sizeof(*frame), 8UL);
	if (alternate && !__on_sig_stack(stack - 4))
		return -EFAULT;
	frame = (struct rt_sigframe __user *)stack;
	return_address = (unsigned long __user *)(stack - 4);
	saved = &context.uc_mcontext.regs;
	for (i = 0; i < ARRAY_SIZE(saved->r); i++)
		saved->r[i] = regs->frame.r13_to_r1[12 - i];
	saved->sp = sp;
	saved->pc = instruction_pointer(regs);
	saved->flags = regs->frame.flags;
	context.uc_sigmask = *sigmask_to_save();
	context.uc_stack.ss_sp = (void __user *)current->sas_ss_sp;
	context.uc_stack.ss_size = current->sas_ss_size;
	context.uc_stack.ss_flags = current->sas_ss_flags;

#ifdef CONFIG_MMU
	{
		/* mov r1, 139 (0x3110008b); trap (0x0c000000) on user stack */
		static const u32 tramp[2] = { 0x3110008bU, 0x0c000000U };

		if (copy_siginfo_to_user(&frame->info, &signal->info) ||
		    copy_to_user(&frame->context, &context, sizeof(context)) ||
		    copy_to_user(frame->retcode, tramp, sizeof(tramp)) ||
		    put_user((unsigned long)frame->retcode, return_address))
			return -EFAULT;
	}
#else
	if (copy_siginfo_to_user(&frame->info, &signal->info) ||
	    copy_to_user(&frame->context, &context, sizeof(context)) ||
	    put_user(SYMPHONY_SIGRETURN_GATE, return_address))
		return -EFAULT;
#endif

	instruction_pointer_set(regs, (unsigned long)signal->ka.sa.sa_handler);
	user_stack_pointer(regs) = (unsigned long)return_address;
	regs_return_value(regs) = signal->sig;
	regs->frame.r13_to_r1[11] = (unsigned long)&frame->info;
	regs->frame.r13_to_r1[10] = (unsigned long)&frame->context;
	return 0;
}

long symphony_rt_sigreturn(void)
{
	struct pt_regs *regs = current_pt_regs();
	struct rt_sigframe __user *frame = (void __user *)user_stack_pointer(regs);
	struct ucontext context;
	const struct user_regs_struct *saved = &context.uc_mcontext.regs;
	unsigned int i;

	current->restart_block.fn = do_no_restart_syscall;
	if (copy_from_user(&context, &frame->context, sizeof(context)) ||
	    !saved->pc || !IS_ALIGNED(saved->pc, 4) ||
	    !IS_ALIGNED(saved->sp, 4) || restore_altstack(&frame->context.uc_stack)) {
		force_sig(SIGSEGV);
		return 0;
	}
	set_current_blocked(&context.uc_sigmask);
	for (i = 0; i < ARRAY_SIZE(saved->r); i++)
		regs->frame.r13_to_r1[12 - i] = saved->r[i];
	user_stack_pointer(regs) = saved->sp;
	instruction_pointer_set(regs, saved->pc);
	regs->frame.flags = saved->flags;
	regs->orig_r1 = -1;
	return regs_return_value(regs);
}

static void prepare_syscall_restart(struct pt_regs *regs, const struct ksignal *signal)
{
	long number = regs->orig_r1;
	long result = regs_return_value(regs);

	regs->orig_r1 = -1;
	if (number < 0)
		return;
	switch (result) {
	case -ERESTART_RESTARTBLOCK:
		number = __NR_restart_syscall;
		fallthrough;
	case -ERESTARTNOHAND:
		if (signal) {
			regs_return_value(regs) = -EINTR;
			return;
		}
		break;
	case -ERESTARTSYS:
		if (signal && !(signal->ka.sa.sa_flags & SA_RESTART)) {
			regs_return_value(regs) = -EINTR;
			return;
		}
		break;
	case -ERESTARTNOINTR:
		break;
	default:
		return;
	}
	instruction_pointer_set(regs, instruction_pointer(regs) - 4);
	regs_return_value(regs) = number;
}

void symphony_user_return_work(struct pt_regs *regs)
{
	struct ksignal signal;

	while (need_resched())
		schedule();
	if (test_thread_flag(TIF_NOTIFY_RESUME))
		resume_user_mode_work(regs);
	if ((read_thread_flags() & (_TIF_SIGPENDING | _TIF_NOTIFY_SIGNAL)) &&
	    get_signal(&signal)) {
		prepare_syscall_restart(regs, &signal);
		signal_setup_done(setup_signal_frame(&signal, regs), &signal, 0);
		return;
	}
	prepare_syscall_restart(regs, NULL);
	restore_saved_sigmask();
}
