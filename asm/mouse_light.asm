; Symphony LLVM backend 0.1. Big endian, 32-bit values/pointers.
__sym_start:
    mov sp, 256
    lsl sp, sp, 16
    call __sym_fn_main_0
__sym_halt:
    jmp __sym_halt
__sym_trap:
    jmp __sym_trap

; function main, frame 8 bytes
__sym_fn_main_0:
    push r13
    mov r13, sp
    sub sp, sp, 8
__sym_block_1:
    mov r1, 0
    mov r2, 2
    screen r1, r2
    mov r1, 2
    mov r2, 31
    screen r1, r2
    mov r1, 1
    mov r2, 1
    lsl r2, r2, 16
    screen r1, r2
    mov r1, 4208
    set_events r1
    mov r1, 0
    mov r8, r1
    mov r1, 0
    sub r12, r13, 4
    store_32 [r12], r1
    mov r1, 0
    mov r11, r1
    jmp __sym_block_2
__sym_block_2:
    jmp __sym_block_3
__sym_block_3:
    jmp __sym_block_4
__sym_block_4:
    jmp __sym_block_5
__sym_block_5:
    read_event r1
    mov r7, r1
    lsr r9, r7, 24
    mov r1, r9
    and r1, r1, 255
    mov r9, r1
    mov r1, r9
    mov r2, 12
    cmp r1, r2
    je __sym_switch_16
    mov r2, 4
    cmp r1, r2
    je __sym_switch_17
    mov r2, 5
    cmp r1, r2
    je __sym_switch_18
    mov r2, 6
    cmp r1, r2
    je __sym_switch_19
    jmp __sym_block_5
__sym_switch_16:
    jmp __sym_block_8
__sym_switch_17:
    jmp __sym_block_9
__sym_switch_18:
    mov r1, 0
    sub r12, r13, 8
    store_32 [r12], r1
    jmp __sym_block_10
__sym_switch_19:
    mov r1, 0
    mov r9, r1
    jmp __sym_block_6
__sym_block_6:
    mov r1, 1
    lsl r1, r1, 16
    or r1, r1, 12288
    mov r2, r9
    lsl r2, r2, 2
    add r1, r1, r2
    mov r7, r1
    mov r1, 0
    store_32 [r7], r1
    mov r1, 1
    lsl r1, r1, 16
    mov r2, r9
    lsl r2, r2, 2
    add r1, r1, r2
    mov r7, r1
    mov r1, 0
    store_32 [r7], r1
    add r7, r9, 1
    mov r2, 3072
    cmp r7, r2
    je __sym_edge_true_20
    mov r9, r7
    jmp __sym_block_6
__sym_edge_true_20:
    jmp __sym_block_7
__sym_block_7:
    mov r1, 0
    mov r11, r1
    jmp __sym_block_4
__sym_block_8:
    sub r12, r13, 8
    store_32 [r12], r8
    jmp __sym_block_10
__sym_block_9:
    mov r1, 1
    sub r12, r13, 8
    store_32 [r12], r1
    jmp __sym_block_10
__sym_block_10:
    and r10, r7, 1023
    lsr r7, r7, 10
    and r9, r7, 1023
    mov r2, 127
    cmp r10, r2
    ja __sym_cmp_yes_21
    mov r1, 0
    jmp __sym_cmp_done_22
__sym_cmp_yes_21:
    mov r1, 1
__sym_cmp_done_22:
    and r1, r1, 1
    mov r8, r1
    mov r2, 95
    cmp r9, r2
    ja __sym_cmp_yes_23
    mov r1, 0
    jmp __sym_cmp_done_24
__sym_cmp_yes_23:
    mov r1, 1
__sym_cmp_done_24:
    and r1, r1, 1
    mov r7, r1
    mov r1, r8
    cmp r1, 0
    jne __sym_select_yes_25
    mov r1, r7
    jmp __sym_select_done_26
__sym_select_yes_25:
    mov r1, 1
__sym_select_done_26:
    and r1, r1, 1
    mov r7, r1
    mov r1, r7
    cmp r1, 0
    jne __sym_edge_true_27
    jmp __sym_block_11
__sym_edge_true_27:
    sub r12, r13, 8
    load_32 r1, [r12]
    mov r8, r1
    jmp __sym_block_3
__sym_block_11:
    lsl r7, r9, 7
    or r8, r7, r10
    mov r2, 0
    cmp r11, r2
    je __sym_edge_true_28
    jmp __sym_block_12
__sym_edge_true_28:
    jmp __sym_block_13
__sym_block_12:
    mov r1, 1
    lsl r1, r1, 16
    or r1, r1, 12288
    sub r12, r13, 4
    load_32 r2, [r12]
    add r1, r1, r2
    mov r7, r1
    load_8 r9, [r7]
    and r9, r9, 255
    mov r1, 1
    lsl r1, r1, 16
    sub r12, r13, 4
    load_32 r2, [r12]
    add r1, r1, r2
    mov r7, r1
    store_8 [r7], r9
    jmp __sym_block_13
__sym_block_13:
    sub r12, r13, 8
    load_32 r1, [r12]
    mov r2, 0
    cmp r1, r2
    je __sym_edge_true_29
    jmp __sym_block_14
__sym_edge_true_29:
    jmp __sym_block_15
__sym_block_14:
    mov r1, 1
    lsl r1, r1, 16
    or r1, r1, 12288
    mov r2, r8
    add r1, r1, r2
    mov r7, r1
    mov r1, 31
    store_8 [r7], r1
    jmp __sym_block_15
__sym_block_15:
    mov r1, 1
    lsl r1, r1, 16
    mov r2, r8
    add r1, r1, r2
    mov r7, r1
    mov r1, 255
    store_8 [r7], r1
    sub r12, r13, 4
    store_32 [r12], r8
    sub r12, r13, 8
    load_32 r1, [r12]
    mov r8, r1
    mov r1, 1
    mov r11, r1
    jmp __sym_block_2

; Global addresses (zero tail uses initially zeroed RAM).
; framebuffer = 65536
; canvas = 77824
