; Standalone CODE aperture used to check added-provider execution.
	.module p3_c7_group
	.area _C7_GROWTH

	.globl c7_group_call

c7_group_call::
	call	c7_leaf
	inc	de
	ret

c7_leaf:
	ld	de,#0xC700
	ret
