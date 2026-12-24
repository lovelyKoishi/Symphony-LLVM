; ASCII8 framebuffer at byte address 0x1000.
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

    mov r2, 72
    store_8 [4096], r2
    mov r2, 73
    store_8 [4097], r2
    mov r2, 33
    store_8 [4098], r2
idle:
    jmp idle
