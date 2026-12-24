; SPDX-License-Identifier: MIT
; Linux bFLT loads the text at a runtime address. Keep r7 as the text base.
    counter r7
    mov r1, 64
    mov r2, 1
    mov r3, message
    mov r4, message_end
    sub r4, r4, r3
    add r3, r3, r7
    trap

    sub sp, sp, 32
    mov r8, read_line
    add r8, r8, r7
read_line:
    mov r1, 63
    mov r2, 0
    mov r3, sp
    mov r4, 32
    trap

    ; Leave the line visible through a second user-space write.
    mov r4, r1
    mov r1, 64
    mov r2, 1
    mov r3, sp
    trap
    jmp r8

message:
    "Symphony /init OK\n"
message_end:
