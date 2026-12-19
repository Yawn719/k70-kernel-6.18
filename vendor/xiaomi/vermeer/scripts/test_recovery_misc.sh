#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the block filter with synthetic bios, never a real disk.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
bin=$(mktemp)
trap 'rm -f -- "$bin"' EXIT
{
cat <<'C'
#include <assert.h>
#include <stdbool.h>
#include <string.h>
typedef unsigned long sector_t;
typedef unsigned char u8;
static unsigned vermeer_misc_dev = 11;
static const u8 *vermeer_misc_block;
#define smp_load_acquire(p) (*(p))
struct partition_meta_info { const char *volname; };
struct block_device { struct partition_meta_info *bd_meta_info; bool protected; unsigned bd_dev; };
struct bio {
        struct block_device *bi_bdev;
        struct { sector_t bi_sector; unsigned bi_size; } bi_iter;
        enum { REQ_OP_READ, REQ_OP_WRITE, REQ_OP_DISCARD } op;
};
static bool vermeer_recovery, vermeer_skyward_verified, vermeer_android_ready;
static char payload[4096];
static struct { unsigned bv_len; } segment = {4096};
#define bio_iovec(b) segment
#define bio_data(b) ((void *)payload)
static const void *memchr_inv(const char *s, int c, size_t n)
{
        for (size_t i = 0; i < n; i++) if (s[i] != c) return s + i;
        return NULL;
}
static struct partition_meta_info misc = { "misc" }, data = { "userdata" };
static struct block_device partition = { &misc, false, 11 }, disk;
#define READ_ONCE(x) (x)
#define unlikely(x) (x)
#define BIT(n) (1U << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))
#define SZ_4K 4096
#define SZ_32K 32768
#define SECTOR_SHIFT 9
#define bdev_test_flag(b, flag) ((b)->protected)
#define bdev_is_partition(b) ((b) != &disk)
#define bio_sectors(b) ((b)->bi_iter.bi_size >> 9)
#define bio_op(b) ((b)->op)
#define op_is_write(op) ((op) != REQ_OP_READ)
#define rcu_read_lock()
#define rcu_read_unlock()
#define xa_for_each_start(tbl, i, p, start) for ((p) = &partition, (i) = (start); (i) == 1; (i)++)
#define get_start_sect(p) 128
#define bdev_nr_sectors(p) 8192
#define MINORBITS 4
static int next, error;
#define idr_preload(gfp) ((void)0)
#define idr_preload_end() ((void)0)
#define spin_lock(lock) ((void)0)
#define spin_unlock(lock) ((void)0)
#define idr_alloc(idr, ptr, start, end, gfp) (error ? error : (start))
#define idr_alloc_cyclic(idr, ptr, start, end, gfp) (error ? error : next++ % (end))
C
sed -n '/^bool vermeer_cycle_dm_minors(/,/^}/p' drivers/platform/xiaomi/vermeer/storage.c
sed -n '/^static int next_free_minor(/,/^}/p' drivers/md/dm.c
sed -n '/^static bool vermeer_recovery_args(/,/^}/p
/^#define VERMEER_VAB_SECTOR/p
/^static bool vermeer_android_recovery(/,/^}/p
/^static bool vermeer_android_merge(/,/^}/p
/^static bool vermeer_protected_partition(/,/^}/p
/^static bool bio_writes_vermeer_protected_partition(/,/^}/p' \
    drivers/platform/xiaomi/vermeer/storage.c
cat <<'C'
static void test_android_merge(void)
{
        struct bio b = { &partition, { 64, 4096 }, REQ_OP_WRITE };
        /* Other Android records in the same block need not be zero. */
        const u8 saved[4096] = { 2, 0xb0, 0x0a, 0x74, 0x56, 0, 1,
                                 [128] = 1, [192] = 1, [4095] = 0x55 };
        memcpy(payload, saved, sizeof(saved));
        vermeer_android_ready = true;
        assert(bio_writes_vermeer_protected_partition(&b));
        vermeer_misc_block = saved;
        vermeer_android_ready = false;
        assert(bio_writes_vermeer_protected_partition(&b));
        vermeer_android_ready = true;
        vermeer_recovery = true;
        assert(bio_writes_vermeer_protected_partition(&b));
        vermeer_recovery = false;
        for (int status = 0; status <= 4; status++) {
                for (int slot = 0; slot <= 1; slot++) {
                        payload[5] = status;
                        payload[6] = slot;
                        assert(!bio_writes_vermeer_protected_partition(&b));
                }
        }
        payload[5] = 5;
        assert(bio_writes_vermeer_protected_partition(&b));
        payload[5] = 0;
        payload[6] = 2;
        assert(bio_writes_vermeer_protected_partition(&b));
        payload[6] = 1;
        for (int i = 0; i < 4096; i++) {
                if (i == 5 || i == 6) continue;
                payload[i] ^= 1;
                assert(bio_writes_vermeer_protected_partition(&b));
                payload[i] ^= 1;
        }
        partition.bd_dev++;
        assert(bio_writes_vermeer_protected_partition(&b));
        partition.bd_dev--;
        segment.bv_len = 2048;
        assert(bio_writes_vermeer_protected_partition(&b));
        segment.bv_len = 4096;
        b.bi_iter.bi_size = 512;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_iter.bi_size = 8192;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_iter.bi_size = 4096;
        b.op = REQ_OP_DISCARD;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.op = REQ_OP_WRITE;
        for (int sector = 0; sector < 80; sector++) {
                b.bi_iter.bi_sector = sector;
                assert(bio_writes_vermeer_protected_partition(&b) == (sector != 64));
        }
        b.bi_bdev = &disk;
        b.bi_iter.bi_sector = 128 + 64;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_bdev = &partition;
        b.bi_iter.bi_sector = 64;
        partition.bd_meta_info = &data;
        partition.protected = true;
        assert(bio_writes_vermeer_protected_partition(&b));
        partition.bd_meta_info = &misc;
        partition.protected = false;
        vermeer_android_ready = false;
        vermeer_misc_block = NULL;
        memset(payload, 0, sizeof(payload));
}

int main(void)
{
        test_android_merge();
        int minor;
        assert(!next_free_minor(&minor) && minor == 0);
        assert(!next_free_minor(&minor) && minor == 0);
        vermeer_skyward_verified = true;
        assert(!next_free_minor(&minor) && minor == 0);
        assert(!next_free_minor(&minor) && minor == 1);
        error = -12;
        assert(next_free_minor(&minor) == error && minor == 1);
        vermeer_skyward_verified = false;
        struct bio b = { &partition, { 0, 4096 }, REQ_OP_WRITE };
        assert(bio_writes_vermeer_protected_partition(&b));
        strcpy(payload, "boot-recovery");
        assert(bio_writes_vermeer_protected_partition(&b));
        vermeer_android_ready = true;
        assert(!bio_writes_vermeer_protected_partition(&b));
        strcpy(payload + 64, "recovery\n");
        assert(!bio_writes_vermeer_protected_partition(&b));
        const char *allowed[] = {
                "recovery\n--wipe_data\n",
                "recovery\n--shutdown_after\n--wipe_data\n--reason=Factory reset\n--locale=zh-CN\n",
                "recovery\n--format_data\n--reason=factroy_reset(1217)\n",
                "recovery\n--prompt_and_wipe_data\n--keep_memtag_mode\n",
        };
        const char *denied[] = {
                "recovery\n--wipe_data_extra\n", "recovery\n--reason=--wipe_data\n",
                "recovery\n--wipe_data\n--update_package=/data/ota.zip\n",
                "recovery\n--wipe_data\n--wipe_data\n", "recovery\n--wipe_data",
                "recovery\n--wipe_data\n--reason=x\r--wipe_ab\n",
                "recovery\n--prompt_and_wipe_data\n--wipe_data\n",
        };
        for (unsigned i = 0; i < ARRAY_SIZE(allowed); i++) {
                memset(payload + 64, 0, sizeof(payload) - 64);
                strcpy(payload + 64, allowed[i]);
                assert(!bio_writes_vermeer_protected_partition(&b));
                vermeer_android_ready = false;
                assert(bio_writes_vermeer_protected_partition(&b));
                vermeer_android_ready = true;
                vermeer_recovery = true;
                assert(!bio_writes_vermeer_protected_partition(&b));
                vermeer_recovery = false;
        }
        for (unsigned i = 0; i < ARRAY_SIZE(denied); i++) {
                memset(payload + 64, 0, sizeof(payload) - 64);
                strcpy(payload + 64, denied[i]);
                assert(bio_writes_vermeer_protected_partition(&b));
        }
        memset(payload + 64, 'x', 768);
        assert(bio_writes_vermeer_protected_partition(&b));
        memset(payload + 64, 0, sizeof(payload) - 64);
        for (int i = 13; i < 4096; i++) {
                payload[i] = 1;
                assert(bio_writes_vermeer_protected_partition(&b));
                payload[i] = 0;
        }
        segment.bv_len = 2048;
        assert(bio_writes_vermeer_protected_partition(&b));
        segment.bv_len = 4096;
        b.bi_iter.bi_size = 2048;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_iter.bi_size = 4096;
        b.bi_iter.bi_sector = 64;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_iter.bi_sector = 0;
        b.op = REQ_OP_DISCARD;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.op = REQ_OP_WRITE;
        memset(payload, 0, sizeof(payload));
        assert(bio_writes_vermeer_protected_partition(&b));
        vermeer_android_ready = false;
        vermeer_recovery = true;
        assert(!bio_writes_vermeer_protected_partition(&b));
        b.op = REQ_OP_DISCARD;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.op = REQ_OP_WRITE;
        b.bi_iter.bi_size = 8192;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_iter.bi_size = 4096;
        b.bi_iter.bi_sector = 8;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_iter.bi_sector = 64;
        assert(bio_writes_vermeer_protected_partition(&b));
        vermeer_skyward_verified = true;
        assert(!bio_writes_vermeer_protected_partition(&b));
        b.bi_iter.bi_size = 8192;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_iter.bi_size = 512;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_iter.bi_size = 4096;
        b.bi_iter.bi_sector = 56;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_iter.bi_sector = 72;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_iter.bi_sector = 64;
        b.op = REQ_OP_DISCARD;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.op = REQ_OP_WRITE;
        b.bi_bdev = &disk;
        b.bi_iter.bi_sector = 128 + 64;
        assert(bio_writes_vermeer_protected_partition(&b));
        vermeer_skyward_verified = false;

        b.bi_iter.bi_sector = 128;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_bdev = &partition;
        b.bi_iter.bi_sector = 0;
        partition.bd_meta_info = &data;
        partition.protected = true;
        assert(bio_writes_vermeer_protected_partition(&b));
        vermeer_skyward_verified = true;
        assert(!bio_writes_vermeer_protected_partition(&b));
        b.op = REQ_OP_DISCARD;
        assert(!bio_writes_vermeer_protected_partition(&b));
        b.bi_bdev = &disk;
        b.bi_iter.bi_sector = 128;
        assert(bio_writes_vermeer_protected_partition(&b));
        b.bi_bdev = &partition;
        partition.bd_meta_info = &misc;
        partition.protected = false;
        assert(bio_writes_vermeer_protected_partition(&b));
        partition.bd_meta_info = &data;
        vermeer_skyward_verified = false;
        vermeer_recovery = false;
        b.op = REQ_OP_WRITE;
        partition.protected = true;
        assert(bio_writes_vermeer_protected_partition(&b));
        partition.protected = false;
        assert(!bio_writes_vermeer_protected_partition(&b));
}
C
} | "${HOSTCC:-cc}" -Wall -Wextra -Werror -std=gnu11 -x c - -o "$bin"
"$bin"
echo 'Recovery misc protection tests passed'
# Exercise the board's actual return-to-userspace callback with a fake clock.
{
cat <<'C'
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <sys/types.h>
struct callback_head { void (*fn)(struct callback_head *); };
struct mapped_device { const char *name; dev_t dev; };
struct inode { mode_t i_mode; dev_t i_rdev; };
struct path { struct inode *dentry; };
static struct inode node;
static struct { int flags, mm; } task = {0, 1};
static struct callback_head *queued;
static bool vermeer_skyward_verified, interrupted;
static unsigned long jiffies;
static int warnings, puts_count, attempts;
#define current (&task)
#define DM_NAME_LEN 128
#define PF_EXITING 1
#define READ_ONCE(x) (x)
#define MINOR(d) ((unsigned)(d) & 255)
#define LOOKUP_NO_SYMLINKS 1
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
#define msecs_to_jiffies(ms) (ms)
#define time_after_eq(a,b) ((a) >= (b))
#define fatal_signal_pending(t) interrupted
#define pr_warn_ratelimited(...) warnings++
#define usleep_range(a,b) (jiffies++)
#define kmalloc(n,flags) malloc(n)
#define kfree free
#define init_task_work(w,func) ((w)->fn = (func))
#define task_work_add(t,w,mode) (queued = (w), 0)
#define dm_copy_name_and_uuid(md,namebuf,uuid) (strcpy(namebuf,(md)->name),0)
#define disk_devt(d) ((d)->dev)
#define dm_disk(md) (md)
#define d_inode(d) (d)
#define path_put(p) puts_count++
static int kern_path(const char *s, int flags, struct path *p)
{
        assert(!strcmp(s, "/dev/block/dm-12") && flags == LOOKUP_NO_SYMLINKS);
        attempts++;
        if (!jiffies) return -1;
        p->dentry = &node;
        node.i_mode = jiffies == 1 ? S_IFREG : S_IFBLK;
        node.i_rdev = jiffies == 2 ? 11 : 12;
        return 0;
}
C
sed -n '/^struct vermeer_cow_work {/,/^#endif/{ /^#endif/!p; }' drivers/platform/xiaomi/vermeer/storage.c
cat <<'C'
int main(void)
{
        struct mapped_device md = { "product_a-cow-img", 12 };
        vermeer_dm_resumed(&md);
        assert(!queued);
        vermeer_skyward_verified = true;
        assert(!vermeer_cow_name("userdata") && !vermeer_cow_name("system_a-cow-other"));
        assert(vermeer_cow_name("odm_a-cow"));
        vermeer_dm_resumed(&md);
        assert(queued && !attempts);
        md.dev = 13;
        queued->fn(queued);
        assert(attempts == 4 && puts_count == 3 && !warnings);
        md.dev = 268; /* same minor, different major */
        vermeer_dm_resumed(&md);
        queued->fn(queued);
        assert(jiffies == 1003 && warnings == 1);
        interrupted = true;
        vermeer_dm_resumed(&md);
        queued->fn(queued);
        assert(jiffies == 1003 && warnings == 1);
}
C
} | "${HOSTCC:-cc}" -Wall -Wextra -Werror -std=gnu11 -x c - -o "$bin"
"$bin"
echo 'Skyward COW node tests passed'
