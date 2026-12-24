; Reset stub for examples/native_boot.c. Append C compiled at 0x300.
    wrctl STATUS, zr
    out zr
    mov r1, 0x4000
    wrctl KSP, r1
    mov r1, 3
    wrctl STATUS, r1
    jmp __sym_start

@128
boot_syscall:
    trap
    ret

@256
boot_vector:
    ; 64-byte frame, low to high: USP, EPC, flags, r13 through r1.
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
    rdctl r2, USP
    push r2
    cmp sp, 0x3FC0
    jne boot_trap_error
    rdctl r2, CAUSE
    cmp r2, 1
    je boot_timer
    cmp r2, 2
    je boot_keyboard
    cmp r2, 3
    jne boot_trap_error
    rdctl r2, EPC
    cmp r2, 0x84
    jne boot_trap_error
    ; main publishes the C dispatch function past the framebuffer.
    load_32 r2, [0x1F00]
    cmp r2, 0
    je boot_trap_error
    mov r1, sp
    mov r11, boot_dispatch_return
    push r11
    jmp r2
boot_dispatch_return:
    add r2, sp, 60
    store_32 [r2], r1
    jmp boot_trap_return
boot_trap_error:
    sub r1, zr, 38
    add r2, sp, 60
    store_32 [r2], r1
    jmp boot_trap_return
boot_timer:
    out zr
    mov r2, 84
    store_8 [4098], r2
    jmp boot_trap_return
boot_keyboard:
    keyboard r2
boot_trap_return:
    pop r1
    wrctl USP, r1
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
    iret
