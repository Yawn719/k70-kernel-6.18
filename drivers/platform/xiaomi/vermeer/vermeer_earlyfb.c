// SPDX-License-Identifier: GPL-2.0-only
/*
 * Vermeer bring-up: early console on the bootloader's cont-splash framebuffer.
 *
 * The whole 0x2b00000 splash region is flooded white at core_initcall time and
 * printk output is drawn in black.  If the panel never changes, the display
 * controller is not scanning this region (or the kernel never got this far).
 */

#include <linux/console.h>
#include <linux/font.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/of.h>

#define VFB_PA		0xb8000000UL
#define VFB_REGION_SIZE	0x2b00000UL
#define VFB_WIDTH	1440
#define VFB_HEIGHT	3200
#define VFB_STRIDE	(VFB_WIDTH * 4)
#define VFB_COLS	(VFB_WIDTH / 8)
#define VFB_ROWS	(VFB_HEIGHT / 16)

#define VFB_FG		0x00000000u
#define VFB_BG		0xffffffffu

static void __iomem *vfb_base;
static unsigned int vfb_col, vfb_row;

static void vfb_fill(u32 color)
{
	u64 pattern = ((u64)color << 32) | color;
	size_t i;

	for (i = 0; i < VFB_REGION_SIZE; i += 8)
		writeq(pattern, vfb_base + i);
}

static void vfb_putpixel(unsigned int x, unsigned int y, u32 color)
{
	writel(color, vfb_base + y * VFB_STRIDE + x * 4);
}

static void vfb_draw_char(unsigned char c)
{
	const struct font_desc *font = &font_vga_8x16;
	const u8 *glyph = (const u8 *)font->data + (unsigned int)c * font->height;
	unsigned int x = vfb_col * 8;
	unsigned int y = vfb_row * font->height;
	unsigned int i, j;

	for (i = 0; i < font->height; i++) {
		u8 bits = glyph[i];

		for (j = 0; j < 8; j++)
			if (bits & (0x80 >> j))
				vfb_putpixel(x + j, y + i, VFB_FG);
	}
}

static void vfb_newline(void)
{
	vfb_col = 0;
	if (++vfb_row >= VFB_ROWS) {
		vfb_fill(VFB_BG);
		vfb_row = 0;
	}
}

static void vfb_write(struct console *con, const char *s, unsigned int count)
{
	unsigned int i;

	if (!vfb_base)
		return;

	for (i = 0; i < count; i++) {
		unsigned char c = s[i];

		if (c == '\n') {
			vfb_newline();
		} else if (c == '\r') {
			vfb_col = 0;
		} else if (c == '\t') {
			vfb_col = (vfb_col + 8) & ~7u;
			if (vfb_col >= VFB_COLS)
				vfb_newline();
		} else if (c >= 32 && c != 127) {
			if (vfb_col >= VFB_COLS)
				vfb_newline();
			vfb_draw_char(c);
			vfb_col++;
		}
	}
}

static struct console vfb_console = {
	.name	= "ttyvfb",
	.write	= vfb_write,
	.flags	= CON_PRINTBUFFER,
	.index	= -1,
};

static int __init vfb_init(void)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return -ENODEV;

	vfb_base = ioremap(VFB_PA, VFB_REGION_SIZE);
	if (!vfb_base)
		return -ENOMEM;
	vfb_fill(VFB_BG);
	register_console(&vfb_console);
	return 0;
}
core_initcall(vfb_init);

static int __init vfb_exit(void)
{
	if (vfb_base)
		unregister_console(&vfb_console);
	return 0;
}
late_initcall(vfb_exit);
