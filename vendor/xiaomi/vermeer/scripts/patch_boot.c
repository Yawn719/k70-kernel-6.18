// SPDX-License-Identifier: GPL-2.0-only
/* Recovery-side Android v4 patcher. All inputs and outputs are regular files. */
#include <elf.h>
#include <stdio.h>
#include <sys/stat.h>
#include <libfdt.h>

#define PAGE 4096U
#define MIB (1024U * 1024U)
#define PROP "xiaomi,vermeer-kernel-dtb"
#define ALIGN_PAGE(n) (((size_t)(n) + PAGE - 1) & ~(size_t)(PAGE - 1))

struct fragment {
	uint32_t size, offset, type;
	char name[32];
	uint32_t board[16];
};

static void check(int ok, const char *what)
{
	if (!ok) {
		fprintf(stderr, "Vermeer patch failed: %s\n", what);
		exit(1);
	}
}

static unsigned char *load(const char *path, size_t limit, size_t *size)
{
	struct stat st;
	FILE *f = fopen(path, "rb");
	unsigned char *data;

	check(f && !fstat(fileno(f), &st) && S_ISREG(st.st_mode) &&
	      st.st_size > 0 && (size_t)st.st_size <= limit, path);
	*size = st.st_size;
	data = malloc(*size);
	check(data && fread(data, 1, *size, f) == *size && !fclose(f), path);
	return data;
}

static void save(const char *path, const void *data, size_t size)
{
	FILE *f = fopen(path, "wb");

	check(f && fwrite(data, 1, size, f) == size && !fclose(f), path);
}

static const char *module_vermagic(const unsigned char *data, size_t size)
{
	static const char section_name[] = ".modinfo";
	static const char tag[] = "vermagic=";
	Elf64_Ehdr hdr;
	Elf64_Shdr names, section;
	const unsigned char *sections;
	const char *entry, *end, *magic = NULL;
	unsigned int i;

	if (size < sizeof(hdr))
		return NULL;
	memcpy(&hdr, data, sizeof(hdr));
	if (memcmp(hdr.e_ident, ELFMAG, SELFMAG) ||
	    hdr.e_ident[EI_CLASS] != ELFCLASS64 || hdr.e_ident[EI_DATA] != ELFDATA2LSB ||
	    hdr.e_type != ET_REL || hdr.e_machine != EM_AARCH64 ||
	    hdr.e_ehsize != sizeof(hdr) || hdr.e_shentsize != sizeof(section) ||
	    hdr.e_shstrndx == SHN_UNDEF ||
	    hdr.e_shstrndx >= hdr.e_shnum || hdr.e_shoff > size ||
	    hdr.e_shnum > (size - hdr.e_shoff) / sizeof(section))
		return NULL;
	sections = data + hdr.e_shoff;
	memcpy(&names, sections + hdr.e_shstrndx * sizeof(names), sizeof(names));
	if (names.sh_type != SHT_STRTAB || names.sh_offset > size ||
	    names.sh_size > size - names.sh_offset)
		return NULL;

	for (i = 1; i < hdr.e_shnum; i++) {
		memcpy(&section, sections + i * sizeof(section), sizeof(section));
		if (section.sh_name <= names.sh_size &&
		    sizeof(section_name) <= names.sh_size - section.sh_name &&
		    !memcmp(data + names.sh_offset + section.sh_name, section_name, sizeof(section_name)))
			break;
	}
	if (i == hdr.e_shnum || section.sh_type != SHT_PROGBITS ||
	    section.sh_offset > size || section.sh_size > size - section.sh_offset)
		return NULL;

	entry = (const char *)data + section.sh_offset;
	end = entry + section.sh_size;
	while (entry < end) {
		const char *next = memchr(entry, '\0', end - entry);

		if (!next)
			return NULL;
		if ((size_t)(next - entry) >= sizeof(tag) - 1 && !memcmp(entry, tag, sizeof(tag) - 1)) {
			if (magic)
				return NULL;
			magic = entry + sizeof(tag) - 1;
		}
		entry = next + 1;
	}
	return magic;
}

static void android_boot(int init)
{
	size_t size, len;
	unsigned char *base = load(init ? "backup/init_boot" : "backup/boot", init ? 8 * MIB : 192 * MIB, &size);
	uint32_t *hdr = (void *)base;
	unsigned char *payload;

	check(size >= PAGE && !(size % PAGE) && !memcmp(base, "ANDROID!", 8) &&
	      hdr[5] == 1584 && hdr[10] == 4 && !hdr[3 - init] && hdr[2 + init] &&
	      PAGE + ALIGN_PAGE(hdr[2 + init]) + hdr[395] <= size, "Android v4 layout");
	payload = load(init ? "patched.lz4" : "Image", size - PAGE, &len);
	check(init ? (len > 4 && !memcmp(payload, "\x02\x21\x4c\x18", 4)) :
	      (len >= 64 && !memcmp(payload + 56, "ARM\x64", 4)), "payload format");
	hdr[2 + init] = len;
	hdr[395] = 0; /* The previous boot signature cannot authenticate a new payload. */
	memcpy(base + PAGE, payload, len);
	memset(base + PAGE + len, 0, size - PAGE - len);
	save(init ? "init_boot.img" : "boot.img", base, size);
	free(payload);
	free(base);
}

static size_t patch_trees(unsigned char *out, size_t capacity, unsigned char *src, size_t len)
{
	size_t dtb_len, used = 0;
	void *dtb = load("vermeer.dtb", 240 * 1024, &dtb_len);
	/* Concatenated trees need not start at an aligned address. */
	void *tree = malloc(2 * MIB);

	check(tree && dtb_len >= sizeof(struct fdt_header) && fdt_totalsize(dtb) == dtb_len &&
	      !fdt_check_header(dtb) && !fdt_node_check_compatible(dtb, 0, "xiaomi,vermeer"), "board DTB");
	while (len) {
		size_t n;

		check(len >= sizeof(struct fdt_header), "truncated DTB");
		memcpy(tree, src, sizeof(struct fdt_header));
		n = fdt_totalsize(tree);
		check(n >= sizeof(struct fdt_header) && n <= len && n <= 2 * MIB, "DTB size");
		memcpy(tree, src, n);
		check(!fdt_check_header(tree) && (!fdt_node_check_compatible(tree, 0, "qcom,kalama") ||
		      !fdt_node_check_compatible(tree, 0, "qcom,kalamap")), "Kalama DTB");
		check(!fdt_open_into(tree, tree, 2 * MIB) &&
		      !fdt_setprop(tree, 0, PROP, dtb, dtb_len) && !fdt_pack(tree), "attach DTB");
		check(fdt_totalsize(tree) <= capacity - used, "DTB capacity");
		memcpy(out + used, tree, fdt_totalsize(tree));
		used += fdt_totalsize(tree);
		src += n;
		len -= n;
	}
	free(tree);
	free(dtb);
	return used;
}

static void vendor_boot(void)
{
	size_t size, extra_len, d, t, c, pos, ramdisk, count, i;
	unsigned char *base = load("backup/vendor_boot", 96 * MIB, &size);
	unsigned char *extra = load("overlay.lz4", 33 * MIB, &extra_len);
	unsigned char *out = calloc(1, size);
	uint32_t *h = (void *)base, *new = (void *)out;
	struct fragment *table, entry = { .type = 1, .name = "vermeer" };

	check(out && size == 96 * MIB && !memcmp(base, "VNDRBOOT", 8) && h[2] == 4 &&
	      h[3] == PAGE && h[524] == 2128 && h[6] && h[525] && h[529] &&
	      h[530] == sizeof(entry) && h[528] == h[529] * sizeof(entry), "vendor_boot v4 layout");
	ramdisk = h[6];
	count = h[529];
	d = PAGE + ALIGN_PAGE(ramdisk);
	t = d + ALIGN_PAGE(h[525]);
	c = t + ALIGN_PAGE(h[528]);
	check(c + h[531] <= size, "vendor_boot sections");
	table = (void *)(base + t);
	for (i = 0; i < count; i++) {
		struct fragment *f = &table[i];
		size_t end = (size_t)f->offset + f->size;

		check(f->size >= 4 && end <= ramdisk &&
		      !memcmp(base + PAGE + f->offset, "\x02\x21\x4c\x18", 4), "vendor fragment");
		if (!strncmp(f->name, "vermeer", sizeof(f->name))) {
			check(i && i + 1 == count && end == ramdisk && f->type == 1, "old overlay");
			ramdisk = f->offset;
			count--;
		}
	}
	for (i = 0; i < count; i++)
		check((size_t)table[i].offset + table[i].size <= ramdisk, "overlapping overlay");
	check(PAGE + ramdisk + extra_len <= size, "vendor ramdisk capacity");
	memcpy(out, base, PAGE + ramdisk);
	memcpy(out + PAGE + ramdisk, extra, extra_len);
	new[6] = ramdisk + extra_len;
	pos = PAGE + ALIGN_PAGE(new[6]);
	new[525] = patch_trees(out + pos, size - pos, base + d, h[525]);
	pos += ALIGN_PAGE(new[525]);
	new[529] = count + 1;
	new[528] = (count + 1) * sizeof(entry);
	check(pos + ALIGN_PAGE(new[528]) + h[531] <= size, "vendor_boot capacity");
	entry.size = extra_len;
	entry.offset = ramdisk;
	memcpy(out + pos, table, count * sizeof(entry));
	memcpy(out + pos + count * sizeof(entry), &entry, sizeof(entry));
	memcpy(out + pos + ALIGN_PAGE(new[528]), base + c, h[531]);
	save("vendor_boot.img", out, size);
	free(out);
	free(extra);
	free(base);
}

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "--module-release")) {
		size_t size;
		unsigned char *data = load(argv[2], SIZE_MAX, &size);
		const char *magic = module_vermagic(data, size);

		if (magic) {
			size_t len = strcspn(magic, " \t\r\n");

			check(fwrite(magic, 1, len, stdout) == len && !fflush(stdout), "module release");
		}
		free(data);
		return 0;
	}
	check(argc == 1, "usage: patch-boot [--module-release FILE]");
	android_boot(0);
	android_boot(1);
	vendor_boot();
	return 0;
}
