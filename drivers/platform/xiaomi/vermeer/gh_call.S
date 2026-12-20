/* SPDX-License-Identifier: GPL-2.0-only */
/* SM8550 Gunyah v1 encodes the operation in the HVC immediate. */
#include <linux/linkage.h>
#include <asm/asm-offsets.h>
#include <asm/assembler.h>

	.macro vermeer_hvc name, op
SYM_FUNC_START(\name)
	/* x0..x3 are arguments. Preserve the result pointer and shadow stack. */
	stp	x4, x18, [sp, #-16]!
	mov	x4, xzr
	mov	x5, xzr
	mov	x6, xzr
	mov	x7, xzr
	hvc	#\op
	ldp	x4, x18, [sp], #16
	stp	x0, x1, [x4, #ARM_SMCCC_RES_X0_OFFS]
	stp	x2, x3, [x4, #ARM_SMCCC_RES_X2_OFFS]
	ret
SYM_FUNC_END(\name)
	.endm

	vermeer_hvc vermeer_gh_identify, 0x6000
	vermeer_hvc vermeer_gh_send, 0x601b
	vermeer_hvc vermeer_gh_recv, 0x601c
