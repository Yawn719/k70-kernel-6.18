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
	mov	w9, #0xa060000		// BT2020_HLG, including limited-range HLG
	ccmp	w8, w9, #4, ne		// Z=1 if PQ or HLG
	mov	w1, #43			// RGBA_1010102
	mov	w9, #1			// Stock RGBA_8888 after leaving HDR
	csel	w1, w1, w9, eq
	bne	set_fmt
	// Route-B composer3 scans out the client target with SDR gamma/CTM.
	// Keep 10-bit RGBA_1010102 for precision, but clear hdrDataspace so
	// RenderEngine tone-maps PQ/HLG into DISPLAY_P3 instead of scanning
	// raw PQ code values as SDR (washed-out gray).
	stur	wzr, [x29, #-4]
set_fmt:
	bl	set_format		// RenderSurface::setBufferPixelFormat
done:
	mov	w0, w21
	sub	x8, x29, #16		// Displaced instruction at 0x5dd2dc
	b	resume
