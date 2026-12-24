; Symphony LLVM backend 0.1. Big endian, 32-bit values/pointers.
__sym_start:
    mov sp, 256
    lsl sp, sp, 16
    call __sym_fn_main_0
__sym_halt:
    jmp __sym_halt
__sym_trap:
    jmp __sym_trap

; function main, frame 24 bytes
__sym_fn_main_0:
    push r13
    mov r13, sp
    sub sp, sp, 24
__sym_block_1:
    mov r1, 0
    mov r2, 0
    screen r1, r2
    mov r1, 1
    mov r2, 1
    lsl r2, r2, 16
    screen r1, r2
    mov r1, 2
    mov r2, 255
    lsl r2, r2, 16
    or r2, r2, 65535
    screen r1, r2
    mov r1, 3
    mov r2, 0
    screen r1, r2
    mov r1, 8176
    set_events r1
    mov r1, 77
    and r1, r1, 255
    mov r10, r1
    mov r1, 0
    mov r7, r1
    mov r1, 1
    lsl r1, r1, 16
    or r1, r1, 3840
    mov r9, r1
    jmp __sym_block_2
__sym_block_2:
    mov r1, r9
    mov r2, 1
    add r1, r1, r2
    mov r9, r1
    add r8, r7, 1
    mov r1, 1
    lsl r1, r1, 16
    mov r2, r7
    add r1, r1, r2
    mov r7, r1
    store_8 [r7], r10
    load_8 r7, [r9]
    and r7, r7, 255
    mov r2, 39
    cmp r8, r2
    je __sym_edge_true_17
    and r7, r7, 255
    mov r10, r7
    mov r7, r8
    jmp __sym_block_2
__sym_edge_true_17:
    mov r1, 88
    and r1, r1, 255
    mov r10, r1
    mov r1, 192
    mov r7, r1
    mov r1, 1
    lsl r1, r1, 16
    or r1, r1, 3880
    mov r9, r1
    jmp __sym_block_3
__sym_block_3:
    mov r1, r9
    mov r2, 1
    add r1, r1, r2
    mov r9, r1
    add r8, r7, 1
    mov r1, 1
    lsl r1, r1, 16
    mov r2, r7
    add r1, r1, r2
    mov r7, r1
    store_8 [r7], r10
    load_8 r7, [r9]
    and r7, r7, 255
    mov r2, 228
    cmp r8, r2
    je __sym_edge_true_18
    and r7, r7, 255
    mov r10, r7
    mov r7, r8
    jmp __sym_block_3
__sym_edge_true_18:
    mov r1, 76
    and r1, r1, 255
    mov r10, r1
    mov r1, 288
    mov r7, r1
    mov r1, 1
    lsl r1, r1, 16
    or r1, r1, 3917
    mov r9, r1
    jmp __sym_block_4
__sym_block_4:
    mov r1, r9
    mov r2, 1
    add r1, r1, r2
    mov r9, r1
    add r8, r7, 1
    mov r1, 1
    lsl r1, r1, 16
    mov r2, r7
    add r1, r1, r2
    mov r7, r1
    store_8 [r7], r10
    load_8 r7, [r9]
    and r7, r7, 255
    mov r2, 301
    cmp r8, r2
    je __sym_edge_true_19
    and r7, r7, 255
    mov r10, r7
    mov r7, r8
    jmp __sym_block_4
__sym_edge_true_19:
    mov r1, 0
    sub r12, r13, 4
    store_32 [r12], r1
    mov r1, 0
    sub r12, r13, 8
    store_32 [r12], r1
    mov r1, 0
    mov r8, r1
    jmp __sym_block_5
__sym_block_5:
    jmp __sym_block_6
__sym_block_6:
    read_event r1
    mov r9, r1
    lsr r11, r9, 24
    mov r2, 255
    cmp r11, r2
    je __sym_cmp_yes_20
    mov r1, 0
    jmp __sym_cmp_done_21
__sym_cmp_yes_20:
    mov r1, 1
__sym_cmp_done_21:
    and r1, r1, 1
    mov r10, r1
    mov r2, 62208
    lsl r2, r2, 16
    add r7, r9, r2
    mov r2, 63232
    lsl r2, r2, 16
    cmp r7, r2
    jb __sym_cmp_yes_22
    mov r1, 0
    jmp __sym_cmp_done_23
__sym_cmp_yes_22:
    mov r1, 1
__sym_cmp_done_23:
    and r1, r1, 1
    mov r7, r1
    or r7, r10, r7
    and r7, r7, 1
    mov r1, r7
    cmp r1, 0
    jne __sym_edge_true_24
    jmp __sym_block_7
__sym_edge_true_24:
    jmp __sym_block_6
__sym_block_7:
    and r7, r9, 1023
    lsr r9, r9, 10
    and r10, r9, 1023
    mov r1, r11
    mov r2, 4
    cmp r1, r2
    je __sym_switch_25
    mov r2, 5
    cmp r1, r2
    je __sym_switch_26
    mov r2, 6
    cmp r1, r2
    je __sym_switch_27
    mov r2, 7
    cmp r1, r2
    je __sym_switch_28
    mov r2, 8
    cmp r1, r2
    je __sym_switch_29
    mov r2, 9
    cmp r1, r2
    je __sym_switch_30
    jmp __sym_block_13
__sym_switch_25:
    sub r12, r13, 4
    load_32 r1, [r12]
    sub r12, r13, 12
    store_32 [r12], r1
    sub r12, r13, 8
    load_32 r1, [r12]
    sub r12, r13, 16
    store_32 [r12], r1
    mov r1, 1
    sub r12, r13, 20
    store_32 [r12], r1
    jmp __sym_block_14
__sym_switch_26:
    jmp __sym_block_8
__sym_switch_27:
    jmp __sym_block_9
__sym_switch_28:
    jmp __sym_block_10
__sym_switch_29:
    jmp __sym_block_11
__sym_switch_30:
    jmp __sym_block_12
__sym_block_8:
    sub r12, r13, 4
    load_32 r1, [r12]
    sub r12, r13, 12
    store_32 [r12], r1
    sub r12, r13, 8
    load_32 r1, [r12]
    sub r12, r13, 16
    store_32 [r12], r1
    mov r1, 0
    sub r12, r13, 20
    store_32 [r12], r1
    jmp __sym_block_14
__sym_block_9:
    sub r12, r13, 4
    load_32 r1, [r12]
    sub r12, r13, 12
    store_32 [r12], r1
    mov r1, 1
    sub r12, r13, 16
    store_32 [r12], r1
    sub r12, r13, 20
    store_32 [r12], r8
    jmp __sym_block_14
__sym_block_10:
    sub r12, r13, 4
    load_32 r1, [r12]
    sub r12, r13, 12
    store_32 [r12], r1
    mov r1, 0
    sub r12, r13, 16
    store_32 [r12], r1
    sub r12, r13, 20
    store_32 [r12], r8
    jmp __sym_block_14
__sym_block_11:
    mov r1, 1
    sub r12, r13, 12
    store_32 [r12], r1
    sub r12, r13, 8
    load_32 r1, [r12]
    sub r12, r13, 16
    store_32 [r12], r1
    sub r12, r13, 20
    store_32 [r12], r8
    jmp __sym_block_14
__sym_block_12:
    mov r1, 0
    sub r12, r13, 12
    store_32 [r12], r1
    sub r12, r13, 8
    load_32 r1, [r12]
    sub r12, r13, 16
    store_32 [r12], r1
    sub r12, r13, 20
    store_32 [r12], r8
    jmp __sym_block_14
__sym_block_13:
    sub r12, r13, 4
    load_32 r1, [r12]
    sub r12, r13, 12
    store_32 [r12], r1
    sub r12, r13, 8
    load_32 r1, [r12]
    sub r12, r13, 16
    store_32 [r12], r1
    sub r12, r13, 20
    store_32 [r12], r8
    jmp __sym_block_14
__sym_block_14:
    div r8, r7, 1000
    mov r1, r8
    and r1, r1, 255
    mov r8, r1
    or r8, r8, 48
    and r8, r8, 255
    mov r2, 1
    lsl r2, r2, 16
    or r2, r2, 195
    store_8 [r2], r8
    div r8, r7, 100
    mod r8, r8, 10
    mov r1, r8
    and r1, r1, 255
    mov r8, r1
    or r8, r8, 48
    and r8, r8, 255
    mov r2, 1
    lsl r2, r2, 16
    or r2, r2, 196
    store_8 [r2], r8
    mov r1, r7
    mov r9, r1
    div r8, r9, 10
    mod r7, r8, 10
    mov r1, r7
    and r1, r1, 255
    mov r7, r1
    or r7, r7, 48
    and r7, r7, 255
    mov r2, 1
    lsl r2, r2, 16
    or r2, r2, 197
    store_8 [r2], r7
    mul r7, r8, 10
    sub r7, r9, r7
    mov r1, r7
    and r1, r1, 255
    mov r7, r1
    or r7, r7, 48
    and r7, r7, 255
    mov r2, 1
    lsl r2, r2, 16
    or r2, r2, 198
    store_8 [r2], r7
    div r7, r10, 1000
    mov r1, r7
    and r1, r1, 255
    mov r7, r1
    or r7, r7, 48
    and r7, r7, 255
    mov r2, 1
    lsl r2, r2, 16
    or r2, r2, 204
    store_8 [r2], r7
    div r7, r10, 100
    mod r7, r7, 10
    mov r1, r7
    and r1, r1, 255
    mov r7, r1
    or r7, r7, 48
    and r7, r7, 255
    mov r2, 1
    lsl r2, r2, 16
    or r2, r2, 205
    store_8 [r2], r7
    mov r1, r10
    mov r9, r1
    div r8, r9, 10
    mod r7, r8, 10
    mov r1, r7
    and r1, r1, 255
    mov r7, r1
    or r7, r7, 48
    and r7, r7, 255
    mov r2, 1
    lsl r2, r2, 16
    or r2, r2, 206
    store_8 [r2], r7
    mul r7, r8, 10
    sub r7, r9, r7
    mov r1, r7
    and r1, r1, 255
    mov r7, r1
    or r7, r7, 48
    and r7, r7, 255
    mov r2, 1
    lsl r2, r2, 16
    or r2, r2, 207
    store_8 [r2], r7
    mov r1, 1
    lsl r1, r1, 16
    or r1, r1, 4040
    mov r2, r11
    lsl r2, r2, 2
    add r1, r1, r2
    mov r7, r1
    mov r1, r7
    mov r2, 65535
    lsl r2, r2, 16
    or r2, r2, 65520
    add r1, r1, r2
    mov r7, r1
    load_32 r9, [r7]
    load_8 r10, [r9]
    and r10, r10, 255
    mov r2, 0
    cmp r10, r2
    je __sym_edge_true_31
    mov r1, 217
    mov r7, r1
    jmp __sym_block_15
__sym_edge_true_31:
    jmp __sym_block_16
__sym_block_15:
    mov r1, r9
    mov r2, 1
    add r1, r1, r2
    mov r9, r1
    add r8, r7, 1
    mov r1, 1
    lsl r1, r1, 16
    mov r2, r7
    add r1, r1, r2
    mov r7, r1
    store_8 [r7], r10
    load_8 r10, [r9]
    and r10, r10, 255
    mov r2, 0
    cmp r10, r2
    je __sym_edge_true_32
    mov r7, r8
    jmp __sym_block_15
__sym_edge_true_32:
    jmp __sym_block_16
__sym_block_16:
    sub r12, r13, 20
    load_32 r1, [r12]
    and r1, r1, 255
    mov r7, r1
    or r7, r7, 48
    and r7, r7, 255
    mov r2, 1
    lsl r2, r2, 16
    or r2, r2, 290
    store_8 [r2], r7
    sub r12, r13, 16
    load_32 r1, [r12]
    and r1, r1, 255
    mov r7, r1
    or r7, r7, 48
    and r7, r7, 255
    mov r2, 1
    lsl r2, r2, 16
    or r2, r2, 295
    store_8 [r2], r7
    sub r12, r13, 12
    load_32 r1, [r12]
    and r1, r1, 255
    mov r7, r1
    or r7, r7, 48
    and r7, r7, 255
    mov r2, 1
    lsl r2, r2, 16
    or r2, r2, 300
    store_8 [r2], r7
    sub r12, r13, 12
    load_32 r1, [r12]
    sub r12, r13, 4
    store_32 [r12], r1
    sub r12, r13, 16
    load_32 r1, [r12]
    sub r12, r13, 8
    store_32 [r12], r1
    sub r12, r13, 20
    load_32 r1, [r12]
    mov r8, r1
    jmp __sym_block_5

; Global addresses (zero tail uses initially zeroed RAM).
; framebuffer = 65536
; .str = 69376
; .str.1 = 69416
; .str.2 = 69453
; .str.3 = 69467
; .str.4 = 69479
; .str.5 = 69491
; .str.6 = 69503
; .str.7 = 69515
; .str.8 = 69527
; .str.9 = 69539
; .str.10 = 69551
; .str.11 = 69563
; switch.table.main = 69576
@65536
@69376
U8 77
U8 111
U8 117
U8 115
U8 101
U8 32
U8 84
U8 114
U8 97
U8 99
U8 107
U8 101
U8 114
U8 32
U8 40
U8 109
U8 111
U8 118
U8 101
U8 32
U8 111
U8 114
U8 32
U8 99
U8 108
U8 105
U8 99
U8 107
U8 32
U8 111
U8 110
U8 32
U8 115
U8 99
U8 114
U8 101
U8 101
U8 110
U8 41
U8 0
U8 88
U8 58
U8 32
U8 48
U8 48
U8 48
U8 48
U8 32
U8 32
U8 89
U8 58
U8 32
U8 48
U8 48
U8 48
U8 48
U8 32
U8 32
U8 69
U8 86
U8 69
U8 78
U8 84
U8 58
U8 32
U8 78
U8 79
U8 78
U8 69
U8 32
U8 32
U8 32
U8 32
U8 32
U8 32
U8 32
U8 0
U8 76
U8 58
U8 48
U8 32
U8 32
U8 82
U8 58
U8 48
U8 32
U8 32
U8 77
U8 58
U8 48
U8 0
U8 76
U8 69
U8 70
U8 84
U8 95
U8 68
U8 79
U8 87
U8 78
U8 32
U8 32
U8 0
U8 76
U8 69
U8 70
U8 84
U8 95
U8 85
U8 80
U8 32
U8 32
U8 32
U8 32
U8 0
U8 82
U8 73
U8 71
U8 72
U8 84
U8 95
U8 68
U8 79
U8 87
U8 78
U8 32
U8 0
U8 82
U8 73
U8 71
U8 72
U8 84
U8 95
U8 85
U8 80
U8 32
U8 32
U8 32
U8 0
U8 77
U8 73
U8 68
U8 95
U8 68
U8 79
U8 87
U8 78
U8 32
U8 32
U8 32
U8 0
U8 77
U8 73
U8 68
U8 95
U8 85
U8 80
U8 32
U8 32
U8 32
U8 32
U8 32
U8 0
U8 83
U8 67
U8 82
U8 79
U8 76
U8 76
U8 95
U8 68
U8 79
U8 87
U8 78
U8 0
U8 83
U8 67
U8 82
U8 79
U8 76
U8 76
U8 95
U8 85
U8 80
U8 32
U8 32
U8 0
U8 77
U8 79
U8 86
U8 69
U8 32
U8 32
U8 32
U8 32
U8 32
U8 32
U8 32
U8 0
U8 0
U8 0
U8 1
U8 15
U8 91
U8 0
U8 1
U8 15
U8 103
U8 0
U8 1
U8 15
U8 115
U8 0
U8 1
U8 15
U8 127
U8 0
U8 1
U8 15
U8 139
U8 0
U8 1
U8 15
U8 151
U8 0
U8 1
U8 15
U8 163
U8 0
U8 1
U8 15
U8 175
U8 0
U8 1
U8 15
U8 187
