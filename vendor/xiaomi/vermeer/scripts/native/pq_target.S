// SPDX-License-Identifier: GPL-2.0-only
// OS4.0.2.0.XNKCNXM only. Enter Output::pickColorProfile immediately
// after getBestDataspace, with the original prologue and stack intact.
// w21 is saved by the caller and receives the return value at resume.
.text
.global pq_target
pq_target:
	mov	w21, w0
	ldr	x0, [x19, #856]		// Output::getRenderSurface()
	cbz	x0, done
	ldr	x0, [x0, #16]		// Same Display as RenderSurface::initialize()
	ldr	x8, [x0]
	ldr	x8, [x8, #32]		// Display::isVirtual()
	blr	x8
	tbnz	w0, #0, done

	ldr	x0, [x19, #856]
	ldur	w8, [x29, #-4]		// Normalized HDR dataspace out parameter
	mov	w9, #0x9c60000		// BT2020_PQ, including limited-range PQ
	cmp	w8, w9
	mov	w1, #43			// RGBA_1010102
	mov	w9, #1			// Stock RGBA_8888 after leaving PQ
	csel	w1, w1, w9, eq
	bl	set_format		// RenderSurface::setBufferPixelFormat
done:
	mov	w0, w21
	sub	x8, x29, #16		// Displaced instruction at 0x5dd2dc
	b	resume
