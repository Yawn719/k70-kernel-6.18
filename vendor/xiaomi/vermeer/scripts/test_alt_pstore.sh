#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Source contracts for the Vermeer panic log dumper and debug defaults.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
perl - <<'PERL'
use strict;
use warnings;

sub slurp {
    my ($path) = @_;
    open my $fh, '<', $path or die "open $path: $!\n";
    local $/;
    my $data = <$fh>;
    close $fh;
    return $data;
}

sub has {
    my ($text, $needle, $label) = @_;
    die "missing $label\n" unless index($text, $needle) >= 0;
}

sub before {
    my ($a, $b, $label) = @_;
    die "$label: missing position\n" if $a < 0 || $b < 0;
    die "$label: wrong order\n" unless $a < $b;
}

my $panic = slurp('kernel/panic.c');
has($panic, '#include <linux/vermeer_alt_pstore.h>', 'panic include');
my $hook = index($panic, 'vermeer_alt_pstore_panic();');
before(index($panic, 'kgdb_panic(buf);'), $hook, 'panic hook after kgdb');
before($hook, index($panic, 'panic_other_cpus_shutdown(_crash_kexec_post_notifiers);'),
       'panic hook before stopping other CPUs');

my $header = slurp('include/linux/vermeer_alt_pstore.h');
has($header, '#ifdef CONFIG_XIAOMI_VERMEER_ALT_PSTORE', 'header guard');
has($header, 'static inline void vermeer_alt_pstore_panic(void) { }', 'header stub');

my $src = slurp('drivers/platform/xiaomi/vermeer/alt_pstore.c');
has($src, '#define VERMEER_ALT_PSTORE_BUF_SIZE', 'buffer size define');
has($src, '(256 * 1024)', '256 KiB buffer');
has($src, '#define VERMEER_ALT_PSTORE_MAX_LOGS', 'max log slots define');
die "max log slots must be 10\n"
    unless $src =~ /#define\s+VERMEER_ALT_PSTORE_MAX_LOGS\s+10\b/;
die "slot file name pattern missing\n"
    unless $src =~ /#define\s+VERMEER_ALT_PSTORE_FILE_FMT\s+"kmsg_panic_%d\.txt"/;
has($src, 'static char alt_pstore_buf[VERMEER_ALT_PSTORE_BUF_SIZE];', 'static buffer');
has($src, 'atomic_cmpxchg(&alt_pstore_dumping', 'reentrancy guard');
has($src, 'd_unlinked(file->f_path.dentry)', 'unlinked file fallback');
has($src, 'get_fs_root(init1->fs, &root)', 'PID 1 root fallback');
has($src, 'override_creds(cred)', 'saved credential override');
has($src, '"kmsg_panic_%d.txt"', 'panic log slot format');
has($src, '.dir = "/data/unencrypted"', 'data slot directory');
has($src, '.path = "/data/unencrypted/kmsg_panic_1.txt"', 'data default path');
has($src, 'if (!READ_ONCE(t->cred))', 'save mount credentials before arm');
has($src, '.path = "/metadata/kmsg_panic_1.txt"', 'metadata default path');
has($src, 'slot <= VERMEER_ALT_PSTORE_MAX_LOGS', 'slot scan bound');
has($src, 'kern_path(slot_path, 0, &path)', 'slot stat lookup');
has($src, 'vfs_getattr(&path, &st, STATX_BASIC_STATS', 'slot attr read');
has($src, 'timespec64_compare(&st.mtime, &oldest) < 0', 'oldest mtime selection');
has($src, 'if (!st.size)', 'empty placeholder reuse');
has($src, 'alt_pstore_pick_slot(t)', 'slot picker call');
has($src, 'file_update_time(file);', 'mtime refresh');

my $helper = substr($src, index($src, 'static int alt_pstore_write_target'));
$helper = substr($helper, 0, index($helper, 'void vermeer_alt_pstore_panic'));
my $dump = substr($src, index($src, 'void vermeer_alt_pstore_panic(void)'));
my $gate = index($dump, 'preempt_count() != PREEMPT_DISABLE_OFFSET');
my $rewind = index($dump, 'kmsg_dump_rewind(&iter);');
my $getbuf = index($dump, 'kmsg_dump_get_buffer(&iter, true, alt_pstore_buf');
my $save = index($dump, 'local_irq_save(flags);');
my $preempt_on = index($dump, 'preempt_enable_no_resched_notrace();');
my $irq_on = index($dump, 'local_irq_enable();');
my $write_call = index($dump, 'alt_pstore_write_target(t, alt_pstore_buf, len);');
my $irq_off = index($dump, 'local_irq_disable();');
my $preempt_off = index($dump, 'preempt_disable_notrace();');
my $restore = index($dump, 'local_irq_restore(flags);');
my $kwrite = index($helper, 'kernel_write(file, buf, len, &pos);');
my $truncate = index($helper, 'vfs_truncate(&file->f_path, len)');
my $update_time = index($helper, 'file_update_time(file);');
my $fsync = index($helper, 'vfs_fsync(file, 0)');
before($gate, $rewind, 'context gate before kmsg_dump');
before($rewind, $getbuf, 'kmsg_dump rewind before get_buffer');
before($getbuf, $save, 'buffer copy before IRQ handling');
before($save, $preempt_on, 'IRQ save before preemption restore');
before($preempt_on, $irq_on, 'preemption restore before IRQ enable');
before($irq_on, $write_call, 'IRQ enable before dump loop');
before($write_call, $irq_off, 'dump loop before IRQ disable');
before($irq_off, $preempt_off, 'IRQ disable before preemption disable');
before($preempt_off, $restore, 'preemption disable before IRQ restore');
before($kwrite, $truncate, 'write before truncate');
before($truncate, $update_time, 'truncate before mtime refresh');
before($update_time, $fsync, 'mtime refresh before fsync');


my $boot = slurp('drivers/platform/xiaomi/vermeer/boot.c');
has($boot, '"kasan="', 'ABL KASAN filter');
has($boot, '"kasan."', 'ABL KASAN mode filter');
has($boot, 'kasan_filtered', 'KASAN filter counter');
die "boot.c must not filter qcom_geni_serial.con_enabled=\n"
    if index($boot, 'qcom_geni_serial.con_enabled=') >= 0;

my $geni = slurp('drivers/tty/serial/qcom_geni_serial.c');
has($geni, 'module_param_named(con_enabled, console_enabled, bool, 0444);',
    'GENI console mute parameter');
has($geni, 'if (!console_enabled && !oops_in_progress && !panic_in_progress())',
    'GENI console mute guard preserves oops/panic');

my $mount = slurp('drivers/platform/xiaomi/vermeer/mount.c');
has($mount, '#include <linux/vermeer_alt_pstore.h>', 'mount include');
has($mount, 'vermeer_alt_pstore_mount(target);', 'mount hook call');
has($mount, '!strcmp(kernel_type, "f2fs")', 'f2fs filter');
has($mount, '(!strcmp(target, "/data") || !strcmp(target, "/metadata"))',
    'mount targets');
my $pid1_gate = index($mount, 'if (task_pid_nr(current) == 1)');
before(index($mount, 'vermeer_alt_pstore_mount(target);'), $pid1_gate,
       'alt_pstore mount outside PID 1 gate');

has(slurp('drivers/platform/xiaomi/vermeer/Kconfig'),
    "config XIAOMI_VERMEER_ALT_PSTORE\n\tbool", 'Kconfig symbol');
has(slurp('drivers/platform/xiaomi/vermeer/Makefile'),
    'obj-$(CONFIG_XIAOMI_VERMEER_ALT_PSTORE) += alt_pstore.o', 'board Makefile');

my $board = slurp('arch/arm64/configs/vermeer/board.config');
for my $option (
    'CONFIG_XIAOMI_VERMEER_ALT_PSTORE',
    'CONFIG_DEBUG_INFO',
    'CONFIG_DEBUG_INFO_DWARF5',
    'CONFIG_KALLSYMS',
    'CONFIG_KALLSYMS_ALL',
    'CONFIG_MAGIC_SYSRQ',
    'CONFIG_PSTORE',
    'CONFIG_PSTORE_RAM',
    'CONFIG_PSTORE_CONSOLE',
    'CONFIG_PSTORE_PMSG',
    'CONFIG_DEBUG_KERNEL',
    'CONFIG_FRAME_POINTER',
    'CONFIG_STACKTRACE',
    'CONFIG_SERIAL_QCOM_GENI',
    'CONFIG_SERIAL_QCOM_GENI_CONSOLE',
    'CONFIG_SERIAL_EARLYCON',
) {
    has($board, "$option=y\n", "board.config $option");
}
has($board, 'console=ttyMSM0,115200n8 earlycon', 'serial console cmdline');
die "ttynull console still selected\n" if index($board, 'console=ttynull') >= 0;

my $build_mk = slurp('build.mk');
has($build_mk, "VERMEER_DEBUG ?= 1\n", 'default debug build');
has($build_mk, "VERMEER_KASAN ?= 1\n", 'default KASAN');
has($build_mk, 'VERMEER_BOOT_LOG := $(if $(filter 1,$(split)),1,0)',
    'boot log default follows split layout');
my $build_sh = slurp('build.sh');
has($build_sh, "1|'') mode=debug; break ;;", 'menu default debug');
has($build_sh, 'VERMEER_KASAN=${VERMEER_KASAN-$kasan}', 'build.sh KASAN switch');

print "Vermeer alt_pstore and debug defaults contracts OK\n";
PERL