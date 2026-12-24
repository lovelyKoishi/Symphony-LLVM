; Disconnect external IRQs. Vector 0x100. Each digit marks one passed trap.
; Expected screen: -- -> 0- -> 01. Any error is shown in the third cell.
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
    mov r1, 45
    store_8 [4096], r1
    store_8 [4097], r1
    store_8 [4098], zr

    mov r1, 41
    mov r2, after_off
    cmp r1, 0
    trap
after_off:
    je flags_error
    cmp r1, 42
    jne result_error
    rdctl r4, STATUS
    and r4, r4, 1
    cmp r4, 0
    jne ie_error
    mov r1, 48
    store_8 [4096], r1

    mov r3, 1
    wrctl STATUS, r3
    mov r1, 98
    mov r2, after_on
    cmp r1, 0
    trap
after_on:
    je flags_error
    cmp r1, 99
    jne result_error
    rdctl r4, STATUS
    and r4, r4, 1
    cmp r4, 1
    jne ie_error
    cmp sp, 0x3000
    jne stack_error
    mov r1, 49
    store_8 [4097], r1
idle:
    jmp idle

@256
trap_entry:
    push flags
    rdctl r4, CAUSE
    cmp r4, 3
    jne cause_error
    rdctl r4, EPC
    cmp r4, r2
    jne epc_error
    rdctl r4, STATUS
    and r4, r4, 1
    cmp r4, 0
    jne ie_error
    add r1, r1, 1
    pop flags
    iret

cause_error:
    mov r5, 67
    jmp report
epc_error:
    mov r5, 69
    jmp report
ie_error:
    mov r5, 73
    jmp report
flags_error:
    mov r5, 70
    jmp report
result_error:
    mov r5, 82
    jmp report
stack_error:
    mov r5, 83
report:
    wrctl STATUS, zr
    store_8 [4098], r5
stop:
    jmp stop
