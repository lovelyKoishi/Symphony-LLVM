; Timer + keyboard IRQs, vector 0x100. OUT reloads/acknowledges the timer.
; Screen: ASCII8 at 0x1000. Row 0 shows UTC+8, rows 1–39 are the typewriter.
; The foreground idles. The IRQ handler can use the general registers and stack.
    wrctl STATUS, zr
    mov sp, 0x3000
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
clear_screen:
    store_32 [r1], zr
    add r1, r1, 4
    cmp r1, 7936
    jb clear_screen
    mov r1, 4192
    store_32 [8192], r1
    call draw_clock
    out 250
    mov r1, 1
    wrctl STATUS, r1
idle:
    jmp idle

@256
irq:
    rdctl r1, CAUSE
    cmp r1, 1
    je timer_irq
    cmp r1, 2
    je keyboard_irq
    iret

timer_irq:
    out 250
    call draw_clock
    iret

keyboard_irq:
    keyboard r1
    cmp r1, 0
    je keyboard_done
    and r2, r1, 256
    cmp r2, 0
    je keyboard_irq
    and r1, r1, 255
    load_32 r4, [8192]
    cmp r1, 10
    je newline
    cmp r1, 13
    je backspace
    cmp r1, 32
    jb keyboard_irq
    cmp r1, 126
    ja keyboard_irq
    store_8 [r4], r1
    add r4, r4, 1
    jmp advance

newline:
    sub r5, r4, 4096
    mod r5, r5, 96
    add r4, r4, 96
    sub r4, r4, r5
advance:
    cmp r4, 7936
    jb save_cursor
    call scroll_text
    mov r4, 7840
    jmp save_cursor

backspace:
    cmp r4, 4192
    je keyboard_irq
    sub r4, r4, 1
    store_8 [r4], zr
save_cursor:
    store_32 [8192], r4
    jmp keyboard_irq
keyboard_done:
    iret

scroll_text:
    mov r4, 4192
    mov r5, 4288
copy_row_words:
    load_32 r6, [r5]
    store_32 [r4], r6
    add r4, r4, 4
    add r5, r5, 4
    cmp r5, 7936
    jb copy_row_words
clear_last_row:
    store_32 [r4], zr
    add r4, r4, 4
    cmp r4, 7936
    jb clear_last_row
    ret

draw_clock:
    time_0 r1
    time_1 r2
    mov r3, 0
    mov r4, 0
    mov r5, 64
    mov r7, 0x3B9A
    lsl r7, r7, 16
    or r7, r7, 0xCA00
    mov r8, 1
    lsl r8, r8, 16
    or r8, r8, 0x5180

    ; Divide the full 64-bit nanosecond reading by 10^9.
    ; Keep the quotient reduced modulo 86400 seconds as we go.
divide_bit:
    lsr r6, r2, 31
    lsl r3, r3, 1
    or r3, r3, r6
    lsl r2, r2, 1
    lsr r6, r1, 31
    or r2, r2, r6
    lsl r1, r1, 1
    lsl r4, r4, 1
    cmp r3, r7
    jb reduce_day
    sub r3, r3, r7
    add r4, r4, 1
reduce_day:
    cmp r4, r8
    jb next_bit
    sub r4, r4, r8
next_bit:
    sub r5, r5, 1
    cmp r5, 0
    jne divide_bit

    add r3, r4, 28800
    mod r3, r3, r8
    mov r4, 4096
    div r5, r3, 3600
    call two_digits
    mov r6, 58
    store_8 [r4], r6
    add r4, r4, 1
    div r5, r3, 60
    mod r5, r5, 60
    call two_digits
    mov r6, 58
    store_8 [r4], r6
    add r4, r4, 1
    mod r5, r3, 60
    call two_digits
    ret

two_digits:
    div r6, r5, 10
    add r6, r6, 48
    store_8 [r4], r6
    add r4, r4, 1
    mod r6, r5, 10
    add r6, r6, 48
    store_8 [r4], r6
    add r4, r4, 1
    ret
