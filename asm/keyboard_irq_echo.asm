; Keyboard IRQ echo. Vector 0x100, iret opcode 0x08000000.
; The idle loop uses no registers. The interrupt handler owns r1-r3 and flags.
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
    mov r1, 4096
    store_32 [8192], r1

idle:
    jmp idle

@256
keyboard_irq:
    keyboard r1
    cmp r1, 0
    je irq_return
    and r2, r1, 256
    cmp r2, 0
    je keyboard_irq
    and r1, r1, 255
    cmp r1, 32
    jb keyboard_irq
    cmp r1, 126
    ja keyboard_irq

    load_32 r2, [8192]
    store_8 [r2], r1
    add r2, r2, 1
    cmp r2, 7936
    jb save_cursor
    mov r2, 4096
save_cursor:
    store_32 [8192], r2
    jmp keyboard_irq

irq_return:
    U32 0x08000000
