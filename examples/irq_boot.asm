; Symphony events-isa + IRQ minimal boot stub (@0 reset, @256 IRQ vector).
; Uses KSP = 0x00040000 (256 KiB) and USP = --stack-top (0x00080000 = 512 KiB).
    wrctl STATUS, zr
    out zr
    mov r1, 4
    lsl r1, r1, 16
    wrctl KSP, r1
    jmp __sym_start

@256
irq_vector:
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
    rdctl r2, EPC
    push r2
    mov r1, sp
    rdctl r2, CAUSE
    call __sym_exception_handler
    pop r2
    wrctl EPC, r2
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
