// SPDX-License-Identifier: GPL-2.0-only
/* The stock OS4 tz_log driver reads the RM log descriptor from qcom,tz-log. */
#include <linux/io.h>
#include <linux/libfdt.h>
#include <linux/sizes.h>
#include <linux/slab.h>

#include "../../../virt/gunyah/rsc_mgr.h"
#include "guest_log.h"

#define RM_LOG_HEADER_SIZE 8
#define RM_LOG_SCAN_SIZE SZ_4K

static bool hyp_reserved __ro_after_init;
static u32 log_addr __ro_after_init;
static u32 log_size __ro_after_init;
static const char *log_status __ro_after_init = "absent";

static bool __init hyp_region(const void *tree, const char *path)
{
	const fdt32_t *reg;
	int node = fdt_path_offset(tree, path);
	int len;

	if (node < 0 || !fdt_getprop(tree, node, "no-map", NULL))
		return false;
	reg = fdt_getprop(tree, node, "reg", &len);
	return reg && len == 4 * sizeof(*reg) && !reg[0] && !reg[2] &&
	       fdt32_to_cpu(reg[1]) == 0x80000000 && fdt32_to_cpu(reg[3]) == 0xa00000;
}

void __init vermeer_guest_log_init(const void *abl, const void *target)
{
	const fdt32_t *addr, *size;
	int node, alen, slen;
	u32 start, bytes;

	hyp_reserved = hyp_region(abl, "/reserved-memory/gunyah_hyp_region@80000000") &&
		       hyp_region(target, "/reserved-memory/hyp-region@80000000");
	node = fdt_node_offset_by_compatible(abl, -1, "qcom,tz-log");
	if (node < 0)
		return;
	addr = fdt_getprop(abl, node, "rmlog-address", &alen);
	size = fdt_getprop(abl, node, "rmlog-size", &slen);
	if (!addr && !size)
		return;
	log_status = "invalid";
	if (!addr || !size || alen != sizeof(*addr) || slen != sizeof(*size))
		return;
	if (fdt_getprop(abl, node, "status", NULL) &&
	    fdt_stringlist_search(abl, node, "status", "okay") != 0)
		return;
	start = fdt32_to_cpu(*addr);
	bytes = fdt32_to_cpu(*size);
	if (!IS_ALIGNED(start, SZ_4K) || bytes <= RM_LOG_HEADER_SIZE || bytes > SZ_256K)
		return;
	log_status = "outside";
	if (start < 0x80000000 || start > 0x80a00000 - bytes ||
	    !hyp_reserved)
		return;
	log_addr = start;
	log_size = bytes;
}

/* The fixed guest has one worker and a single authentication attempt. */
static void __iomem *log;
static u32 initial_length;

void vermeer_guest_log_begin(void)
{
	if (!log_size)
		return;
	log = ioremap(log_addr, log_size);
	if (log)
		initial_length = readl(log + sizeof(u32));
}

/* Only return fixed categories. Firmware messages can include addresses. */
static const char *classify_log(char *buf, u32 len)
{
	u32 i;

	for (i = 0; i < len; i++)
		if (!buf[i])
			buf[i] = ' ';
	buf[len] = 0;
	if (strstr(buf, "pil_auth failed"))
		return "pil";
	if (strstr(buf, "VM_AUTH_IMAGE:") && strstr(buf, "truncated, length"))
		return "request";
	if (strstr(buf, "image memparcel") || strstr(buf, "memparcel phys address"))
		return "parcel";
	if (strstr(buf, "Error: phdr") || strstr(buf, "unexpected value in PIL image ehdr") ||
	    strstr(buf, "overlaps image area") || strstr(buf, "no or invalid segments"))
		return "elf";
	if (strstr(buf, "dtb segment") || strstr(buf, "DTB segment") ||
	    strstr(buf, "select dtb") || strstr(buf, "invalid dtb header"))
		return "dtb";
	if (strstr(buf, "failed to map PIL image"))
		return "map";
	return "other";
}

const char *vermeer_guest_log_end(void)
{
	const char *status = "header";
	u32 length, start, count;
	char *buf;

	if (!log)
		return log_size ? "unmapped" : log_status;

	/* The second word is the readable payload length in the stock driver. */
	length = readl(log + sizeof(u32));
	if (length > log_size - RM_LOG_HEADER_SIZE ||
	    initial_length > log_size - RM_LOG_HEADER_SIZE)
		goto out;

	status = "quiet";
	if (length <= initial_length)
		goto out;
	count = min_t(u32, length - initial_length, RM_LOG_SCAN_SIZE);
	start = length - count;
	status = "nomem";
	buf = kmalloc(count + 1, GFP_KERNEL);
	if (!buf)
		goto out;
	memcpy_fromio(buf, log + RM_LOG_HEADER_SIZE + start, count);
	status = readl(log + sizeof(u32)) == length ? classify_log(buf, count) : "busy";
	kfree_sensitive(buf);
out:
	iounmap(log);
	log = NULL;
	return status;
}

/* GET_LOG uses the ACK circular buffer, unlike the boot DT's linear log.
 * Keep only a category from the last matching authentication attempt.
 */
static const char *classify_ring(char *buf, u32 len)
{
	char *last = NULL, *p, *vm;
	u32 i;

	for (i = 0; i < len; i++)
		if (!buf[i])
			buf[i] = ' ';
	buf[len] = 0;
	p = buf;
	while ((p = strstr(p, "VM_AUTH_IMAGE: from:"))) {
		last = p;
		p++;
	}
	if (!last)
		return "unrelated";
	vm = strstr(last, " vmid:50");
	if (!vm || vm - last > 40 || (vm[8] >= '0' && vm[8] <= '9'))
		return "unrelated";
	return classify_log(last, len - (last - buf));
}

const char *vermeer_guest_log_query(struct gunyah_rm *rm)
{
	const char *status = "header";
	u32 index, size, count, tail;
	void __iomem *base, *ring;
	u64 addr, bytes;
	char *buf;
	int ret;

	if (!hyp_reserved)
		return "outside";
	ret = gunyah_rm_get_log(rm, 0, &addr, &bytes);
	if (ret == -EOPNOTSUPP)
		return "unsupported";
	if (ret == -ETIMEDOUT)
		return "timeout";
	if (ret)
		return ret == -EPROTO ? "invalid" : "error";
	if (!IS_ALIGNED(addr, SZ_4K) || bytes <= RM_LOG_HEADER_SIZE ||
	    bytes > SZ_256K || addr < 0x80000000 || addr > 0x80a00000 - bytes)
		return "outside";

	base = ioremap(addr, bytes);
	if (!base)
		return "unmapped";
	index = readl(base);
	size = readl(base + sizeof(u32));
	if (!size || size > bytes - RM_LOG_HEADER_SIZE || index >= size)
		goto out;
	count = min_t(u32, size, RM_LOG_SCAN_SIZE);
	buf = kmalloc(count + 1, GFP_KERNEL);
	if (!buf) {
		status = "nomem";
		goto out;
	}
	ring = base + RM_LOG_HEADER_SIZE;
	tail = min_t(u32, count, index);
	if (count > tail)
		memcpy_fromio(buf, ring + size - (count - tail), count - tail);
	if (tail)
		memcpy_fromio(buf + count - tail, ring + index - tail, tail);
	if (index != readl(base) || size != readl(base + sizeof(u32)))
		status = "busy";
	else
		status = classify_ring(buf, count);
	kfree_sensitive(buf);
out:
	iounmap(base);
	return status;
}
