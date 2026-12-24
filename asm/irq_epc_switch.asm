; Connect only timer IRQ. OUT reloads the timer; OUT 0 stops and acknowledges it.
; Vector 0x100. A -> B passes. C/E/W indicate CAUSE/captured EPC/EPC write failure.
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

    mov r1, 65
    store_8 [4096], r1
    mov r3, 1000
    out r3
    mov r2, 1
    wrctl STATUS, r2
task_a:
    jmp task_a

task_b:
    mov r1, 66
    store_8 [4096], r1
task_b_idle:
    jmp task_b_idle

@256
timer_irq:
    rdctl r1, CAUSE
    cmp r1, 1
    jne cause_error
    out zr
    rdctl r4, EPC
    mov r2, task_a
    cmp r4, r2
    jne capture_error
    mov r5, task_b
    wrctl EPC, r5
    rdctl r6, EPC
    cmp r6, r5
    jne write_error
    iret

cause_error:
    mov r1, 67
    jmp report
capture_error:
    mov r1, 69
    jmp report
write_error:
    mov r1, 87
report:
    store_8 [4096], r1
stop:
    jmp stop
