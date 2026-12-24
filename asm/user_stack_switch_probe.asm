; Timer IRQ only. Vector 0x100. A -> B verifies the new USP and EPC.
    wrctl STATUS, zr
    screen zr, 0
    mov r1, 1
    screen r1, 4096
    mov r1, 2
    mov r2, 255
    lsl r2, r2, 16
    or r2, r2, 65535
    screen r1, r2
    mov r1, 3
    screen r1, 0
    mov r1, 4
    screen r1, 0

    mov r1, 0x4000
    wrctl KSP, r1
    mov sp, 0x3000
    mov r1, 0xA11A
    push r1
    mov r1, 0xB22B
    store_32 [0x37FC], r1
    mov r1, 65
    store_8 [4096], r1
    out 1000
    mov r1, 3
    wrctl STATUS, r1
task_a:
    jmp task_a

task_b:
    cmp sp, 0x37FC
    jne user_error
    load_32 r1, [sp]
    cmp r1, 0xB22B
    jne user_error
    load_32 r1, [0x2FFC]
    cmp r1, 0xA11A
    jne user_error
    rdctl r1, KSP
    cmp r1, 0x4000
    jne kernel_error
    mov r1, 66
    jmp report

@256
timer_entry:
    rdctl r1, CAUSE
    cmp r1, 1
    jne cause_error
    out zr
    cmp sp, 0x4000
    jne kernel_error
    rdctl r4, USP
    cmp r4, 0x2FFC
    jne user_error
    rdctl r5, EPC
    mov r1, task_a
    cmp r5, r1
    jne epc_error

    mov r1, 0x37FC
    wrctl USP, r1
    rdctl r6, USP
    cmp r6, r1
    jne user_error
    cmp sp, 0x4000
    jne kernel_error
    mov r1, task_b
    wrctl EPC, r1
    iret

cause_error:
    mov r1, 67
    jmp report
epc_error:
    mov r1, 69
    jmp report
kernel_error:
    mov r1, 75
    jmp report
user_error:
    mov r1, 85
report:
    wrctl STATUS, zr
    store_8 [4096], r1
stop:
    jmp stop
