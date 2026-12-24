; SPDX-License-Identifier: MIT
; Minimal MMU ELF /init probe: verifies ELF loading, syscalls, fork(), and Copy-on-Write.
; Linked/loaded at virtual address 0x00010000 (code + data in page 0x10000..0x11fff).

    ; r7 = runtime base address (0x00010000)
    counter r7

    ; write(1, msg_init, len)
    mov r1, 64
    mov r2, 1
    mov r3, msg_init
    add r3, r3, r7
    mov r4, msg_init_end
    sub r4, r4, msg_init
    trap

    ; Initialize cow_var (at r7 + 0x1000) = 0x12345678
    mov r8, 4096
    add r8, r8, r7
    mov r9, 4660
    lsl r9, r9, 16
    or r9, r9, 22136
    store_32 [r8], r9

    ; fork() via clone(SIGCHLD=17, stack=0, ptid=0, tls=0, ctid=0)
    mov r1, 220
    mov r2, 17
    mov r3, 0
    mov r4, 0
    mov r5, 0
    mov r6, 0
    trap

    ; If r1 == 0 -> child; else -> parent
    cmp r1, 0
    mov r11, child_path
    add r11, r11, r7
    je 112

parent_path:
    ; wait4(-1, 0, 0, 0)
    mov r1, 260
    not r2, zr
    mov r3, 0
    mov r4, 0
    mov r5, 0
    trap

    ; Verify cow_var is STILL 0x12345678 (unmodified by child!)
    load_32 r10, [r8]
    cmp r10, r9
    mov r11, parent_ok
    add r11, r11, r7
    je 112

    ; COW failed!
    mov r1, 64
    mov r2, 1
    mov r3, msg_fail
    add r3, r3, r7
    mov r4, msg_fail_end
    sub r4, r4, msg_fail
    trap
    mov r11, hang_loop
    add r11, r11, r7
    jmp r11

parent_ok:
    mov r1, 64
    mov r2, 1
    mov r3, msg_parent
    add r3, r3, r7
    mov r4, msg_parent_end
    sub r4, r4, msg_parent
    trap

hang_loop:
    mov r11, hang_loop
    add r11, r11, r7
    jmp r11

child_path:
    ; Overwrite cow_var with 0xCAFEBABE (triggers Copy-on-Write page fault!)
    mov r10, 51966
    lsl r10, r10, 16
    or r10, r10, 47806
    store_32 [r8], r10

    ; Read back and verify 0xCAFEBABE
    load_32 r12, [r8]
    cmp r12, r10
    mov r11, child_ok
    add r11, r11, r7
    je 112
    mov r1, 93
    mov r2, 1
    trap

child_ok:
    mov r1, 64
    mov r2, 1
    mov r3, msg_child
    add r3, r3, r7
    mov r4, msg_child_end
    sub r4, r4, msg_child
    trap

    ; exit(0)
    mov r1, 93
    mov r2, 0
    trap

msg_init:
    "Symphony MMU ELF /init OK\n"
msg_init_end:
msg_child:
    "Symphony MMU fork+COW child OK\n"
msg_child_end:
msg_parent:
    "Symphony MMU fork+COW parent OK\n"
msg_parent_end:
msg_fail:
    "Symphony MMU COW FAILED\n"
msg_fail_end:
