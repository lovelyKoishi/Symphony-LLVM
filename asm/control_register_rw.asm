; Test the raw read/write ports before connecting the IRQ functions.
    mov r1, 17
    mov r2, 34
    mov r3, 51

    wrctl CAUSE, r1
    wrctl EPC, r2
    wrctl STATUS, r3

    rdctl r4, CAUSE
    rdctl r5, EPC
    rdctl r6, STATUS

idle:
    jmp idle
