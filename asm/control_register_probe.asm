; Start with an empty keyboard queue and the timer IRQ disconnected.
; P: STATUS passed. PK: keyboard CAUSE and EPC also passed.
; S: STATUS failed. C: unexpected CAUSE. E: unexpected EPC.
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
    store_8 [4097], zr

    wrctl STATUS, zr
    rdctl r4, STATUS
    and r4, r4, 1
    cmp r4, 0
    jne status_error

    mov r2, 1
    wrctl STATUS, r2
    rdctl r4, STATUS
    and r4, r4, 1
    cmp r4, 1
    jne status_error

    wrctl STATUS, zr
    rdctl r4, STATUS
    and r4, r4, 1
    cmp r4, 0
    jne status_error

    mov r1, 80
    store_8 [4096], r1
    wrctl STATUS, r2
idle:
    jmp idle

status_error:
    wrctl STATUS, zr
    mov r1, 83
    store_8 [4096], r1
stop:
    jmp stop

@256
keyboard_irq:
    rdctl r1, CAUSE
    cmp r1, 2
    jne cause_error
    rdctl r1, EPC
    mov r2, idle
    cmp r1, r2
    jne epc_error
    mov r1, 75
    jmp report
cause_error:
    mov r1, 67
    jmp report
epc_error:
    mov r1, 69
report:
    store_8 [4097], r1
drain:
    keyboard r3
    cmp r3, 0
    jne drain
    iret
