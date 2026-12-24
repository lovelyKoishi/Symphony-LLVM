; Timer IRQ only. Vector 0x100. Each task advances one hex digit per time slice.
; 0x2000/0x2004: saved stack pointers; 0x2008: current task; 0x200C: slice number.
; IRQ frame from low to high: EPC, flags, r13 ... r1 (15 words).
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
    mov r2, 65
    store_8 [4096], r2
    mov r2, 66
    store_8 [4192], r2
    mov r2, 48
    store_8 [4097], r2
    store_8 [4193], r2
    jmp boot

@256
timer_irq:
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
    rdctl r1, EPC
    push r1

    rdctl r1, CAUSE
    cmp r1, 1
    jne fail
    load_32 r1, [8204]
    add r1, r1, 1
    store_32 [8204], r1
    load_32 r1, [8200]
    lsl r2, r1, 2
    add r2, r2, 8192
    store_32 [r2], sp
    xor r1, r1, 1
    store_32 [8200], r1
    lsl r2, r1, 2
    add r2, r2, 8192
    load_32 sp, [r2]
    out 1000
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

boot:
    store_32 [8200], zr
    mov r1, 1
    store_32 [8204], r1

    ; Fabricate B's initial frame below its stack top at 0x4000.
    mov r1, 0x3FC4
    store_32 [8196], r1
    mov r2, 0x4000
clear_b:
    store_32 [r1], zr
    add r1, r1, 4
    cmp r1, r2
    jb clear_b
    mov r1, task
    store_32 [0x3FC4], r1
    mov r1, 4193
    store_32 [0x3FF4], r1  ; B's r3
    mov r1, 0xB22B
    store_32 [0x3FF0], r1  ; B's r4

    mov sp, 0x3000
    mov r1, 0
    mov r3, 4097
    mov r4, 0xA11A
    mov r7, 0
    mov r2, 1
    out 1000
    wrctl STATUS, r2
task:
    push r4
run:
    load_32 r5, [sp]
    cmp r5, r4
    jne fail

    load_32 r5, [8204]
    cmp r5, r7
    je run
    mov r7, r5
    add r1, r1, 1
    and r2, r1, 15
    cmp r2, 10
    jb digit
    add r2, r2, 7
digit:
    add r2, r2, 48
    store_8 [r3], r2
    jmp run

fail:
    wrctl STATUS, zr
    out zr
    mov r1, 69
    store_8 [4098], r1
stop:
    jmp stop
