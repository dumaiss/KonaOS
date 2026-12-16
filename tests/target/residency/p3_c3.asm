	.module p3_c3
	.globl _kernel_boot_prepare, _kos_boot_inputs
	.area _VIEW_BOOT
c3_boot_prepare::
	ld	hl,#_kos_boot_inputs
	call	_kernel_boot_prepare
c3_boot_done::
	halt
