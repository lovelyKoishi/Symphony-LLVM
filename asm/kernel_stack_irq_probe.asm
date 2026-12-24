; Connect timer IRQ only. Vector 0x100. P means both stack banks passed.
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
    mov r1, 45
    store_8 [4096], r1

    mov r1, 0x4000
    wrctl KSP, r1
    mov sp, 0x3000
    mov r1, 0x1234
    push r1
    store_32 [0x3FF4], zr
    mov r1, 3
    out 1000
    wrctl STATUS, r1
wait:
    load_32 r1, [0x3FF4]
    cmp r1, 0
    je wait
returned:
    cmp sp, 0x2FFC
    jne user_error
    load_32 r1, [sp]
    cmp r1, 0x1234
    jne user_error
    load_32 r1, [0x3FF4]
    cmp r1, 0x5678
    jne memory_error
    rdctl r1, KSP
    cmp r1, 0x4000
    jne kernel_error
    rdctl r1, STATUS
    cmp r1, 3
    jne status_error
    mov r1, 80
    jmp report

@256
timer_entry:
    push flags
    push r1
    rdctl r1, CAUSE
    cmp r1, 1
    jne cause_error
    out zr
    cmp sp, 0x3FF8
    jne kernel_error
    rdctl r1, USP
    cmp r1, 0x2FFC
    jne user_error
    mov r1, 0x5678
    push r1
    pop r1
    pop r1
    pop flags
    iret

cause_error:
    mov r1, 67
    jmp report

kernel_error:
    mov r1, 75
    jmp report
user_error:
    mov r1, 85
    jmp report
memory_error:
    mov r1, 77
    jmp report
status_error:
    mov r1, 83
report:
    store_8 [4096], r1
stop:
    jmp stop
