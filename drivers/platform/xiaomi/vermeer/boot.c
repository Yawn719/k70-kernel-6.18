// SPDX-License-Identifier: GPL-2.0-only
#include <linux/cache.h>
#include <linux/ctype.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/moduleparam.h>
#include <linux/libfdt.h>
#include <asm/memory.h>
#include <asm/setup.h>

#include "guest_log.h"

#ifdef CONFIG_XIAOMI_VERMEER_VENDOR_BOOT
/* The selected FDT must outlive init memory. */
static u8 vermeer_ufs_fdt[SZ_256K] __aligned(8);
#else
asm(".pushsection .data..ro_after_init,\"aw\"\n"
    ".balign 8\n"
    ".global vermeer_ufs_fdt\n"
    "vermeer_ufs_fdt:\n"
    ".incbin \"vermeer-assets/vermeer.dtb\"\n"
    ".space 16384\n"
    "vermeer_ufs_fdt_end:\n"
    ".popsection\n");
extern char vermeer_ufs_fdt[], vermeer_ufs_fdt_end[];
#endif

static bool __init vermeer_abl_performance_governor(const char *arg, size_t len)
{
	static const char param[] __initconst = "cpufreq.default_governor=";
	size_t key_len = sizeof(param) - 1;

	if (len >= 2 && arg[0] == '"' && arg[len - 1] == '"') {
		arg++;
		len -= 2;
	}
	if (len <= key_len || !parameqn(arg, param, key_len))
		return false;
	arg += key_len;
	len -= key_len;
	if (len >= 2 && arg[0] == '"' && arg[len - 1] == '"') {
		arg++;
		len -= 2;
	}
	return len == sizeof("performance") - 1 && !memcmp(arg, "performance", len);
}

/*
 * The stock kernel supplied by Vermeer's firmware uses a different DMA
 * layout. Keep low memory and bounce buffering available to this kernel:
 * Qualcomm SCM and remoteproc use 32-bit DMA addresses.
 */
static void __init vermeer_filter_bootargs(char *args)
{
	static const char geni_console[] __initconst =
		"qcom_geni_serial.con_enabled=";
	unsigned int filtered = 0, kasan_filtered = 0, geni_filtered = 0;
	bool governor_filtered = false;

	while (*args) {
		char *start;
		bool quoted = false;
		size_t len;

		while (isspace(*args))
			args++;
		start = args;
		while (*args && (quoted || !isspace(*args))) {
			if (*args == '"')
				quoted = !quoted;
			args++;
		}
		len = args - start;
		if (len == 2 && !memcmp(start, "--", 2))
			break;
		if ((len == sizeof("disable_dma32=on") - 1 &&
		     (!memcmp(start, "disable_dma32=on", len) ||
		      !memcmp(start, "disable-dma32=on", len))) ||
		    (len == sizeof("swiotlb=noforce") - 1 &&
		     !memcmp(start, "swiotlb=noforce", len))) {
			memset(start, ' ', len);
			filtered++;
		} else if (IS_ENABLED(CONFIG_CPU_FREQ_DEFAULT_GOV_WALT) &&
			   vermeer_abl_performance_governor(start, len)) {
			/* Use the configured governor in place of ABL's stock default. */
			memset(start, ' ', len);
			governor_filtered = true;
		} else if (len >= sizeof("kasan=") - 1 &&
			   (!memcmp(start, "kasan=", sizeof("kasan=") - 1) ||
			    !memcmp(start, "kasan.", sizeof("kasan.") - 1))) {
			/*
			 * ABL appends kasan=off after CONFIG_CMDLINE, which would
			 * override VERMEER_KASAN=1. The built-in command line is the
			 * single source of truth for KASAN state and mode.
			 */
			memset(start, ' ', len);
			kasan_filtered++;
		} else if (len >= sizeof(geni_console) - 1 &&
			   parameqn(start, geni_console,
				    sizeof(geni_console) - 1)) {
			/* Keep the debug UART console unmuted for logs and panics. */
			memset(start, ' ', len);
			geni_filtered++;
		}
	}

	if (filtered)
		pr_info("Vermeer: ignored %u incompatible ABL DMA boot arguments\n",
			filtered);
	if (governor_filtered)
		pr_info("Vermeer: ignored ABL performance governor override\n");
	if (kasan_filtered)
		pr_info("Vermeer: ignored %u ABL KASAN boot arguments\n",
			kasan_filtered);
	if (geni_filtered)
		pr_info("Vermeer: ignored %u ABL GENI console mute arguments\n",
			geni_filtered);
}

/* ABL assigns queue capabilities and IRQs at boot. Never transplant handles
 * to nodes in the outer tree, or use fixed capabilities from another boot.
 */
static void __init vermeer_merge_rm(void *target, const void *abl)
{
	const fdt32_t *reg, *ints;
	fdt32_t irq[8] = {};
	const char *status;
	int src, hyp, rm, len, stride, i;
	bool legacy;

	src = fdt_node_offset_by_compatible(abl, -1, "qcom,resource-manager-1-0");
	legacy = src >= 0;
	if (!legacy)
		src = fdt_node_offset_by_compatible(abl, -1, "gunyah-resource-manager");
	if (src < 0 || fdt_path_offset(target, "/hypervisor") >= 0)
		return;
	status = fdt_getprop(abl, src, "status", &len);
	if (status && !((len == 5 && !memcmp(status, "okay", 5)) ||
			(len == 3 && !memcmp(status, "ok", 3))))
		return;
	if (legacy && !fdt_getprop(abl, src, "qcom,is-full-duplex", NULL) &&
	    !(fdt_getprop(abl, src, "qcom,is-sender", NULL) &&
	      fdt_getprop(abl, src, "qcom,is-receiver", NULL)))
		return;
	reg = fdt_getprop(abl, src, "reg", &len);
	if (!reg || len != 16 || !memcmp(reg, reg + 2, 8))
		return;
	ints = fdt_getprop(abl, src, "interrupts", &len);
	if (!ints || (len != 24 && len != 32))
		return;
	stride = len / 8;
	for (i = 0; i < 2; i++) {
		const fdt32_t *spi = ints + i * stride;

		if (spi[0] || fdt32_to_cpu(spi[1]) >= 988 ||
		    (fdt32_to_cpu(spi[2]) != 1 && fdt32_to_cpu(spi[2]) != 4) ||
		    (stride == 4 && spi[3]))
			return;
		memcpy(irq + i * 4, spi, 3 * sizeof(*spi));
	}
	if (irq[1] == irq[5])
		return;

	/* The inner SM8550 tree inherits a four-cell GIC from the root. */
	hyp = fdt_add_subnode(target, 0, "hypervisor");
	if (hyp < 0)
		return;
	if (fdt_setprop_u32(target, hyp, "#address-cells", 2) ||
	    fdt_setprop_u32(target, hyp, "#size-cells", 0))
		goto undo;
	rm = fdt_add_subnode(target, hyp, "resource-manager");
	if (rm < 0 || fdt_setprop(target, rm, "reg", reg, 16) ||
	    fdt_setprop(target, rm, "interrupts", irq, sizeof(irq)) ||
	    fdt_setprop_empty(target, rm, "xiaomi,vermeer-legacy-rm") ||
	    fdt_setprop_string(target, rm, "compatible", "gunyah-resource-manager"))
		goto undo;
	return;
undo:
	fdt_del_node(target, hyp);
}

static int __init vermeer_merge_boot_params(void *target, int capacity, const void *abl)
{
	static const char * const properties[] __initconst = {
		"bootargs", "linux,initrd-start", "linux,initrd-end",
		"rng-seed", "kaslr-seed", "linux,usable-memory-range",
	};
	int source, chosen, count, ret;
	u64 base, size;
	int bootargs_len;
	char *bootargs;

	source = fdt_path_offset(abl, "/chosen");
	if (source < 0)
		return source;

	ret = fdt_open_into(target, target, capacity);
	if (ret)
		return ret;
	chosen = fdt_path_offset(target, "/chosen");
	if (chosen == -FDT_ERR_NOTFOUND)
		chosen = fdt_add_subnode(target, 0, "chosen");
	if (chosen < 0)
		return chosen;

	/* ABL supplies the selected slot, initrd and Android bootconfig. */
	for (size_t i = 0; i < ARRAY_SIZE(properties); i++) {
		const void *property;
		int len;

		property = fdt_getprop(abl, source, properties[i], &len);
		if (!property) {
			if (len == -FDT_ERR_NOTFOUND)
				continue;
			return len;
		}
		ret = fdt_setprop(target, chosen, properties[i], property, len);
		if (ret)
			return ret;
	}

	bootargs = fdt_getprop_w(target, chosen, "bootargs", &bootargs_len);
	if (bootargs) {
		if (bootargs_len <= 0 || bootargs[bootargs_len - 1])
			return -FDT_ERR_BADVALUE;
		vermeer_filter_bootargs(bootargs);
	}

	count = fdt_num_mem_rsv(abl);
	if (count < 0)
		return count;
	for (int i = 0; i < count; i++) {
		ret = fdt_get_mem_rsv(abl, i, &base, &size);
		if (ret)
			return ret;
		ret = fdt_add_mem_rsv(target, base, size);
		if (ret)
			return ret;
	}

	if (IS_BUILTIN(CONFIG_GUNYAH))
		vermeer_merge_rm(target, abl);
	return fdt_pack(target);
}

static bool __init vermeer_select_ufs_fdt(const void *abl)
{
	int ret;
#ifdef CONFIG_XIAOMI_VERMEER_VENDOR_BOOT
	const int capacity = sizeof(vermeer_ufs_fdt);
	const void *dtb;
	int len;
#else
	int capacity = (unsigned long)vermeer_ufs_fdt_end - (unsigned long)vermeer_ufs_fdt;
#endif

	if (!abl || fdt_check_header(abl))
		return false;
#ifdef CONFIG_XIAOMI_VERMEER_VENDOR_BOOT
	/* ABL selects and applies stock DTBOs to the outer board tree. */
	dtb = fdt_getprop(abl, 0, "xiaomi,vermeer-kernel-dtb", &len);
	if (!dtb || len < (int)sizeof(struct fdt_header) || len > capacity - SZ_16K)
		return false;
	memcpy(vermeer_ufs_fdt, dtb, len);
	if (fdt_totalsize(vermeer_ufs_fdt) != len)
		return false;
#endif
	if (fdt_check_header(vermeer_ufs_fdt) ||
	    fdt_node_check_compatible(vermeer_ufs_fdt, 0, "xiaomi,vermeer"))
		return false;

	ret = vermeer_merge_boot_params(vermeer_ufs_fdt, capacity, abl);
	if (ret)
		pr_warn("Vermeer: cannot preserve ABL boot parameters (%d)\n", ret);
	return !ret;
}

bool __init arm64_override_fdt(void **virt, phys_addr_t *phys)
{
	if (!vermeer_select_ufs_fdt(*virt)) {
		pr_warn("Vermeer: board DTB rejected, using ABL DTB\n");
		return false;
	}

	vermeer_guest_log_init(*virt, vermeer_ufs_fdt);
	*virt = vermeer_ufs_fdt;
	*phys = __pa_symbol(vermeer_ufs_fdt);
	pr_info("Vermeer: using Vermeer board DTB\n");
	return true;
}
