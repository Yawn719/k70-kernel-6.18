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
struct partition_meta_info { const char *volname; };
struct block_device { struct partition_meta_info *bd_meta_info; bool protected; };
struct bio {
        struct block_device *bi_bdev;
        struct { sector_t bi_sector; unsigned bi_size; } bi_iter;
        enum { REQ_OP_READ, REQ_OP_WRITE, REQ_OP_DISCARD } op;
};
static bool vermeer_recovery, vermeer_skyward_verified, vermeer_android_ready;
static char payload[4096];
static struct { unsigned bv_len; } segment = {4096};
#define bio_iovec(b) segment
#define bio_data(b) payload
static const void *memchr_inv(const char *s, int c, size_t n)
{
        for (size_t i = 0; i < n; i++) if (s[i] != c) return s + i;
        return NULL;
}
static struct partition_meta_info misc = { "misc" }, data = { "userdata" };
static struct block_device partition = { &misc, false }, disk;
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
/^static bool vermeer_android_recovery(/,/^}/p
/^static bool vermeer_protected_partition(/,/^}/p
/^static bool bio_writes_vermeer_protected_partition(/,/^}/p' \
    drivers/platform/xiaomi/vermeer/storage.c
cat <<'C'
int main(void)
{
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
