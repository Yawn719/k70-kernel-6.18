// SPDX-License-Identifier: GPL-2.0-only
/* Guard the physical partitions during Vermeer first-stage init. */
#include <crypto/sha2.h>
#include <linux/bio.h>
#include <linux/delay.h>
#include <linux/device-mapper.h>
#include <linux/file.h>
#include <linux/sched/signal.h>
#include <linux/task_work.h>
#include <linux/init_syscalls.h>
#include <linux/soc/qcom/vermeer.h>
#include <linux/blkdev.h>
#include <linux/initrd.h>
#include <linux/namei.h>
#include <linux/sizes.h>
#include <linux/soc/qcom/vermeer_block.h>
#include <linux/vermeer_diag.h>

static bool vermeer_recovery __ro_after_init;
static bool vermeer_android_ready __read_mostly;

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

#if IS_BUILTIN(CONFIG_BLK_DEV_DM)
struct vermeer_cow_work {
	struct callback_head work;
	dev_t dev;
};

static bool vermeer_cow_name(const char *name)
{
	const char *suffix = strstr(name, "-cow");

	return suffix && suffix != name &&
	       (!strcmp(suffix, "-cow-img") || !strcmp(suffix, "-cow"));
}

static bool vermeer_cow_ready(const char *node, dev_t dev)
{
	struct path path;
	struct inode *inode;
	bool ready;

	if (kern_path(node, LOOKUP_NO_SYMLINKS, &path))
		return false;
	inode = d_inode(path.dentry);
	ready = S_ISBLK(inode->i_mode) && inode->i_rdev == dev;
	path_put(&path);
	return ready;
}

/*
 * do_resume() emits KOBJ_CHANGE after dm_resume(). Wait on the way back
 * to userspace so ueventd can query DM without contending with the ioctl.
 * Keep only the device number, never a pointer to the mapping or its table.
 */
static void vermeer_wait_cow(struct callback_head *work)
{
	struct vermeer_cow_work *cow = container_of(work, struct vermeer_cow_work, work);
	unsigned long deadline = jiffies + msecs_to_jiffies(1000);
	char node[sizeof("/dev/block/dm-") + 10];

	snprintf(node, sizeof(node), "/dev/block/dm-%u", MINOR(cow->dev));
	while (!(current->flags & PF_EXITING) && !fatal_signal_pending(current)) {
		if (vermeer_cow_ready(node, cow->dev))
			break;
		if (time_after_eq(jiffies, deadline)) {
			pr_warn_ratelimited("Vermeer: timed out waiting for %s\n", node);
			break;
		}
		usleep_range(1000, 2000);
	}
	kfree(cow);
}

void vermeer_dm_resumed(struct mapped_device *md)
{
	struct vermeer_cow_work *cow;
	char name[DM_NAME_LEN];

	if (!READ_ONCE(vermeer_skyward_verified) || !current->mm ||
	    dm_copy_name_and_uuid(md, name, NULL) || !vermeer_cow_name(name))
		return;

	cow = kmalloc(sizeof(*cow), GFP_KERNEL);
	if (!cow)
		return;
	cow->dev = disk_devt(dm_disk(md));
	init_task_work(&cow->work, vermeer_wait_cow);
	if (task_work_add(current, &cow->work, TWA_RESUME))
		kfree(cow);
}
#endif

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

bool vermeer_in_recovery(void)
{
	return READ_ONCE(vermeer_recovery);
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

static int vermeer_is_partition_named(struct device *dev, const void *name)
{
	struct block_device *bdev = dev_to_bdev(dev);

	return bdev_is_partition(bdev) && bdev->bd_meta_info &&
	       !strcmp(bdev->bd_meta_info->volname, name);
}

#define VERMEER_VAB_SECTOR (SZ_32K >> SECTOR_SHIFT)

static dev_t vermeer_misc_dev;
static const u8 *vermeer_misc_block;

/*
 * PID 1 runs this after vendor fstab verification, outside mount locks.
 * Other misc records share the UFS block. Read them once from the device,
 * not from a potentially dirty page cache or inside submit_bio().
 */
static int vermeer_prepare_misc(void)
{
	struct file *file __free(fput) = NULL;
	u8 *block __free(kfree) = NULL;
	struct device *dev;
	dev_t devt;
	int ret;

	if (READ_ONCE(vermeer_misc_block))
		return 0;
	dev = class_find_device(&block_class, NULL, "misc", vermeer_is_partition_named);
	if (!dev)
		return -ENODEV;
	devt = dev_to_bdev(dev)->bd_dev;
	put_device(dev);

	file = bdev_file_open_by_dev(devt, BLK_OPEN_READ, NULL, NULL);
	if (IS_ERR(file))
		return PTR_ERR(file);
	block = kmalloc(SZ_4K, GFP_KERNEL);
	if (!block)
		return -ENOMEM;
	ret = bdev_rw_virt(file_bdev(file), VERMEER_VAB_SECTOR, block, SZ_4K, REQ_OP_READ);
	if (ret)
		return ret;

	/* Single writer, immutable for the rest of this boot. */
	vermeer_misc_dev = devt;
	smp_store_release(&vermeer_misc_block, no_free_ptr(block));
	return 0;
}

void vermeer_enable_writable_userdata(void)
{
	struct device *dev;

	dev = class_find_device(&block_class, NULL, "userdata", vermeer_is_partition_named);
	if (!dev) {
		vermeer_ice_note("userdata_unlock(rc=%d); ", -ENODEV);
		return;
	}
	bdev_clear_flag(dev_to_bdev(dev), BD_VERMEER_USERDATA);
	if (!READ_ONCE(vermeer_recovery)) {
		int ret = vermeer_prepare_misc();

		if (ret)
			pr_warn("Vermeer: misc read failed (%d), keeping merge status protected\n", ret);
		WRITE_ONCE(vermeer_android_ready, true);
	}
	put_device(dev);
	pr_info("VERMEER FSTAB: userdata writable after fstab verification\n");
	vermeer_ice_note("userdata_unlock(rc=0); ");
}

static bool vermeer_protected_partition(struct block_device *bdev)
{
	const struct partition_meta_info *info = bdev->bd_meta_info;

	/* Keep whole-disk aliases and unrelated misc writes protected. */
	return bdev_test_flag(bdev, BD_VERMEER_USERDATA) ||
	       (info && !strcmp(info->volname, "misc"));
}

/* Android's recovery field is 768 bytes including the terminating NUL. */
static bool vermeer_recovery_args(const char *args)
{
	static const char header[] = "recovery\n";
	static const char * const flags[] = {
		"--wipe_data", "--format_data", "--prompt_and_wipe_data",
		"--shutdown_after", "--keep_memtag_mode", "--reason=", "--locale=",
	};
	unsigned int seen = 0;
	bool wipe = false;
	const char *end = memchr(args, '\0', 768);

	if (!end)
		return false;
	if (args == end)
		return true;
	if (strncmp(args, header, sizeof(header) - 1))
		return false;
	args += sizeof(header) - 1;
	while (args < end) {
		const char *nl = memchr(args, '\n', end - args);
		unsigned int i;

		if (!nl || memchr(args, '\r', nl - args))
			return false;
		for (i = 0; i < ARRAY_SIZE(flags); i++) {
			size_t len = strlen(flags[i]);

			if (strncmp(args, flags[i], len))
				continue;
			if (flags[i][len - 1] == '=' ? nl <= args + len : nl != args + len)
				return false;
			break;
		}
		if (i == ARRAY_SIZE(flags) || (seen & BIT(i)))
			return false;
		if (i < 3) {
			if (wipe)
				return false;
			wipe = true;
		}
		seen |= BIT(i);
		args = nl + 1;
	}
	/* Never accept metadata alone or combine a prompt with an unconditional wipe. */
	return !seen || wipe;
}

/* Buffered Android BCB writes reach UFS as a single 4 KiB logical block. */
static bool vermeer_android_recovery(struct bio *bio)
{
	static const char command[] = "boot-recovery";
	const char *data, *end;

	if (!READ_ONCE(vermeer_android_ready) || bio->bi_iter.bi_size != SZ_4K ||
	    bio_iovec(bio).bv_len != SZ_4K)
		return false;
	data = bio_data(bio);
	if (!data || memcmp(data, command, sizeof(command)) ||
	    memchr_inv(data + sizeof(command), 0, 64 - sizeof(command)) ||
	    !vermeer_recovery_args(data + 64))
		return false;
	/* Keep stage, reserved bytes and the A/B tail protected. */
	end = data + 64 + strlen(data + 64);
	return !memchr_inv(end, 0, data + SZ_4K - end);
}

/* Android misc_virtual_ab_message v2, packed little-endian header. */
static bool vermeer_android_merge(struct bio *bio)
{
	static const u8 header[] = { 2, 0xb0, 0x0a, 0x74, 0x56 };
	const u8 *saved = smp_load_acquire(&vermeer_misc_block);
	const u8 *data;

	if (!saved || !READ_ONCE(vermeer_android_ready) ||
	    bio->bi_bdev->bd_dev != vermeer_misc_dev || bio_iovec(bio).bv_len != SZ_4K)
		return false;
	data = bio_data(bio);
	if (!data || memcmp(data, header, sizeof(header)))
		return false;
	/* IBootControl 1.1 MergeStatus NONE..CANCELLED and source slot A/B. */
	if (data[5] > 4 || data[6] > 1)
		return false;
	/* Preserve all reserved bytes and adjacent system-space records. */
	return !memcmp(data + 7, saved + 7, SZ_4K - 7);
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
		if (unlikely(!sector || sector == VERMEER_VAB_SECTOR) &&
		    bio_op(bio) == REQ_OP_WRITE && bdev->bd_meta_info &&
		    !strcmp(bdev->bd_meta_info->volname, "misc")) {
			/* The bootloader message shares the first UFS block. */
			if (!sector && bio->bi_iter.bi_size <= SZ_4K)
				return !READ_ONCE(vermeer_recovery) &&
				       !vermeer_android_recovery(bio);
			/* Virtual A/B merge status starts at misc system space. */
			if (sector == VERMEER_VAB_SECTOR && bio->bi_iter.bi_size == SZ_4K) {
				if (READ_ONCE(vermeer_recovery))
					return !READ_ONCE(vermeer_skyward_verified);
				return !vermeer_android_merge(bio);
			}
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
