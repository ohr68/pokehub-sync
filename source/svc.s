@ Luma3DS's own system call 0xB0, which libctru doesn't declare: op 0 takes over a system
@ service's client session (r1: where the handle goes, r2: the service's name).
	.arm
	.align 2
	.global svcControlService
	.type svcControlService, %function
svcControlService:
	svc 0xB0
	bx lr
