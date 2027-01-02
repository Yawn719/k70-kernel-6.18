// SPDX-License-Identifier: GPL-2.0-only
/* Vermeer first-stage init mounts and vendor overlay. */
#include <crypto/sha2.h>
#include <linux/blkdev.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/initrd.h>
#include <linux/mount.h>
#include <linux/slab.h>
#include <linux/namei.h>
#include <linux/sched.h>
#include <linux/soc/qcom/vermeer.h>
#include <linux/soc/qcom/vermeer_block.h>
#include <linux/soc/qcom/vermeer_mount.h>
#include <linux/vermeer_diag.h>
#include <linux/vermeer_wifi.h>
#include <linux/xattr.h>
#include <linux/magic.h>
#include <uapi/linux/major.h>
#include <uapi/linux/mount.h>

#define VERMEER_CIT_RC "/etc/init/vendor.xiaomi.sensor.citsensorservice@2.0-service.rc"
#define VERMEER_CIT_IMPL "/lib64/hw/vendor.xiaomi.sensor.citsensorservice@2.0-impl.so"
#define VERMEER_CAM_PROVIDER_RC "/etc/init/vendor.qti.camera.provider-service_64.rc"
#define VERMEER_FSTAB_IMAGE "vermeer-assets/vendor-overlay.erofs"
bool vermeer_fw_ready;
EXPORT_SYMBOL_GPL(vermeer_fw_ready);
bool vermeer_firmware_mnt_ready;
EXPORT_SYMBOL_GPL(vermeer_firmware_mnt_ready);
#define VERMEER_FSTAB "/vendor/etc/fstab.qcom"
#define VERMEER_FSTAB_WORK "/second_stage_resources/vermeer-fstab"
#define VERMEER_FSTAB_DISK "/dev/.vermeer-ram15"
#define VERMEER_FSTAB_MOUNT VERMEER_FSTAB_WORK "/mnt"

#ifdef CONFIG_XIAOMI_VERMEER_VENDOR_BOOT
#define VERMEER_OVERLAY "/vermeer-overlay.erofs"
static struct file *vermeer_overlay;

/* Pin the unpacked file before Android switches root and removes the ramdisk. */
static int __init vermeer_open_overlay(void)
{
	struct file *file;

	wait_for_initramfs();
	file = filp_open(VERMEER_OVERLAY, O_RDONLY | O_NOFOLLOW, 0);
	if (IS_ERR(file)) {
		pr_err("Vermeer: missing vendor_boot overlay: %pe\n", file);
		return PTR_ERR(file);
	}
	if (!S_ISREG(file_inode(file)->i_mode)) {
		fput(file);
		return -EINVAL;
	}
	vermeer_overlay = file;
	vermeer_unlink(VERMEER_OVERLAY);
	return 0;
}
late_initcall_sync(vermeer_open_overlay);
#else
extern const u8 vermeer_fstab_start[], vermeer_fstab_end[];
asm(".pushsection .rodata\n"
    ".balign 4096\n"
    "vermeer_fstab_start:\n"
    ".incbin \"" VERMEER_FSTAB_IMAGE "\"\n"
    "vermeer_fstab_end:\n"
    ".popsection\n");
#endif

static int vermeer_fstab_mount(const char *source, const char *target,
			       const char *type, unsigned long flags)
{
	return vermeer_fstab_mount_data(source, target, type, flags, NULL);
}

static int vermeer_compare_labels_pair(const char *src_path, const char *dst_path)
{
	struct path target __free(path_put) = {};
	struct path source __free(path_put) = {};
	char old_label[128], new_label[128];
	ssize_t old_size, new_size;
	int ret;

	ret = kern_path(dst_path, LOOKUP_FOLLOW, &target);
	if (ret)
		return ret;
	ret = kern_path(src_path, LOOKUP_FOLLOW, &source);
	if (ret)
		return ret;
	old_size = __vfs_getxattr(target.dentry, d_inode(target.dentry),
				  XATTR_NAME_SELINUX, old_label, sizeof(old_label));
	new_size = __vfs_getxattr(source.dentry, d_inode(source.dentry),
				  XATTR_NAME_SELINUX, new_label, sizeof(new_label));
	if (old_size <= 0 || new_size <= 0)
		return old_size < 0 ? old_size : new_size < 0 ? new_size : -ENODATA;
	/* SELinux xattrs can include a terminating NUL. */
	old_size = strnlen(old_label, old_size);
	new_size = strnlen(new_label, new_size);
	if (old_size != new_size || memcmp(old_label, new_label, old_size)) {
		pr_emerg("VERMEER FSTAB: label mismatch %s old=%.*s new=%.*s\n",
			 dst_path, (int)old_size, old_label, (int)new_size, new_label);
		return -EINVAL;
	}
	pr_emerg("VERMEER FSTAB: label verified %s %.*s\n", dst_path, (int)old_size, old_label);
	return 0;
}

static int vermeer_check_exact_label(const char *path_str, const char *expected)
{
	struct path p __free(path_put) = {};
	char label[128];
	ssize_t sz;
	int ret = kern_path(path_str, LOOKUP_FOLLOW, &p);

	if (ret)
		return ret;
	if (!expected)
		return 0;
	sz = __vfs_getxattr(p.dentry, d_inode(p.dentry),
			    XATTR_NAME_SELINUX, label, sizeof(label));
	if (sz <= 0)
		return sz < 0 ? sz : -ENODATA;
	sz = strnlen(label, sz);
	if (sz != strlen(expected) || memcmp(label, expected, sz)) {
		pr_emerg("VERMEER FSTAB: overlay label mismatch %s got=%.*s exp=%s\n",
			 path_str, (int)sz, label, expected);
		return -EINVAL;
	}
	return 0;
}

static int vermeer_bind_verified(const char *src_path, const char *dst_path)
{
	int ret = vermeer_compare_labels_pair(src_path, dst_path);

	if (ret) {
		pr_emerg("VERMEER FSTAB: label verification failed %s rc=%d\n", dst_path, ret);
		return ret;
	}
	ret = vermeer_fstab_mount(src_path, dst_path, NULL, MS_BIND);
	pr_emerg("VERMEER FSTAB: bind %s rc=%d\n", dst_path, ret);
	return ret;
}

/* Keep stock files when another slot supplies different ROM inputs. */
static bool vermeer_bind_stock_file(const char *src, const char *dst,
				  const char *label, size_t size, const u8 *expected)
{
	struct file *file __free(fput) = NULL;
	u8 *buf __free(kvfree) = NULL;
	u8 digest[SHA256_DIGEST_SIZE];
	loff_t pos = 0;

	if (vermeer_check_exact_label(src, label))
		return false;
	file = filp_open(dst, O_RDONLY, 0);
	if (IS_ERR(file) || i_size_read(file_inode(file)) != size)
		return false;
	buf = kvmalloc(size, GFP_KERNEL);
	if (!buf || kernel_read(file, buf, size, &pos) != size)
		return false;
	sha256(buf, size, digest);
	if (!memcmp(digest, expected, sizeof(digest)))
		return !vermeer_bind_verified(src, dst);
	return false;
}

static void vermeer_bind_aod_sensor(void)
{
	static const u8 stock[SHA256_DIGEST_SIZE] = {
		0x09, 0x53, 0xdf, 0x23, 0x00, 0xd6, 0x8d, 0x57,
		0x00, 0xe1, 0x77, 0x97, 0xdf, 0xc7, 0x79, 0x54,
		0xde, 0xbc, 0xcd, 0x0b, 0x2f, 0xd1, 0xca, 0xf6,
		0x30, 0x76, 0x25, 0x6e, 0xce, 0x34, 0xe4, 0xc1,
	};

	vermeer_bind_stock_file(VERMEER_FSTAB_MOUNT "/lib64/sensors.ssc.so",
				"/vendor/lib64/sensors.ssc.so",
				"u:object_r:vendor_file:s0", 1059104, stock);
}

static void vermeer_bind_pq_target(const char *target)
{
	static const u8 stock[SHA256_DIGEST_SIZE] = {
		0xff, 0xb4, 0x6c, 0xe3, 0x62, 0x37, 0x5a, 0x79,
		0x5a, 0x79, 0x60, 0x37, 0x3c, 0xe8, 0x2e, 0xd4,
		0x8e, 0xf3, 0x99, 0xa3, 0x6b, 0x04, 0x8c, 0x77,
		0xcc, 0x3c, 0x3c, 0xa2, 0x8a, 0xbd, 0xfc, 0x29,
	};

	vermeer_bind_stock_file(VERMEER_FSTAB_MOUNT "/libsurfaceflinger.so", target,
			      "u:object_r:system_lib_file:s0", 14394552, stock);
}

static void vermeer_bind_system_ext_init(const char *root)
{
	static const u8 miui_ext[SHA256_DIGEST_SIZE] = {
		0xe6, 0x42, 0x39, 0xa6, 0xc5, 0x9d, 0xae, 0x66,
		0xb9, 0x0a, 0x73, 0xd1, 0x2a, 0xcc, 0x94, 0x2d,
		0x0b, 0x85, 0x47, 0x97, 0x7e, 0xd3, 0x10, 0x9e,
		0xf5, 0x07, 0x61, 0xad, 0xbc, 0x93, 0x3f, 0x71,
	};
	static const u8 perfservice[SHA256_DIGEST_SIZE] = {
		0x58, 0xb5, 0x6e, 0xde, 0x84, 0x7e, 0x23, 0xaf,
		0xa2, 0x0e, 0x09, 0x70, 0xff, 0x42, 0x1f, 0x1a,
		0xb7, 0x29, 0xcf, 0xcc, 0xfd, 0x99, 0xb0, 0x16,
		0x19, 0xa5, 0x8f, 0x4e, 0x4a, 0xe9, 0xf1, 0xa8,
	};
	bool prefixed = !strcmp(root, "/system/system_ext");

	vermeer_bind_stock_file(VERMEER_FSTAB_MOUNT "/init.miui.ext.rc",
				prefixed ? "/system/system_ext/etc/init/init.miui.ext.rc" :
					   "/system_ext/etc/init/init.miui.ext.rc",
				"u:object_r:system_file:s0", 20716, miui_ext);
	vermeer_bind_stock_file(VERMEER_FSTAB_MOUNT "/perfservice.rc",
				prefixed ? "/system/system_ext/etc/init/perfservice.rc" :
					   "/system_ext/etc/init/perfservice.rc",
				"u:object_r:system_file:s0", 525, perfservice);
}

static void vermeer_bind_hdr(void)
{
	static const u8 qnn[SHA256_DIGEST_SIZE] = {
		0x1d, 0x6a, 0xe3, 0x5b, 0xdd, 0x91, 0x02, 0x5d,
		0x07, 0xb4, 0x88, 0xf6, 0x51, 0xca, 0x18, 0xed,
		0x83, 0x89, 0x6a, 0x83, 0x4e, 0x2a, 0xfb, 0xa4,
		0xdb, 0x86, 0x35, 0xab, 0x41, 0xaf, 0x01, 0xe3,
	};
	static const u8 streams[SHA256_DIGEST_SIZE] = {
		0x84, 0xdf, 0x56, 0x8a, 0x10, 0xe4, 0x92, 0x6d,
		0x7c, 0x5c, 0x97, 0x46, 0xd4, 0x9d, 0x57, 0x5a,
		0x84, 0x23, 0xcb, 0x6c, 0x59, 0x1f, 0xec, 0x90,
		0xd6, 0x46, 0x5d, 0x46, 0xc0, 0x16, 0x09, 0xa1,
	};
	static const u8 offlinepostproc[SHA256_DIGEST_SIZE] = {
		0x33, 0x78, 0x12, 0xea, 0x28, 0x82, 0x04, 0x20,
		0xe2, 0x8b, 0xf3, 0x4d, 0x3e, 0x8a, 0x3a, 0x47,
		0xf0, 0xe2, 0x39, 0xbf, 0x76, 0xd3, 0x8a, 0xeb,
		0x47, 0xd9, 0xf0, 0xed, 0xc6, 0xdc, 0x85, 0x75,
	};
	static const u8 chi_selector[SHA256_DIGEST_SIZE] = {
		0xea, 0x29, 0xda, 0xc0, 0xfc, 0x06, 0xfa, 0x75,
		0xbe, 0xb1, 0x87, 0x40, 0x62, 0x3f, 0x63, 0x79,
		0xe0, 0xa1, 0x42, 0x48, 0x20, 0xeb, 0x49, 0xb7,
		0x4b, 0x1d, 0x6e, 0x81, 0x5b, 0x3a, 0x2e, 0xdb,
	};

	vermeer_bind_stock_file(VERMEER_FSTAB_MOUNT "/lib64/libarcsoft_qnnhtp.so",
			      "/odm/lib64/libarcsoft_qnnhtp.so",
			      "u:object_r:vendor_file:s0", 42688, qnn);
	vermeer_bind_stock_file(VERMEER_FSTAB_MOUNT "/mivivendorstreamconfig.json",
			      "/odm/etc/camera/xiaomi/mivivendorstreamconfig.json",
			      "u:object_r:vendor_configs_file:s0", 14366, streams);
	vermeer_bind_stock_file(VERMEER_FSTAB_MOUNT "/lib64/com.xiaomi.plugin.offlinepostproc.so",
			      "/odm/lib64/camera/plugins/com.xiaomi.plugin.offlinepostproc.so",
			      "u:object_r:vendor_file:s0", 95184, offlinepostproc);
	/* Keep the 4K HDR10+ IPE-to-memcpy link linear for the P010 encoder. */
	vermeer_bind_stock_file(VERMEER_FSTAB_MOUNT "/lib64/com.qti.chiusecaseselector.so",
			      "/odm/lib64/com.qti.chiusecaseselector.so",
			      "u:object_r:vendor_file:s0", 1654040, chi_selector);
}

static bool vermeer_bind_citsensor_impl(const char *odm_cit_rc)
{
	static const u8 stock[SHA256_DIGEST_SIZE] = {
		0xe2, 0x40, 0x98, 0xdb, 0xa8, 0x08, 0x44, 0xd0,
		0x01, 0xb8, 0xe3, 0x38, 0xdb, 0x9d, 0x82, 0x2a,
		0xd9, 0x84, 0x30, 0x2b, 0xaf, 0xf2, 0xa1, 0x99,
		0x9d, 0xfe, 0x65, 0xef, 0x35, 0x59, 0x72, 0x92,
	};
	const char *dst = !strcmp(odm_cit_rc, "/system/odm" VERMEER_CIT_RC) ?
		"/system/odm" VERMEER_CIT_IMPL :
		"/odm" VERMEER_CIT_IMPL;

	/* Route-B lacks display.qservice; keep citsensor disabled if unpatched. */
	return vermeer_bind_stock_file(
		VERMEER_FSTAB_MOUNT "/lib64/vendor.xiaomi.sensor.citsensorservice@2.0-impl.so",
		dst, "u:object_r:vendor_file:s0", 1055608, stock);
}

static void vermeer_bind_camera_provider_rc(const char *odm_cit_rc)
{
#if IS_ENABLED(CONFIG_XIAOMI_VERMEER_ADSPRPC_COMPAT)
	static const u8 stock_rc[SHA256_DIGEST_SIZE] = {
		0xb4, 0xbb, 0x01, 0x9f, 0x4b, 0x33, 0x44, 0xef,
		0x40, 0x36, 0x9d, 0xf2, 0x29, 0x93, 0x60, 0x00,
		0x4b, 0x5c, 0x78, 0x33, 0x16, 0xec, 0x82, 0xec,
		0x7e, 0x17, 0x63, 0x87, 0x6d, 0xe7, 0x35, 0x19,
	};
	const char *dst = !strcmp(odm_cit_rc, "/system/odm" VERMEER_CIT_RC) ?
		"/system/odm" VERMEER_CAM_PROVIDER_RC :
		"/odm" VERMEER_CAM_PROVIDER_RC;

	vermeer_bind_stock_file(VERMEER_FSTAB_MOUNT "/vendor.qti.camera.provider-service_64.rc",
				dst, "u:object_r:vendor_configs_file:s0", 1013, stock_rc);
#endif
}

/* A different ODM policy may describe different devices or HALs. */
static void vermeer_bind_audio_policy(void)
{
	static const char path[] = "/odm/etc/audio/sku_kalama_qssi/audio_policy_configuration.xml";
	static const u8 legacy[SHA256_DIGEST_SIZE] = {
		0x54, 0x15, 0xe1, 0x32, 0xa6, 0xe1, 0xe2, 0x3b,
		0xf2, 0xa0, 0x31, 0xd8, 0x54, 0xed, 0x03, 0x0e,
		0x5c, 0xe6, 0xe1, 0x1b, 0x6b, 0x5c, 0xf9, 0x20,
		0xc1, 0x32, 0xa6, 0x3b, 0xf4, 0x69, 0x6a, 0x1a,
	};
	static const u8 os402[SHA256_DIGEST_SIZE] = {
		0x2a, 0xdf, 0x0c, 0x49, 0x68, 0x56, 0x46, 0x72,
		0x3b, 0xe9, 0xd1, 0x18, 0xbd, 0x6f, 0x8e, 0x45,
		0x71, 0x56, 0x1f, 0x9a, 0x1d, 0xa7, 0xb0, 0xfe,
		0xb2, 0xa5, 0x0c, 0x6e, 0x9e, 0xcf, 0xf4, 0xc8,
	};
	struct file *file __free(fput) = filp_open(path, O_RDONLY, 0);
	u8 *buf __free(kvfree) = NULL;
	u8 digest[SHA256_DIGEST_SIZE];
	const u8 *expected;
	loff_t size;
	loff_t pos = 0;

	if (IS_ERR(file))
		return;
	size = i_size_read(file_inode(file));
	if (size == 44431)
		expected = legacy;
	else if (size == 44445)
		expected = os402;
	else
		return;
	buf = kvmalloc(size, GFP_KERNEL);
	if (!buf || kernel_read(file, buf, size, &pos) != size)
		return;
	sha256(buf, size, digest);
	if (!memcmp(digest, expected, sizeof(digest)))
		vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/audio_policy_configuration.xml", path);
}

struct vermeer_bind_entry {
	const char *src;
	const char *dst;
	bool required;
};

static const struct vermeer_bind_entry vermeer_route_b_binds[] = {
	{ VERMEER_FSTAB_MOUNT "/os402-minidump.rc",
	  "/vendor/etc/init/minidump.rc", false },
	{ VERMEER_FSTAB_MOUNT "/os402-diagcommd.rc",
	  "/vendor/etc/init/diagcommd.rc", false },
	{ VERMEER_FSTAB_MOUNT "/os402-init.qti.kernel.rc",
	  "/vendor/etc/init/hw/init.qti.kernel.rc", false },
	{ VERMEER_FSTAB_MOUNT "/os402-init.target.rc",
	  "/vendor/etc/init/hw/init.target.rc", false },
	{ VERMEER_FSTAB_MOUNT "/mi_ric.rc",
	  "/vendor/etc/init/mi_ric.rc", false },
	{ VERMEER_FSTAB_MOUNT "/vendor.qsap.sensors.rc",
	  "/vendor/etc/init/vendor.qsap.sensors.rc", false },
	{ VERMEER_FSTAB_MOUNT "/qesdk-manager.rc",
	  "/vendor/etc/init/qesdk-manager.rc", false },
	{ VERMEER_FSTAB_MOUNT "/gatekeeper-recover.rc",
	  "/vendor/etc/init/android.hardware.gatekeeper@1.0-service-qti.rc", false },
	{ VERMEER_FSTAB_MOUNT "/init.qcom.rc",
	  "/vendor/etc/init/hw/init.qcom.rc", false },
	{ VERMEER_FSTAB_MOUNT "/dataqti.rc",
	  "/vendor/etc/init/dataqti.rc", false },
	{ VERMEER_FSTAB_MOUNT "/fstab.qcom",
	  "/vendor/etc/fstab.qcom", true },
	{ VERMEER_FSTAB_MOUNT "/netmgr_config.xml",
	  "/vendor/etc/data/netmgr_config.xml", false },
	{ VERMEER_FSTAB_MOUNT "/ueventd.rc",
	  "/vendor/etc/ueventd.rc", false },
	{ VERMEER_FSTAB_MOUNT "/vendor_modprobe.sh",
	  "/vendor/bin/vendor_modprobe.sh", false },
	{ VERMEER_FSTAB_MOUNT "/system_dlkm_modprobe.sh",
	  "/vendor/bin/system_dlkm_modprobe.sh", false },
	{ VERMEER_FSTAB_MOUNT "/build.prop",
	  "/vendor/build.prop", false },
	{ VERMEER_FSTAB_MOUNT "/vendor_sepolicy.cil",
	  "/vendor/etc/selinux/vendor_sepolicy.cil", false },
	{ VERMEER_FSTAB_MOUNT "/libnativedisplay.so",
	  "/system/lib64/libnativedisplay.so", false },
	{ VERMEER_FSTAB_MOUNT "/hevc-init.rc",
	  "/system/etc/init/hw/init.rc", false },
	{ VERMEER_FSTAB_MOUNT "/libEGL.so",
	  "/system/lib64/libEGL.so", false },
	{ VERMEER_FSTAB_MOUNT "/vendor_file_contexts",
	  "/vendor/etc/selinux/vendor_file_contexts", false },
	{ VERMEER_FSTAB_MOUNT "/vendor_service_contexts",
	  "/vendor/etc/selinux/vendor_service_contexts", false },
	{ VERMEER_FSTAB_MOUNT "/composer.rc",
	  "/vendor/etc/init/vendor.qti.hardware.display.composer-service.rc", false },
	{ VERMEER_FSTAB_MOUNT "/vintf_allocator.xml",
	  "/vendor/etc/vintf/manifest/vendor.qti.hardware.display.allocator-service.xml", false },
	{ VERMEER_FSTAB_MOUNT "/vintf_mapper.xml",
	  "/vendor/etc/vintf/manifest/android.hardware.graphics.mapper-impl-qti-display.xml", false },
	{ VERMEER_FSTAB_MOUNT "/vintf_composer.xml",
	  "/vendor/etc/vintf/manifest/vendor.qti.hardware.display.composer-service.xml", false },
	{ VERMEER_FSTAB_MOUNT "/vintf_non_qmaa.xml",
	  "/vendor/etc/vintf/manifest/manifest_non_qmaa.xml", false },
	{ VERMEER_FSTAB_MOUNT "/sscrpcd.rc",
	  "/vendor/etc/init/vendor.sensors.sscrpcd.rc", false },
	{ VERMEER_FSTAB_MOUNT "/sscrpcd",
	  "/vendor/bin/sscrpcd", false },
	{ VERMEER_FSTAB_MOUNT "/hals.conf",
	  "/vendor/etc/sensors/hals.conf", false },
	{ VERMEER_FSTAB_MOUNT "/boot_hal_disabled.rc",
	  "/vendor/etc/init/vendor.qti.adsprpc-guestos-service.rc", false },
	{ VERMEER_FSTAB_MOUNT "/audio-pd.rc",
	  "/vendor/etc/init/vendor.qti.audio-adsprpc-service.rc", false },
	{ VERMEER_FSTAB_MOUNT "/audioadsprpcd",
	  "/vendor/bin/audioadsprpcd", false },
#if !IS_ENABLED(CONFIG_XIAOMI_VERMEER_ADSPRPC_COMPAT)
	{ VERMEER_FSTAB_MOUNT "/boot_hal_disabled.rc",
	  "/vendor/etc/init/vendor.qti.cdsprpc-service.rc", false },
#endif
	{ VERMEER_FSTAB_MOUNT "/boot_hal_disabled.rc",
	  "/vendor/etc/init/qwesd.rc", false },
	{ VERMEER_FSTAB_MOUNT "/boot_hal_disabled.rc",
	  "/vendor/etc/init/modemManager.rc", false },
	{ VERMEER_FSTAB_MOUNT "/boot_hal_disabled.rc",
	  "/vendor/etc/init/init.time_daemon.rc", false },
	{ VERMEER_FSTAB_MOUNT "/video-codec.rc",
	  "/vendor/etc/init/vendor.qti.media.c2@1.0-service.rc", false },
	{ VERMEER_FSTAB_MOUNT "/c2_manifest_video.xml",
	  "/vendor/etc/vintf/manifest/c2_manifest_vendor.xml", false },
	{ VERMEER_FSTAB_MOUNT "/video_system_specs.json",
	  "/vendor/etc/media_kalama/video_system_specs.json", false },
	{ VERMEER_FSTAB_MOUNT "/media_codecs_sw.xml",
	  "/vendor/etc/media_codecs.xml", false },
	{ VERMEER_FSTAB_MOUNT "/media_codecs_sw.xml",
	  "/vendor/etc/media_codecs_kalama.xml", false },
	{ VERMEER_FSTAB_MOUNT "/media_codecs_sw.xml",
	  "/vendor/etc/media_codecs_kalama_vendor.xml", false },
	{ VERMEER_FSTAB_MOUNT "/audio_effects.xml",
	  "/vendor/etc/audio/sku_kalama/audio_effects.xml", false },
	{ VERMEER_FSTAB_MOUNT "/allocator-service",
	  "/vendor/bin/hw/vendor.qti.hardware.display.allocator-service", false },
	{ VERMEER_FSTAB_MOUNT "/composer3-service",
	  "/vendor/bin/hw/vendor.qti.hardware.display.composer-service", false },
	{ VERMEER_FSTAB_MOUNT "/displayfeature-service",
	  "/vendor/bin/hw/vendor.xiaomi.hardware.displayfeature@1.0-service", false },
	{ VERMEER_FSTAB_MOUNT "/bt_qti.rc",
	  "/vendor/etc/init/android.hardware.bluetooth@1.1-service-qti.rc", false },
	{ VERMEER_FSTAB_MOUNT "/bt_qti_aux-service",
	  "/vendor/bin/hw/android.hardware.bluetooth@1.1-service-qti", false },
	{ VERMEER_FSTAB_MOUNT,
	  "/vendor/vm-system", false },
};

static void vermeer_bind_btlinux(void)
{
	const char *src = VERMEER_FSTAB_MOUNT "/vermeer-btlinux-mimd";
	const char *dst = "/vendor/bin/hw/vendor.xiaomi.hardware.mimd@2.0-service";
	int ret;

	/* Current ROM layouts execute the labeled file on the read-only bind. */
	if (!vermeer_check_exact_label(VERMEER_FSTAB_MOUNT "/vermeer-btlinux", NULL)) {
		ret = vermeer_check_exact_label("/vendor/vm-system/vermeer-btlinux",
						"u:object_r:hal_bluetooth_btlinux_exec:s0");
		if (ret)
			pr_err("Vermeer: Bluetooth overlay unavailable: %d\n", ret);
		return;
	}

	/* Old images repurposed MiMD, or Boot Control on temporary boots. */
	vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/boot_hal_disabled.rc",
			      "/vendor/etc/init/vendor.xiaomi.hardware.mimd@2.0-service.rc");
	if (vermeer_check_exact_label(src, NULL) == -ENOENT) {
		src = VERMEER_FSTAB_MOUNT "/vermeer-btlinux-service";
		dst = "/vendor/bin/hw/android.hardware.boot@1.2-service";
		vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/vintf_non_qmaa.xml",
				      "/vendor/etc/vintf/manifest/android.hardware.boot@1.2.xml");
		vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/boot_hal_disabled.rc",
				      "/vendor/etc/init/android.hardware.boot@1.2-service.rc");
	}
	ret = vermeer_check_exact_label(src, "u:object_r:hal_bluetooth_btlinux_exec:s0");
	if (!ret)
		ret = vermeer_fstab_mount(src, dst, NULL, MS_BIND);
	pr_info("VERMEER FSTAB: bind btlinux to %s rc=%d\n", dst, ret);
}

static int vermeer_mount_assets(void)
{
	struct file *image;
	struct path parent;
	struct dentry *dentry;
	loff_t pos = 0;
	__le32 magic;
#ifdef CONFIG_XIAOMI_VERMEER_VENDOR_BOOT
	struct file *source __free(fput) = xchg(&vermeer_overlay, NULL);
	void *buffer __free(kvfree) = NULL;
	loff_t offset = 0;
	size_t size;
#else
	size_t size = vermeer_fstab_end - vermeer_fstab_start;
#endif
	size_t written = 0;
	ssize_t len;
	int ret;

#ifdef CONFIG_XIAOMI_VERMEER_VENDOR_BOOT
	if (!source)
		return -ENOENT;
	size = i_size_read(file_inode(source));
	if (size < SZ_4K || size > SZ_64M || !IS_ALIGNED(size, SZ_4K))
		return -EINVAL;
	buffer = kvmalloc(SZ_1M, GFP_KERNEL);
	if (!buffer)
		return -ENOMEM;
#endif
	/* Stage Route-B EROFS onto /dev/ram15 (RAMDISK_MAJOR, minor 15),
	 * mark ram15 read-only, and mount EROFS via standard get_tree_bdev_flags().
	 * Block-backed EROFS uses submit_bio() -> brd_submit_bio() with native
	 * SECURITY_FS_USE_XATTR and zero backing-file SELinux permission issues. */
	ret = vermeer_mkdir(VERMEER_FSTAB_WORK, 0700);
	if (ret) {
		vermeer_ice_note("route_b(mkdir_rc=%d); ", ret);
		return ret;
	}
	dentry = start_creating_path(AT_FDCWD, VERMEER_FSTAB_DISK, &parent, 0);
	if (IS_ERR(dentry)) {
		ret = PTR_ERR(dentry);
		vermeer_ice_note("route_b(path_rc=%d); ", ret);
		return ret;
	}
	ret = vfs_mknod(mnt_idmap(parent.mnt), d_inode(parent.dentry),
			dentry, S_IFBLK | 0600, MKDEV(RAMDISK_MAJOR, 15));
	end_creating_path(&parent, dentry);
	if (ret) {
		vermeer_ice_note("route_b(mknod_rc=%d); ", ret);
		return ret;
	}
	image = filp_open(VERMEER_FSTAB_DISK, O_RDWR, 0);
	if (IS_ERR(image)) {
		ret = PTR_ERR(image);
		vermeer_ice_note("route_b(open_rc=%d); ", ret);
		return ret;
	}
	while (written < size) {
		size_t chunk = min_t(size_t, size - written, 1024 * 1024);

#ifdef CONFIG_XIAOMI_VERMEER_VENDOR_BOOT
		offset = written;
		len = kernel_read(source, buffer, chunk, &offset);
		if (len != chunk) {
			ret = len < 0 ? len : -EIO;
			break;
		}
		len = kernel_write(image, buffer, chunk, &pos);
#else
		len = kernel_write(image, vermeer_fstab_start + written, chunk, &pos);
#endif
		if (len <= 0) {
			ret = len < 0 ? len : -EIO;
			break;
		}
		written += len;
	}
	if (written == size) {
		ret = vfs_fsync(image, 0);
		if (!ret) {
			pos = 1024;
			len = kernel_read(image, &magic, sizeof(magic), &pos);
			if (len != sizeof(magic) || le32_to_cpu(magic) != EROFS_SUPER_MAGIC_V1)
				ret = -EIO;
		}
	} else if (!ret) {
		ret = -EIO;
	}
	if (!ret)
		set_disk_ro(file_bdev(image)->bd_disk, true);
	fput(image);
	pr_emerg("VERMEER FSTAB: staged ram15 EROFS sz=%zu rc=%d\n", size, ret);
	if (ret) {
		vermeer_ice_note("route_b(ram_rc=%d,w=%zu); ", ret, written);
		return ret;
	}
	ret = vermeer_mkdir(VERMEER_FSTAB_MOUNT, 0755);
	if (ret)
		return ret;
	ret = vermeer_fstab_mount(VERMEER_FSTAB_DISK, VERMEER_FSTAB_MOUNT,
				  "erofs", MS_RDONLY);
	vermeer_unlink(VERMEER_FSTAB_DISK);
	if (ret) {
		pr_emerg("VERMEER FSTAB: EROFS mount failed rc=%d\n", ret);
		vermeer_ice_note("route_b(erofs_rc=%d); ", ret);
		return ret;
	}

	return 0;
}

static int vermeer_bind_vendor_fstab(void)
{
	int i, bind_ok = 0, prop_ok = 0;
	int ret = vermeer_mount_assets();

	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(vermeer_route_b_binds); i++) {
		const struct vermeer_bind_entry *entry = &vermeer_route_b_binds[i];
		const char *src = entry->src;
		int brc;

		if (!strcmp(entry->dst, VERMEER_FSTAB) &&
		    !vermeer_check_exact_label(VERMEER_FSTAB_MOUNT "/fstab.blank",
					       "u:object_r:vendor_configs_file:s0") &&
		    vermeer_blank_userdata())
			src = VERMEER_FSTAB_MOUNT "/fstab.blank";
		brc = vermeer_bind_verified(src, entry->dst);
		if (!brc) {
			bind_ok++;
		} else if (vermeer_route_b_binds[i].required) {
			vermeer_ice_note("route_b(req_fail=%d,rc=%d); ", i, brc);
			return brc;
		}
	}

	vermeer_bind_btlinux();

	{
		struct file *pf = filp_open("/vendor/build.prop", O_RDONLY, 0);
		if (!IS_ERR(pf)) {
			char *pbuf = kzalloc(2048, GFP_KERNEL);
			if (pbuf) {
				loff_t ppos = 0;
				ssize_t r = kernel_read(pf, pbuf, 2047, &ppos);
				if (r > 0 && strstr(pbuf, "ro.vndk.version=33"))
					prop_ok = 1;
				kfree(pbuf);
			}
			fput(pf);
		}
	}

	pr_emerg("K70ROUTEB: binds=%d/%zu prop=%d\n",
		 bind_ok, ARRAY_SIZE(vermeer_route_b_binds), prop_ok);
	vermeer_ice_note("route_b(b=%d/%zu,p=%d); ",
			 bind_ok, ARRAY_SIZE(vermeer_route_b_binds), prop_ok);
	return 0;
}

static void vermeer_mount_route_b_hw_overlays(void)
{
	static bool done;
	int ovl64_rc, ovl32_rc, chk_ok = 0, elf_ok = 0;

	if (done)
		return;
	done = true;

	/* Called in second-stage init (u:r:init:s0), which has mounton on vendor_file
	 * (/vendor/lib64, /vendor/lib) and full read/getattr/open/map on vendor_file_type
	 * (including same_process_hal_file & vendor_hal_file) for overlayfs creator_cred. */
	ovl64_rc = vermeer_fstab_mount_data("overlay", "/vendor/lib64", "overlay", MS_RDONLY,
					    "lowerdir=/vendor/vm-system/lib64:/vendor/lib64");
	ovl32_rc = vermeer_fstab_mount_data("overlay", "/vendor/lib", "overlay", MS_RDONLY,
					    "lowerdir=/vendor/vm-system/lib:/vendor/lib");
	/*
	 * fstab.qcom mounts /vendor/lib/rfsa/adsp before persist triggers this
	 * function, so mounting /vendor/lib above shadows the ODM camera DSP
	 * skeletons (libbitml_nsp_v2_skel.so, libSnpeHtpV73Skel.so, etc.).
	 * Re-stack /vendor/lib/rfsa/adsp on top of /vendor/lib when present.
	 */
	if (!ovl32_rc) {
		struct path adsp_path;

		if (!kern_path("/odm/mount/camera/lib/rfsa/adsp",
			       LOOKUP_FOLLOW | LOOKUP_DIRECTORY, &adsp_path)) {
			int ovl_adsp_rc;

			path_put(&adsp_path);
			ovl_adsp_rc = vermeer_fstab_mount_data(
				"overlay", "/vendor/lib/rfsa/adsp", "overlay",
				MS_RDONLY,
				"lowerdir=/odm/mount/camera/lib/rfsa/adsp:/vendor/lib/rfsa/adsp");
			pr_emerg("K70ROUTEB: ovl_adsp=%d\n", ovl_adsp_rc);
		}
	}

	if (!vermeer_check_exact_label("/vendor/lib64/hw/vulkan.freedreno.so",
				       "u:object_r:same_process_hal_file:s0"))
		chk_ok++;
	if (!vermeer_check_exact_label("/vendor/lib64/hw/mapper.vermeer.so",
				       "u:object_r:same_process_hal_file:s0"))
		chk_ok++;
	if (!vermeer_check_exact_label("/vendor/lib/hw/vulkan.freedreno.so",
				       "u:object_r:same_process_hal_file:s0"))
		chk_ok++;
	if (!vermeer_check_exact_label("/vendor/lib/hw/mapper.vermeer.so",
				       "u:object_r:same_process_hal_file:s0"))
		chk_ok++;
	if (!vermeer_check_exact_label("/vendor/lib64/hw/gralloc.default.so", NULL))
		chk_ok++;

	{
		struct file *ef = filp_open("/vendor/lib64/hw/vulkan.freedreno.so", O_RDONLY, 0);
		if (!IS_ERR(ef)) {
			u8 hdr[4] = {};
			loff_t epos = 0;
			if (kernel_read(ef, hdr, 4, &epos) == 4 &&
			    hdr[0] == 0x7f && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F')
				elf_ok = 1;
			fput(ef);
		}
	}

	{
		int ovlfw_rc = vermeer_fstab_mount_data("overlay", "/vendor/firmware", "overlay", MS_RDONLY,
							"lowerdir=/vendor/vm-system/fw:/vendor/firmware");
		pr_emerg("K70ROUTEB: ovl64=%d ovl32=%d ovlfw=%d chk=%d/5 elf=%d\n",
			 ovl64_rc, ovl32_rc, ovlfw_rc, chk_ok, elf_ok);
		vermeer_ice_note("rb_ovl(o64=%d,o32=%d,fw=%d,c=%d/5,e=%d); ",
				 ovl64_rc, ovl32_rc, ovlfw_rc, chk_ok, elf_ok);
	}
	WRITE_ONCE(vermeer_fw_ready, true);
	driver_deferred_probe_trigger();
	pr_emerg("K70CONN: vermeer_fw_ready=1 deferred probes triggered\n");
}

/* Skyward mounts vendor itself, so Android's persist callback never runs. */
static void vermeer_recovery_firmware(void)
{
	int ret = vermeer_mount_assets();

	if (!ret) {
		ret = vermeer_mkdir("/lib/firmware", 0755);
		if (!ret || ret == -EEXIST)
			ret = vermeer_fstab_mount(VERMEER_FSTAB_MOUNT "/fw", "/lib/firmware",
						  NULL, MS_BIND);
	}
	if (ret)
		pr_warn("Vermeer: Skyward firmware mount failed: %d\n", ret);
	else
		WRITE_ONCE(vermeer_fw_ready, true);
}

void vermeer_mount_complete(const char *kernel_dev, const char *target,
			    const char *kernel_type, unsigned long flags, int ret)
{
	bool data_fs = kernel_type && (!strcmp(kernel_type, "f2fs") ||
				      !strcmp(kernel_type, "mifs"));
	bool userdata_mount = !strcmp(target, "/data") && data_fs;

	if ((is_global_init(current) || userdata_mount) &&
	    !(flags & (MS_BIND | MS_REMOUNT | MS_MOVE)))
		vermeer_debug_mount(target, ret);
	if (userdata_mount) {
		vermeer_ice_note("userdata_mount(src=%s,ro=%d,rc=%d); ",
				 kernel_dev ?: "-", !!(flags & MS_RDONLY), ret);
		pr_emerg("VERMEER FSTAB: /data src=%s ro=%d rc=%d\n",
			 kernel_dev ?: "-", !!(flags & MS_RDONLY), ret);
	}
	if (task_pid_nr(current) == 1) {
#if defined(CONFIG_XIAOMI_VERMEER_BOOT_LOG) || defined(CONFIG_XIAOMI_VERMEER_ALT_PSTORE)
		if (!ret && !strcmp(target, "/metadata") && data_fs &&
		    !(flags & (MS_BIND | MS_RDONLY | MS_REMOUNT | MS_MOVE)))
			vermeer_start_bootlog();
#endif
		{
			static bool vendor_mounted, gpu_probed;
			static const char *odm_cit_rc, *system_ext_root;

			if (!ret && !strcmp(target, "/vendor") &&
			    kernel_type && !strcmp(kernel_type, "erofs")) {
				int bind_rc = vermeer_bind_vendor_fstab();

				vendor_mounted = true;
				if (!bind_rc)
					vermeer_bind_aod_sensor();
				pr_emerg("VERMEER FSTAB: override rc=%d\n", bind_rc);
				if (!bind_rc)
					vermeer_enable_writable_userdata();
				{
					extern bool qcom_scm_has_wrapped_key_v0_support(void);
					bool v0 = qcom_scm_has_wrapped_key_v0_support();
					pr_emerg("K70DIAG: after vendor mount v0_avail=%d\n", v0);
				}
			}
			/* Remember the actual ODM mount even when vendor mounts last. */
			if (!ret && kernel_type && !strcmp(kernel_type, "erofs")) {
				if (!strcmp(target, "/odm"))
					odm_cit_rc = "/odm" VERMEER_CIT_RC;
				else if (!strcmp(target, "/system/odm"))
					odm_cit_rc = "/system/odm" VERMEER_CIT_RC;
			}
			/* system_ext and vendor may mount in either order. */
			if (!ret && kernel_type && !strcmp(kernel_type, "erofs") &&
			    !(flags & (MS_BIND | MS_REMOUNT | MS_MOVE))) {
				if (!strcmp(target, "/system_ext"))
					system_ext_root = "/system_ext";
				else if (!strcmp(target, "/system/system_ext"))
					system_ext_root = "/system/system_ext";
			}
			if (vendor_mounted && system_ext_root) {
				const char *root = system_ext_root;
				const char *sf = !strcmp(root, "/system/system_ext") ?
					"/system/system_ext/lib64/libsurfaceflinger.so" :
					"/system_ext/lib64/libsurfaceflinger.so";

				system_ext_root = NULL;
				vermeer_bind_pq_target(sf);
				vermeer_bind_system_ext_init(root);
			}
			if (vendor_mounted && odm_cit_rc && !gpu_probed) {
				int d_ok = 0, cam_ok = 0;

				vermeer_bind_audio_policy();
				if (!vermeer_bind_citsensor_impl(odm_cit_rc))
					d_ok = !vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/boot_hal_disabled.rc",
								      odm_cit_rc);
				vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/camxoverridesettings.txt",
						      "/odm/etc/camera/camxoverridesettings.txt");
				vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/media_profiles_kalama.xml",
						      "/odm/etc/media_profiles_kalama.xml");
				vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/camera.xiaomi.so",
						      "/odm/lib64/hw/camera.xiaomi.so");
				vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/com.qti.node.gpu.so",
						      "/odm/lib64/camera/components/com.qti.node.gpu.so");
				vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/com.mi.node.gpu3rd.so",
						      "/odm/lib64/camera/components/com.mi.node.gpu3rd.so");
				/* Only the OS4.0.2.0 overlay supplies these buffer adapters. */
				if (!vermeer_check_exact_label(VERMEER_FSTAB_MOUNT "/lib64/libalLDC.so", NULL) &&
				    !vermeer_check_exact_label(VERMEER_FSTAB_MOUNT "/lib64/libalAILDC.so", NULL)) {
					vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/lib64/libalLDC.so",
							      "/odm/lib64/libalLDC.so");
					vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/lib64/libalAILDC.so",
							      "/odm/lib64/libalAILDC.so");
				}
				{
					int rc;

					rc = vermeer_bind_verified(
						VERMEER_FSTAB_MOUNT "/lib64/libSNPE.so",
						"/vendor/lib64/libSNPE.so");
					pr_emerg("VERMEER FSTAB: bound SNPE exception runtime rc=%d\n", rc);
				}
				vermeer_bind_hdr();
				vermeer_bind_camera_provider_rc(odm_cit_rc);
				if (!vermeer_check_exact_label(VERMEER_FSTAB_MOUNT "/lib64/libOpenCL.so", NULL)) {
					int rc;

					rc = vermeer_bind_verified(
						VERMEER_FSTAB_MOUNT "/lib64/libOpenCL.so",
						"/vendor/lib64/libOpenCL.so");
					pr_emerg("VERMEER FSTAB: bound OpenCL MFSR adapter rc=%d\n", rc);
				}
				vermeer_ice_note("odm_dis(%d) cam(%d); ", d_ok, cam_ok);
				gpu_probed = true;
				vermeer_probe_adreno_hw();
			}
		}
		if (!ret && !strcmp(target, "/vendor/etc/camera") &&
		    kernel_type && !strcmp(kernel_type, "overlay")) {
			vermeer_bind_verified(VERMEER_FSTAB_MOUNT "/camxoverridesettings.txt",
					      "/vendor/etc/camera/camxoverridesettings.txt");
		}
		if (!strcmp(target, "/mnt/vendor/persist")) {
			if (!ret)
				vermeer_wifi_load_mac();
			pr_emerg("VERMEER FSTAB: persist ro=%d rc=%d\n", !!(flags & MS_RDONLY), ret);
			vermeer_mount_route_b_hw_overlays();
		}
		if (!ret && !strcmp(target, "/vendor/firmware_mnt")) {
			if (vermeer_skyward && !READ_ONCE(vermeer_fw_ready))
				vermeer_recovery_firmware();
			WRITE_ONCE(vermeer_firmware_mnt_ready, true);
			driver_deferred_probe_trigger();
			pr_emerg("VERMEER FSTAB: firmware_mnt ready, deferred probes triggered\n");
		}
		if (!strcmp(target, "/mnt/vendor/qmcs")) {
			pr_emerg("VERMEER FSTAB: qmcs ro=%d rc=%d\n", !!(flags & MS_RDONLY), ret);
		}
		pr_emerg("VERMEER INIT: mount %s -> %s type=%s flags=%#lx rc=%d\n",
			 kernel_dev ?: "-", *target ? target : "?",
			 kernel_type ?: "-", flags, ret);
	}
}
