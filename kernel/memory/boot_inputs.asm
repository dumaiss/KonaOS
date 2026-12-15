; One read-only bootstrap packet. The build derives the records from declared
; backing, and the linked checker compares them with the named providers.
	.module boot_inputs
	.area _BOOT_CONST
_kos_boot_inputs::
	.include "bootstrap.inc"
