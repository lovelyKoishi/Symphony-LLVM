; Use the timer IRQ and ASCII8 screen. Leave the keyboard idle.
; The three digits are STATUS.IE at IRQ entry, after clearing it, and after iret.
    wrctl STATUS, zr
    out zr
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

    mov r1, 87
    store_8 [4096], r1
    mov r1, 45
    store_8 [4097], r1
    store_8 [4098], r1
    store_8 [4099], zr

    mov r8, 0
    mov r1, 4
    out r1
    mov r1, 1
    wrctl STATUS, r1
wait_for_irq:
    cmp r8, 0
    je wait_for_irq

    rdctl r2, STATUS
    and r2, r2, 1
    add r2, r2, 48
    store_8 [4098], r2
stop:
    jmp stop

@256
timer_irq:
    rdctl r2, STATUS
    and r2, r2, 1
    add r2, r2, 48
    rdctl r3, CAUSE
    cmp r3, 1
    jne wrong_cause
    store_8 [4096], r2

    wrctl STATUS, zr
    out zr
    rdctl r2, STATUS
    and r2, r2, 1
    add r2, r2, 48
    store_8 [4097], r2
    mov r8, 1
    iret

wrong_cause:
    mov r2, 67
    store_8 [4096], r2
    jmp stop
