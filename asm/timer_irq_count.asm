; Timer IRQ test. Route each out write to the timer reload input.
; A reload also clears timer_pending. IRQ vector 0x100, iret 0x08000000.
; r1 is the IRQ count; r3 is the number of timer ticks between interrupts.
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

    mov r2, 48
    store_8 [4096], r2
    mov r1, 0

    ; Set the reload value here (1000 timer ticks by default).
    mov r3, 1000
    out r3

idle:
    jmp idle

@256
timer_irq:
    add r1, r1, 1
    and r2, r1, 15
    cmp r2, 10
    jb decimal_digit
    add r2, r2, 7
decimal_digit:
    add r2, r2, 48
    store_8 [4096], r2
    out r3
    U32 0x08000000
