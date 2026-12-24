; Board reset and first entry into user code.
    wrctl STATUS, zr
    out zr
    jmp __sym_start

@96
symphony_user_sigreturn_gate:
    mov r1, 139
    trap
    jmp symphony_unhandled_exception

@112
    ; Shared by relocated user code. Conditional branches put the target in r11.
symphony_user_branch_gate:
    jmp r11

@128
symphony_user_return_gate:
    ; r1 points to the task's struct pt_regs at the top of its kernel stack.
    wrctl STATUS, zr
    wrctl KSP, r1
    mov r2, 3
    wrctl STATUS, r2
    trap
symphony_user_return_epc:
    jmp symphony_unhandled_exception

@256
symphony_exception_vector:
    push flags
    push r2
    push r1
    rdctl r2, EPC
    mov r1, symphony_user_return_epc
    cmp r2, r1
    jne symphony_save_exception
    rdctl r2, CAUSE
    cmp r2, 3
    jne symphony_unhandled_exception
    add sp, sp, 12
    jmp symphony_restore_user_frame

symphony_save_exception:
    pop r1
    pop r2
    pop flags
    sub sp, sp, 8
    push r1
    push r2
    push r3
    push r4
    push r5
    push r6
    push r7
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push flags
    rdctl r2, EPC
    push r2
    rdctl r2, STATUS
    and r2, r2, 2
    cmp r2, 0
    je symphony_save_kernel_sp
    rdctl r1, USP
    jmp symphony_save_frame
symphony_save_kernel_sp:
    add r1, sp, 68
symphony_save_frame:
    push r1
    add r3, sp, 64
    store_32 [r3], r2
    add r3, r3, 4
    not r4, zr
    store_32 [r3], r4
    mov r1, sp
    cmp r2, 0
    rdctl r2, CAUSE
    je symphony_dispatch_irq
    cmp r2, 3
    jne symphony_dispatch_irq

symphony_dispatch_user:
    ; Run user return work as ordinary kernel code so it can switch tasks.
    mov r3, symphony_syscall_done
    push r3
    wrctl USP, sp
    wrctl STATUS, zr
    mov r3, __sym_exception_handler
    wrctl EPC, r3
    iret

symphony_syscall_done:
    mov r1, sp
    jmp symphony_user_return_gate

symphony_dispatch_irq:
    ; Mask STATUS.IE before generic Linux IRQ code reads it. Preserve the
    ; stack-bank bit and leave the interrupted IE for iret to restore.
    rdctl r3, STATUS
    and r3, r3, 2
    wrctl STATUS, r3
    call __sym_exception_handler
    add r3, sp, 64
    load_32 r3, [r3]
    cmp r3, 0
    je symphony_restore_user_frame
    mov r1, sp
    mov r2, 0
    jmp symphony_dispatch_user

symphony_restore_user_frame:
    pop r1
    rdctl r2, STATUS
    and r2, r2, 2
    cmp r2, 0
    je symphony_restore_epc
    wrctl USP, r1
symphony_restore_epc:
    pop r1
    wrctl EPC, r1
    pop flags
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop r7
    pop r6
    pop r5
    pop r4
    pop r3
    pop r2
    pop r1
    ; Skip from_user and orig_r1, leaving KSP at the stack top.
    add sp, sp, 8
    iret

symphony_unhandled_exception:
    jmp symphony_unhandled_exception
