@ Entry point for carecam_ws: no CRT, no __libc_start_main (see the big comment in
@ carecam_ws.c for why). At kernel entry, sp points to argc, followed by argv[argc]
@ (NULL-terminated) - that's all cmain() needs; envp/auxv are not used.
.syntax unified
.text
.globl _start
.type _start, %function
_start:
	ldr r0, [sp]      @ argc
	add r1, sp, #4    @ argv
	bic sp, sp, #7    @ 8-byte stack alignment, belt-and-suspenders
	bl cmain
	mov r0, r0        @ exit_group(cmain's return value)
	mov r7, #248      @ SYS_exit_group
	svc #0
.hang:
	b .hang

.section .note.GNU-stack,"",%progbits
