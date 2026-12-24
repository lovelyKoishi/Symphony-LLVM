    mov r1, 1
    wrctl STATUS, r1
    out r1
wait_irq:
    jmp wait_irq

@256
    wrctl STATUS, zr
    out zr
    iret
