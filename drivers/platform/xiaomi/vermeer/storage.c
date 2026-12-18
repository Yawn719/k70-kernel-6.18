// SPDX-License-Identifier: GPL-2.0-only
/* Guard the physical partitions during Vermeer first-stage init. */
#include <linux/bio.h>
#include <linux/blkdev.h>
#include <linux/soc/qcom/vermeer_block.h>
#include <linux/vermeer_diag.h>

void vermeer_protect_userdata(struct block_device *bdev)
{
	if (!bdev->bd_meta_info || strcmp(bdev->bd_meta_info->volname, "userdata"))
		return;
	bdev_set_flag(bdev, BD_VERMEER_USERDATA);
	vermeer_ice_note("userdata_part(%pg); ", bdev);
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
	if (bdev_is_partition(bdev))
		return vermeer_protected_partition(bdev);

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
