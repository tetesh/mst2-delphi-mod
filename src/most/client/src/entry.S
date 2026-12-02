.syntax unified
.text
.global _start
.type _start,%function
_start:
    mov r2,sp
    mov r3,r0
    ldr r0,[sp]
    add r1,sp,#4
    bl probe_main
    bl _exit
.size _start,.-_start
