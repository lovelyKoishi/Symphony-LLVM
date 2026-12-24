; Symphony MMU v1 reset, fixed gates, and KSEG (0x80000000+) exception entry.
    wrctl STATUS, zr
    out zr
    ; Identity-map physical page 0 (supervisor R|X) for MMU enable transition.
    wrctl ASID, zr
    wrctl TLB_IDX, zr
    mov r1, 32768
    lsl r1, r1, 16
    wrctl TLB_TAG, r1
    mov r1, 80
    lsl r1, r1, 16
    wrctl TLB_ENTRY, r1
    ; Set TVEC = 0x80000200, enable MMU_EN (bit 2 = 4), jump to KSEG __sym_start (0x80001000).
    mov r1, 32768
    lsl r1, r1, 16
    or r1, r1, 512
    wrctl TVEC, r1
    mov r2, 4
    wrctl STATUS, r2
    mov r1, 32768
    lsl r1, r1, 16
    or r1, r1, 4096
    jmp r1

@96
symphony_user_sigreturn_gate:
    mov r1, 139
    trap
    jmp symphony_unhandled_exception

@112
    ; Shared far conditional branch gate (0x60..0x7F exec-only direct-mapped).
symphony_user_branch_gate:
    jmp r11

@128
symphony_user_return_gate:
    ; Executed in KSEG (0x80000080). r1 = struct pt_regs * at top of kernel stack.
    mov r2, 4
    wrctl STATUS, r2
    add sp, r1, 4
    pop r2
    wrctl EPC, r2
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
    ; sp now points to r2 slot (pt_regs + 56). Keep pointer in r1 while updating KSP/USP.
    mov r1, sp
    add r2, r1, 16
    wrctl KSP, r2
    sub r2, r1, 56
    load_32 r2, [r2]
    wrctl USP, r2
    ; Restore MMU_EN(4) | KSTACK(2) | PIE(16) | PUSER(32) = 54, then iret to user mode.
    mov r2, 54
    wrctl STATUS, r2
    load_32 r2, [r1]
    add r1, r1, 4
    load_32 r1, [r1]
    iret

@512
symphony_exception_vector:
    ; Executed in KSEG (0x80000200). Hardware cleared IE & USER, saved them in PIE/PUSER.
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
    and r3, r2, 16          ; r3 = saved PIE (bit 4)
    and r2, r2, 32          ; r2 = saved PUSER (bit 5)
    cmp r2, 0
    mov r11, 32768
    lsl r11, r11, 16
    or r11, r11, symphony_save_kernel_sp
    je 112
    rdctl r1, USP
    mov r11, 32768
    lsl r11, r11, 16
    or r11, r11, symphony_save_frame
    jmp r11
symphony_save_kernel_sp:
    add r1, sp, 68
symphony_save_frame:
    push r1
    add r4, sp, 64
    store_32 [r4], r2       ; from_user = PUSER (32 if user, 0 if kernel)
    add r4, r4, 4
    store_32 [r4], r3       ; saved PIE (used by kernel return; syscalls overwrite orig_r1)
    mov r1, sp
    rdctl r2, CAUSE
    ; Enter __sym_exception_handler(regs, cause) via iret to clear in_irq=0 while preserving MMU_EN|KSTACK (clearing IE,USER,PIE,PUSER).
    mov r11, 32768
    lsl r11, r11, 16
    or r11, r11, symphony_after_handler
    push r11
    mov r11, 32768
    lsl r11, r11, 16
    or r11, r11, __sym_exception_handler
    wrctl EPC, r11
    rdctl r11, STATUS
    and r11, r11, 6         ; keep MMU_EN(4) and current KSTACK(2), clear IE/USER/PIE/PUSER
    wrctl STATUS, r11
    iret

symphony_after_handler:
    add r3, sp, 64
    load_32 r3, [r3]
    cmp r3, 0
    mov r11, 32768
    lsl r11, r11, 16
    or r11, r11, symphony_restore_kernel_frame
    je 112
    mov r1, sp
    mov r11, 32768
    lsl r11, r11, 16
    or r11, r11, 128
    jmp r11

symphony_restore_kernel_frame:
    ; Disable IRQs before restoring EPC and saved PIE (preserving MMU_EN and current KSTACK).
    rdctl r2, STATUS
    and r2, r2, 6
    wrctl STATUS, r2
    pop r1
    pop r2
    wrctl EPC, r2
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
    ; sp now points to r2 slot (pt_regs + 56); [sp + 12] holds saved PIE (0 or 16).
    add r1, sp, 12
    load_32 r1, [r1]
    rdctl r2, STATUS
    and r2, r2, 6
    or r1, r1, r2           ; keep MMU_EN and current KSTACK | saved PIE, PUSER=0
    wrctl STATUS, r1
    pop r2
    pop r1
    add sp, sp, 8
    iret

symphony_unhandled_exception:
    jmp symphony_unhandled_exception
