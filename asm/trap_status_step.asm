    mov sp, 4096
    mov r1, 8192
    wrctl KSP, r1
    mov r1, 3
    wrctl STATUS, r1
    trap
    rdctl r3, STATUS
stop:
    jmp stop

@256
    rdctl r2, STATUS
    mov r4, sp
    iret
