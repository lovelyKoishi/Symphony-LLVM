; Wait for W, then press a key within 3 seconds. TK means timer then keyboard.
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
    store_8 [4097], zr
    store_8 [4098], zr
    mov r1, 87
    store_8 [4096], r1

    mov r1, 100
    out r1
    time_0 r3
    mov r4, 0xB2D0
    lsl r4, r4, 16
    or r4, r4, 0x5E00
wait:
    time_0 r5
    sub r5, r5, r3
    cmp r5, r4
    jb wait

    mov r2, 1
    mov r6, 0
    wrctl STATUS, r2
idle:
    jmp idle

@256
irq:
    rdctl r1, CAUSE
    cmp r6, 0
    jne expect_keyboard
    cmp r1, 1
    jne fail
    out zr
    mov r6, 1
    mov r1, 84
    store_8 [4096], r1
    iret

expect_keyboard:
    cmp r1, 2
    jne fail
drain:
    keyboard r3
    cmp r3, 0
    jne drain
    mov r1, 75
    store_8 [4097], r1
    mov r6, 2
    iret

fail:
    mov r7, r1
    rdctl r8, EPC
    mov r1, 69
    store_8 [4098], r1
stop:
    jmp stop
