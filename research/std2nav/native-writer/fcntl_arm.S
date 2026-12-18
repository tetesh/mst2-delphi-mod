/* Preserve all register/stack arguments and LR, then tail-call QNX fcntl. */
    .syntax unified
    .arm
    .text
    .align 2
    .global fcntl
    .type fcntl, %function
    .hidden native_writer_fcntl_target
fcntl:
    push {r0-r3, r4, lr}
    bl native_writer_fcntl_target
    mov ip, r0
    pop {r0-r3, r4, lr}
    bx ip
    .size fcntl, .-fcntl
    .section .note.GNU-stack,"",%progbits
