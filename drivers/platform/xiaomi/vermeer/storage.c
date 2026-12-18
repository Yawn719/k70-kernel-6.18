// SPDX-License-Identifier: GPL-2.0-only
/* Guard the physical partitions during Vermeer first-stage init. */
#include <crypto/sha2.h>
#include <linux/bio.h>
#include <linux/file.h>
#include <linux/init_syscalls.h>
#include <linux/soc/qcom/vermeer.h>
#include <linux/blkdev.h>
#include <linux/initrd.h>
#include <linux/namei.h>
#include <linux/sizes.h>
#include <linux/soc/qcom/vermeer_block.h>
#include <linux/vermeer_diag.h>

static bool vermeer_recovery __ro_after_init;

static bool __init vermeer_ramdisk_file(const char *name, umode_t required)
{
	struct path path;
	umode_t mode;

	if (kern_path(name, LOOKUP_NO_SYMLINKS, &path))
		return false;
	mode = d_inode(path.dentry)->i_mode;
	path_put(&path);
	return S_ISREG(mode) && (mode & required) == required;
}

bool vermeer_skyward __ro_after_init;

static bool vermeer_skyward_verified __ro_after_init;

/*
 * During sideload, ueventd can still be removing the old dm-N node when
 * the next COW image is mapped. Avoid immediate reuse of dynamic minors
 * in this recovery, without sleeping under the DM minor lock.
 */
bool vermeer_cycle_dm_minors(void)
{
	return READ_ONCE(vermeer_skyward_verified);
}

static bool __init vermeer_ramdisk_matches(const char *name, const char *hash)
{
	struct file *file __free(fput) = filp_open(name, O_RDONLY | O_NOFOLLOW, 0);
	u8 expected[SHA256_DIGEST_SIZE], digest[SHA256_DIGEST_SIZE];
	u8 *buf __free(kfree) = NULL;
	loff_t pos = 0, size;

	if (IS_ERR(file) || !S_ISREG(file_inode(file)->i_mode))
		return false;
	size = i_size_read(file_inode(file));
	if (size <= 0 || size > SZ_16K)
		return false;
	buf = kmalloc(size, GFP_KERNEL);
	if (!buf || kernel_read(file, buf, size, &pos) != size)
		return false;
	sha256(buf, size, digest);
	return !hex2bin(expected, hash, sizeof(expected)) &&
	       !memcmp(expected, digest, sizeof(digest));
}

/* Only the tested Skyward 0.3.0-onyx.1 device profile uses these paths. */
static void __init vermeer_setup_skyward(void)
{
	static const char profile[] =
		"6376a87de8ac6f9eec1e6bbe959d6017a19b6a2c874f572e3a13b26273dec282";
	static const char fstab[] =
		"176328ecdc5f0d49a86c46b617df1d6084b5715bbc253521781abad54a2a35f3";

	if (!vermeer_ramdisk_matches("/skyward/device.toml", profile))
		return;

	/* Skyward mounts vendor outside PID 1. Verify its wrapped-key fstab
	 * before F2FS can issue recovery writes through dm-default-key.
	 */
	if (vermeer_ramdisk_matches("/system/etc/recovery.fstab", fstab)) {
		WRITE_ONCE(vermeer_skyward_verified, true);
		pr_info("Vermeer: Skyward fstab verified, userdata partition writable\n");
	} else {
		pr_warn("Vermeer: unknown Skyward fstab, keeping userdata protected\n");
	}

	/* Publish both before init parses services and servicemanager reads VINTF. */
	if (init_link("/vermeer-keymint.xml", "/system/etc/vintf/manifest/vermeer-keymint.xml") ||
	    init_link("/vermeer-skyward.rc", "/system/etc/init/vermeer-skyward.rc")) {
		pr_warn("Vermeer: Skyward service files unavailable\n");
		return;
	}
	vermeer_skyward = true;
}

/* Skyward has no boot mode flag. Check the ramdisk before userspace mounts. */
static int __init vermeer_detect_recovery(void)
{
	wait_for_initramfs();
	if (vermeer_ramdisk_file("/system/bin/recovery", S_IXUSR) &&
	    vermeer_ramdisk_file("/system/etc/recovery.fstab", 0)) {
		WRITE_ONCE(vermeer_recovery, true);
		vermeer_setup_skyward();
		pr_info("Vermeer: recovery ramdisk, allowing misc BCB updates\n");
	}
	return 0;
}
late_initcall_sync(vermeer_detect_recovery);

void vermeer_protect_userdata(struct block_device *bdev)
{
	if (!bdev->bd_meta_info || strcmp(bdev->bd_meta_info->volname, "userdata"))
		return;
	bdev_set_flag(bdev, BD_VERMEER_USERDATA);
	vermeer_ice_note("userdata_part(%pg); ", bdev);
	if (!READ_ONCE(vermeer_skyward_verified))
		pr_info("Vermeer: %pg protected until fstab is verified\n", bdev);
}

static int vermeer_is_userdata(struct device *dev, const void *name)
{
	struct block_device *bdev = dev_to_bdev(dev);

	return bdev_is_partition(bdev) && bdev->bd_meta_info &&
	       !strcmp(bdev->bd_meta_info->volname, name);
}

void vermeer_enable_writable_userdata(void)
{
	struct device *dev;

	dev = class_find_device(&block_class, NULL, "userdata", vermeer_is_userdata);
	if (!dev) {
		vermeer_ice_note("userdata_unlock(rc=%d); ", -ENODEV);
		return;
	}
	bdev_clear_flag(dev_to_bdev(dev), BD_VERMEER_USERDATA);
	put_device(dev);
	pr_info("VERMEER FSTAB: userdata writable after fstab verification\n");
	vermeer_ice_note("userdata_unlock(rc=0); ");
}

static bool vermeer_protected_partition(struct block_device *bdev)
{
	const struct partition_meta_info *info = bdev->bd_meta_info;

	/* Keep Android init's recovery boot message off physical misc. */
	return bdev_test_flag(bdev, BD_VERMEER_USERDATA) ||
	       (info && !strcmp(info->volname, "misc"));
}

static bool bio_writes_vermeer_protected_partition(struct bio *bio)
{
	struct block_device *bdev = bio->bi_bdev;
	sector_t sector = bio->bi_iter.bi_sector;
	unsigned int sectors = bio_sectors(bio);
	struct block_device *part;
	unsigned long index;
	bool blocked = false;

	if (!op_is_write(bio_op(bio)) || !sectors)
		return false;
	if (bdev_is_partition(bdev)) {
		/* Keep whole-disk access guarded even in the verified recovery. */
		if (unlikely(READ_ONCE(vermeer_skyward_verified)) &&
		    bdev_test_flag(bdev, BD_VERMEER_USERDATA))
			return false;
		if (unlikely(READ_ONCE(vermeer_recovery)) &&
		    bio_op(bio) == REQ_OP_WRITE && bdev->bd_meta_info &&
		    !strcmp(bdev->bd_meta_info->volname, "misc")) {
			/* The bootloader message shares the first UFS block. */
			if (!sector && bio->bi_iter.bi_size <= SZ_4K)
				return false;
			/* Virtual A/B merge status starts at misc system space. */
			if (READ_ONCE(vermeer_skyward_verified) &&
			    sector == (SZ_32K >> SECTOR_SHIFT) &&
			    bio->bi_iter.bi_size == SZ_4K)
				return false;
		}
		return vermeer_protected_partition(bdev);
	}

	/* Also protect the partition when I/O addresses the entire disk. */
	rcu_read_lock();
	xa_for_each_start(&bdev->bd_disk->part_tbl, index, part, 1) {
		sector_t start, size;

		if (!vermeer_protected_partition(part))
			continue;
		start = get_start_sect(part);
		size = bdev_nr_sectors(part);
		if (size && (sector < start ? start - sector < sectors :
			     sector - start < size)) {
			blocked = true;
			break;
		}
	}
	rcu_read_unlock();
	return blocked;
}

bool vermeer_block_write_denied(struct bio *bio)
{
	if (!bio_writes_vermeer_protected_partition(bio))
		return false;
	pr_warn_ratelimited("VERMEER FSTAB: blocked protected partition write via %pg\n",
			    bio->bi_bdev);
	return true;
}
