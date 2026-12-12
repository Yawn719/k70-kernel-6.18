// SPDX-License-Identifier: GPL-2.0-only
/*
 *  linux/init/main.c
 *
 *  Copyright (C) 1991, 1992  Linus Torvalds
 *
 *  GK 2/5/95  -  Changed to support mounting root fs via NFS
 *  Added initrd & change_root: Werner Almesberger & Hans Lermen, Feb '96
 *  Moan early if gcc is old, avoiding bogus kernels - Paul Gortmaker, May '96
 *  Simplified starting of init:  Michael A. Griffith <grif@acm.org>
 */

#define DEBUG		/* Enable initcall_debug */

#include <linux/types.h>
#include <linux/export.h>
#include <linux/extable.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/binfmts.h>
#include <linux/kernel.h>
#include <linux/syscalls.h>
#include <linux/stackprotector.h>
#include <linux/string.h>
#include <linux/ctype.h>
#include <linux/kmsg_dump.h>
#include <linux/delay.h>
#include <linux/ioport.h>
#include <linux/init.h>
#include <linux/initrd.h>
#include <linux/memblock.h>
#include <linux/acpi.h>
#include <linux/bootconfig.h>
#include <linux/console.h>
#include <linux/nmi.h>
#include <linux/percpu.h>
#include <linux/kmod.h>
#include <linux/kprobes.h>
#include <linux/kmsan.h>
#include <linux/vmalloc.h>
#include <linux/kernel_stat.h>
#include <linux/start_kernel.h>
#include <linux/security.h>
#include <linux/smp.h>
#include <linux/profile.h>
#include <linux/kfence.h>
#include <linux/rcupdate.h>
#include <linux/srcu.h>
#include <linux/moduleparam.h>
#include <linux/kallsyms.h>
#include <linux/buildid.h>
#include <linux/writeback.h>
#include <linux/cpu.h>
#include <linux/cpuset.h>
#include <linux/memcontrol.h>
#include <linux/cgroup.h>
#include <linux/tick.h>
#include <linux/sched/isolation.h>
#include <linux/interrupt.h>
#include <linux/taskstats_kern.h>
#include <linux/delayacct.h>
#include <linux/unistd.h>
#include <linux/utsname.h>
#include <linux/rmap.h>
#include <linux/mempolicy.h>
#include <linux/key.h>
#include <linux/debug_locks.h>
#include <linux/debugobjects.h>
#include <linux/lockdep.h>
#include <linux/kmemleak.h>
#include <linux/padata.h>
#include <linux/pid_namespace.h>
#include <linux/device/driver.h>
#include <linux/kthread.h>
#include <linux/sched.h>
#include <linux/vermeer_diag.h>
#include <linux/fs_struct.h>
#include <linux/dcache.h>
#include <linux/file.h>
#include <linux/namei.h>
#include <linux/pid.h>
#include <linux/workqueue.h>
#include <linux/fs.h>
#include <linux/reboot.h>
#include <linux/kdev_t.h>
#include <linux/sched/init.h>
#include <linux/signal.h>
#include <linux/idr.h>
#include <linux/kgdb.h>
#include <linux/ftrace.h>
#include <linux/async.h>
#include <linux/shmem_fs.h>
#include <linux/slab.h>
#include <linux/perf_event.h>
#include <linux/ptrace.h>
#include <linux/pti.h>
#include <linux/blkdev.h>
#include <linux/bio.h>
#include <linux/sched/clock.h>
#include <linux/sched/task.h>
#include <linux/sched/task_stack.h>
#include <linux/context_tracking.h>
#include <linux/random.h>
#include <linux/moduleloader.h>
#include <linux/list.h>
#include <linux/integrity.h>
#include <linux/proc_ns.h>
#include <linux/io.h>
#include <linux/cache.h>
#include <linux/rodata_test.h>
#include <linux/jump_label.h>
#include <linux/kcsan.h>
#include <linux/init_syscalls.h>
#include <linux/stackdepot.h>
#include <linux/randomize_kstack.h>
#include <linux/pidfs.h>
#include <linux/ptdump.h>
#include <linux/time_namespace.h>
#include <net/net_namespace.h>

#include <asm/io.h>
#include <asm/setup.h>
#include <asm/sections.h>
#include <asm/cacheflush.h>

#define CREATE_TRACE_POINTS
#include <trace/events/initcall.h>

#include <kunit/test.h>

static int kernel_init(void *);

/*
 * Debug helper: via this flag we know that we are in 'early bootup code'
 * where only the boot processor is running with IRQ disabled.  This means
 * two things - IRQ must not be enabled before the flag is cleared and some
 * operations which are not allowed with IRQ disabled are allowed while the
 * flag is set.
 */
bool early_boot_irqs_disabled __read_mostly;

enum system_states system_state __read_mostly;
EXPORT_SYMBOL(system_state);

/*
 * Boot command-line arguments
 */
#define MAX_INIT_ARGS CONFIG_INIT_ENV_ARG_LIMIT
#define MAX_INIT_ENVS CONFIG_INIT_ENV_ARG_LIMIT

/* Default late time init is NULL. archs can override this later. */
void (*__initdata late_time_init)(void);

/* Untouched command line saved by arch-specific code. */
char __initdata boot_command_line[COMMAND_LINE_SIZE];
/* Untouched saved command line (eg. for /proc) */
char *saved_command_line __ro_after_init;
unsigned int saved_command_line_len __ro_after_init;
/* Command line for parameter parsing */
static char *static_command_line;
/* Untouched extra command line */
static char *extra_command_line;
/* Extra init arguments */
static char *extra_init_args;

#ifdef CONFIG_BOOT_CONFIG
/* Is bootconfig on command line? */
static bool bootconfig_found;
static size_t initargs_offs;
#else
# define bootconfig_found false
# define initargs_offs 0
#endif

static char *execute_command;
static char *ramdisk_execute_command = "/init";

/*
 * Used to generate warnings if static_key manipulation functions are used
 * before jump_label_init is called.
 */
bool static_key_initialized __read_mostly;
EXPORT_SYMBOL_GPL(static_key_initialized);

/*
 * If set, this is an indication to the drivers that reset the underlying
 * device before going ahead with the initialization otherwise driver might
 * rely on the BIOS and skip the reset operation.
 *
 * This is useful if kernel is booting in an unreliable environment.
 * For ex. kdump situation where previous kernel has crashed, BIOS has been
 * skipped and devices will be in unknown state.
 */
unsigned int reset_devices;
EXPORT_SYMBOL(reset_devices);

static int __init set_reset_devices(char *str)
{
	reset_devices = 1;
	return 1;
}

__setup("reset_devices", set_reset_devices);

static const char *argv_init[MAX_INIT_ARGS+2] = { "init", NULL, };
const char *envp_init[MAX_INIT_ENVS+2] = { "HOME=/", "TERM=linux", NULL, };
static const char *panic_later, *panic_param;

static bool __init obsolete_checksetup(char *line)
{
	const struct obs_kernel_param *p;
	bool had_early_param = false;

	p = __setup_start;
	do {
		int n = strlen(p->str);
		if (parameqn(line, p->str, n)) {
			if (p->early) {
				/* Already done in parse_early_param?
				 * (Needs exact match on param part).
				 * Keep iterating, as we can have early
				 * params and __setups of same names 8( */
				if (line[n] == '\0' || line[n] == '=')
					had_early_param = true;
			} else if (!p->setup_func) {
				pr_warn("Parameter %s is obsolete, ignored\n",
					p->str);
				return true;
			} else if (p->setup_func(line + n))
				return true;
		}
		p++;
	} while (p < __setup_end);

	return had_early_param;
}

/*
 * This should be approx 2 Bo*oMips to start (note initial shift), and will
 * still work even if initially too large, it will just take slightly longer
 */
unsigned long loops_per_jiffy = (1<<12);
EXPORT_SYMBOL(loops_per_jiffy);

static int __init debug_kernel(char *str)
{
	console_loglevel = CONSOLE_LOGLEVEL_DEBUG;
	return 0;
}

static int __init quiet_kernel(char *str)
{
	console_loglevel = CONSOLE_LOGLEVEL_QUIET;
	return 0;
}

early_param("debug", debug_kernel);
early_param("quiet", quiet_kernel);

static int __init loglevel(char *str)
{
	int newlevel;

	/*
	 * Only update loglevel value when a correct setting was passed,
	 * to prevent blind crashes (when loglevel being set to 0) that
	 * are quite hard to debug
	 */
	if (get_option(&str, &newlevel)) {
		console_loglevel = newlevel;
		return 0;
	}

	return -EINVAL;
}

early_param("loglevel", loglevel);

#ifdef CONFIG_BLK_DEV_INITRD
static void * __init get_boot_config_from_initrd(size_t *_size)
{
	u32 size, csum;
	char *data;
	u32 *hdr;
	int i;

	if (!initrd_end)
		return NULL;

	data = (char *)initrd_end - BOOTCONFIG_MAGIC_LEN;
	/*
	 * Since Grub may align the size of initrd to 4, we must
	 * check the preceding 3 bytes as well.
	 */
	for (i = 0; i < 4; i++) {
		if (!memcmp(data, BOOTCONFIG_MAGIC, BOOTCONFIG_MAGIC_LEN))
			goto found;
		data--;
	}
	return NULL;

found:
	hdr = (u32 *)(data - 8);
	size = le32_to_cpu(hdr[0]);
	csum = le32_to_cpu(hdr[1]);

	data = ((void *)hdr) - size;
	if ((unsigned long)data < initrd_start) {
		pr_err("bootconfig size %d is greater than initrd size %ld\n",
			size, initrd_end - initrd_start);
		return NULL;
	}

	if (xbc_calc_checksum(data, size) != csum) {
		pr_err("bootconfig checksum failed\n");
		return NULL;
	}

	/* Remove bootconfig from initramfs/initrd */
	initrd_end = (unsigned long)data;
	if (_size)
		*_size = size;

	return data;
}
#else
static void * __init get_boot_config_from_initrd(size_t *_size)
{
	return NULL;
}
#endif

#ifdef CONFIG_BOOT_CONFIG

static char xbc_namebuf[XBC_KEYLEN_MAX] __initdata;

#define rest(dst, end) ((end) > (dst) ? (end) - (dst) : 0)

static int __init xbc_snprint_cmdline(char *buf, size_t size,
				      struct xbc_node *root)
{
	struct xbc_node *knode, *vnode;
	char *end = buf + size;
	const char *val, *q;
	int ret;

	xbc_node_for_each_key_value(root, knode, val) {
		ret = xbc_node_compose_key_after(root, knode,
					xbc_namebuf, XBC_KEYLEN_MAX);
		if (ret < 0)
			return ret;

		vnode = xbc_node_get_child(knode);
		if (!vnode) {
			ret = snprintf(buf, rest(buf, end), "%s ", xbc_namebuf);
			if (ret < 0)
				return ret;
			buf += ret;
			continue;
		}
		xbc_array_for_each_value(vnode, val) {
			/*
			 * For prettier and more readable /proc/cmdline, only
			 * quote the value when necessary, i.e. when it contains
			 * whitespace.
			 */
			q = strpbrk(val, " \t\r\n") ? "\"" : "";
			ret = snprintf(buf, rest(buf, end), "%s=%s%s%s ",
				       xbc_namebuf, q, val, q);
			if (ret < 0)
				return ret;
			buf += ret;
		}
	}

	return buf - (end - size);
}
#undef rest

/* Make an extra command line under given key word */
static char * __init xbc_make_cmdline(const char *key)
{
	struct xbc_node *root;
	char *new_cmdline;
	int ret, len = 0;

	root = xbc_find_node(key);
	if (!root)
		return NULL;

	/* Count required buffer size */
	len = xbc_snprint_cmdline(NULL, 0, root);
	if (len <= 0)
		return NULL;

	new_cmdline = memblock_alloc(len + 1, SMP_CACHE_BYTES);
	if (!new_cmdline) {
		pr_err("Failed to allocate memory for extra kernel cmdline.\n");
		return NULL;
	}

	ret = xbc_snprint_cmdline(new_cmdline, len + 1, root);
	if (ret < 0 || ret > len) {
		pr_err("Failed to print extra kernel cmdline.\n");
		memblock_free(new_cmdline, len + 1);
		return NULL;
	}

	return new_cmdline;
}

static int __init bootconfig_params(char *param, char *val,
				    const char *unused, void *arg)
{
	if (strcmp(param, "bootconfig") == 0) {
		bootconfig_found = true;
	}
	return 0;
}

static int __init warn_bootconfig(char *str)
{
	/* The 'bootconfig' has been handled by bootconfig_params(). */
	return 0;
}

static void __init setup_boot_config(void)
{
	static char tmp_cmdline[COMMAND_LINE_SIZE] __initdata;
	const char *msg, *data;
	int pos, ret;
	size_t size;
	char *err;

	/* Cut out the bootconfig data even if we have no bootconfig option */
	data = get_boot_config_from_initrd(&size);
	/* If there is no bootconfig in initrd, try embedded one. */
	if (!data)
		data = xbc_get_embedded_bootconfig(&size);

	strscpy(tmp_cmdline, boot_command_line, COMMAND_LINE_SIZE);
	err = parse_args("bootconfig", tmp_cmdline, NULL, 0, 0, 0, NULL,
			 bootconfig_params);

	if (IS_ERR(err) || !(bootconfig_found || IS_ENABLED(CONFIG_BOOT_CONFIG_FORCE)))
		return;

	/* parse_args() stops at the next param of '--' and returns an address */
	if (err)
		initargs_offs = err - tmp_cmdline;

	if (!data) {
		/* If user intended to use bootconfig, show an error level message */
		if (bootconfig_found)
			pr_err("'bootconfig' found on command line, but no bootconfig found\n");
		else
			pr_info("No bootconfig data provided, so skipping bootconfig");
		return;
	}

	if (size >= XBC_DATA_MAX) {
		pr_err("bootconfig size %ld greater than max size %d\n",
			(long)size, XBC_DATA_MAX);
		return;
	}

	ret = xbc_init(data, size, &msg, &pos);
	if (ret < 0) {
		if (pos < 0)
			pr_err("Failed to init bootconfig: %s.\n", msg);
		else
			pr_err("Failed to parse bootconfig: %s at %d.\n",
				msg, pos);
	} else {
		xbc_get_info(&ret, NULL);
		pr_info("Load bootconfig: %ld bytes %d nodes\n", (long)size, ret);
		/* keys starting with "kernel." are passed via cmdline */
		extra_command_line = xbc_make_cmdline("kernel");
		/* Also, "init." keys are init arguments */
		extra_init_args = xbc_make_cmdline("init");
	}
	return;
}

static void __init exit_boot_config(void)
{
	xbc_exit();
}

#else	/* !CONFIG_BOOT_CONFIG */

static void __init setup_boot_config(void)
{
	/* Remove bootconfig data from initrd */
	get_boot_config_from_initrd(NULL);
}

static int __init warn_bootconfig(char *str)
{
	pr_warn("WARNING: 'bootconfig' found on the kernel command line but CONFIG_BOOT_CONFIG is not set.\n");
	return 0;
}

#define exit_boot_config()	do {} while (0)

#endif	/* CONFIG_BOOT_CONFIG */

early_param("bootconfig", warn_bootconfig);

bool __init cmdline_has_extra_options(void)
{
	return extra_command_line || extra_init_args;
}

/* Change NUL term back to "=", to make "param" the whole string. */
static void __init repair_env_string(char *param, char *val)
{
	if (val) {
		/* param=val or param="val"? */
		if (val == param+strlen(param)+1)
			val[-1] = '=';
		else if (val == param+strlen(param)+2) {
			val[-2] = '=';
			memmove(val-1, val, strlen(val)+1);
		} else
			BUG();
	}
}

/* Anything after -- gets handed straight to init. */
static int __init set_init_arg(char *param, char *val,
			       const char *unused, void *arg)
{
	unsigned int i;

	if (panic_later)
		return 0;

	repair_env_string(param, val);

	for (i = 0; argv_init[i]; i++) {
		if (i == MAX_INIT_ARGS) {
			panic_later = "init";
			panic_param = param;
			return 0;
		}
	}
	argv_init[i] = param;
	return 0;
}

/*
 * Unknown boot options get handed to init, unless they look like
 * unused parameters (modprobe will find them in /proc/cmdline).
 */
static int __init unknown_bootoption(char *param, char *val,
				     const char *unused, void *arg)
{
	size_t len = strlen(param);
	/*
	 * Well-known bootloader identifiers:
	 * 1. LILO/Grub pass "BOOT_IMAGE=...";
	 * 2. kexec/kdump (kexec-tools) pass "kexec".
	 */
	const char *bootloader[] = { "BOOT_IMAGE=", "kexec", NULL };

	/* Handle params aliased to sysctls */
	if (sysctl_is_alias(param))
		return 0;

	repair_env_string(param, val);

	/* Handle bootloader identifier */
	for (int i = 0; bootloader[i]; i++) {
		if (strstarts(param, bootloader[i]))
			return 0;
	}

	/* Handle obsolete-style parameters */
	if (obsolete_checksetup(param))
		return 0;

	/* Unused module parameter. */
	if (strnchr(param, len, '.'))
		return 0;

	if (panic_later)
		return 0;

	if (val) {
		/* Environment option */
		unsigned int i;
		for (i = 0; envp_init[i]; i++) {
			if (i == MAX_INIT_ENVS) {
				panic_later = "env";
				panic_param = param;
			}
			if (!strncmp(param, envp_init[i], len+1))
				break;
		}
		envp_init[i] = param;
	} else {
		/* Command line option */
		unsigned int i;
		for (i = 0; argv_init[i]; i++) {
			if (i == MAX_INIT_ARGS) {
				panic_later = "init";
				panic_param = param;
			}
		}
		argv_init[i] = param;
	}
	return 0;
}

static int __init init_setup(char *str)
{
	unsigned int i;

	execute_command = str;
	/*
	 * In case LILO is going to boot us with default command line,
	 * it prepends "auto" before the whole cmdline which makes
	 * the shell think it should execute a script with such name.
	 * So we ignore all arguments entered _before_ init=... [MJ]
	 */
	for (i = 1; i < MAX_INIT_ARGS; i++)
		argv_init[i] = NULL;
	return 1;
}
__setup("init=", init_setup);

static int __init rdinit_setup(char *str)
{
	unsigned int i;

	ramdisk_execute_command = str;
	/* See "auto" comment in init_setup */
	for (i = 1; i < MAX_INIT_ARGS; i++)
		argv_init[i] = NULL;
	return 1;
}
__setup("rdinit=", rdinit_setup);

#ifndef CONFIG_SMP
static inline void setup_nr_cpu_ids(void) { }
static inline void smp_prepare_cpus(unsigned int maxcpus) { }
#endif

/*
 * We need to store the untouched command line for future reference.
 * We also need to store the touched command line since the parameter
 * parsing is performed in place, and we should allow a component to
 * store reference of name/value for future reference.
 */
static void __init setup_command_line(char *command_line)
{
	size_t len, xlen = 0, ilen = 0;

	if (extra_command_line)
		xlen = strlen(extra_command_line);
	if (extra_init_args) {
		extra_init_args = strim(extra_init_args); /* remove trailing space */
		ilen = strlen(extra_init_args) + 4; /* for " -- " */
	}

	len = xlen + strlen(boot_command_line) + ilen + 1;

	saved_command_line = memblock_alloc_or_panic(len, SMP_CACHE_BYTES);

	len = xlen + strlen(command_line) + 1;

	static_command_line = memblock_alloc_or_panic(len, SMP_CACHE_BYTES);

	if (xlen) {
		/*
		 * We have to put extra_command_line before boot command
		 * lines because there could be dashes (separator of init
		 * command line) in the command lines.
		 */
		strcpy(saved_command_line, extra_command_line);
		strcpy(static_command_line, extra_command_line);
	}
	strcpy(saved_command_line + xlen, boot_command_line);
	strcpy(static_command_line + xlen, command_line);

	if (ilen) {
		/*
		 * Append supplemental init boot args to saved_command_line
		 * so that user can check what command line options passed
		 * to init.
		 * The order should always be
		 * " -- "[bootconfig init-param][cmdline init-param]
		 */
		if (initargs_offs) {
			len = xlen + initargs_offs;
			strcpy(saved_command_line + len, extra_init_args);
			len += ilen - 4;	/* strlen(extra_init_args) */
			strcpy(saved_command_line + len,
				boot_command_line + initargs_offs - 1);
		} else {
			len = strlen(saved_command_line);
			strcpy(saved_command_line + len, " -- ");
			len += 4;
			strcpy(saved_command_line + len, extra_init_args);
		}
	}

	saved_command_line_len = strlen(saved_command_line);
}

/*
 * We need to finalize in a non-__init function or else race conditions
 * between the root thread and the init thread may cause start_kernel to
 * be reaped by free_initmem before the root thread has proceeded to
 * cpu_idle.
 *
 * gcc-3.4 accidentally inlines this function, so use noinline.
 */

static __initdata DECLARE_COMPLETION(kthreadd_done);

static noinline void __ref __noreturn rest_init(void)
{
	struct task_struct *tsk;
	int pid;

	rcu_scheduler_starting();
	/*
	 * We need to spawn init first so that it obtains pid 1, however
	 * the init task will end up wanting to create kthreads, which, if
	 * we schedule it before we create kthreadd, will OOPS.
	 */
	pid = user_mode_thread(kernel_init, NULL, CLONE_FS);
	/*
	 * Pin init on the boot CPU. Task migration is not properly working
	 * until sched_init_smp() has been run. It will set the allowed
	 * CPUs for init to the non isolated CPUs.
	 */
	rcu_read_lock();
	tsk = find_task_by_pid_ns(pid, &init_pid_ns);
	tsk->flags |= PF_NO_SETAFFINITY;
	set_cpus_allowed_ptr(tsk, cpumask_of(smp_processor_id()));
	rcu_read_unlock();

	numa_default_policy();
	pid = kernel_thread(kthreadd, NULL, NULL, CLONE_FS | CLONE_FILES);
	rcu_read_lock();
	kthreadd_task = find_task_by_pid_ns(pid, &init_pid_ns);
	rcu_read_unlock();

	/*
	 * Enable might_sleep() and smp_processor_id() checks.
	 * They cannot be enabled earlier because with CONFIG_PREEMPTION=y
	 * kernel_thread() would trigger might_sleep() splats. With
	 * CONFIG_PREEMPT_VOLUNTARY=y the init task might have scheduled
	 * already, but it's stuck on the kthreadd_done completion.
	 */
	system_state = SYSTEM_SCHEDULING;

	complete(&kthreadd_done);

	/*
	 * The boot idle thread must execute schedule()
	 * at least once to get things moving:
	 */
	schedule_preempt_disabled();
	/* Call into cpu_idle with preempt disabled */
	cpu_startup_entry(CPUHP_ONLINE);
}

/* Check for early params. */
static int __init do_early_param(char *param, char *val,
				 const char *unused, void *arg)
{
	const struct obs_kernel_param *p;

	for (p = __setup_start; p < __setup_end; p++) {
		if (p->early && parameq(param, p->str)) {
			if (p->setup_func(val) != 0)
				pr_warn("Malformed early option '%s'\n", param);
		}
	}
	/* We accept everything at this stage. */
	return 0;
}

void __init parse_early_options(char *cmdline)
{
	parse_args("early options", cmdline, NULL, 0, 0, 0, NULL,
		   do_early_param);
}

/* Arch code calls this early on, or if not, just before other parsing. */
void __init parse_early_param(void)
{
	static int done __initdata;
	static char tmp_cmdline[COMMAND_LINE_SIZE] __initdata;

	if (done)
		return;

	/* All fall through to do_early_param. */
	strscpy(tmp_cmdline, boot_command_line, COMMAND_LINE_SIZE);
	parse_early_options(tmp_cmdline);
	done = 1;
}

void __init __weak arch_post_acpi_subsys_init(void) { }

void __init __weak smp_setup_processor_id(void)
{
}

void __init __weak smp_prepare_boot_cpu(void)
{
}

# if THREAD_SIZE >= PAGE_SIZE
void __init __weak thread_stack_cache_init(void)
{
}
#endif

void __init __weak poking_init(void) { }

void __init __weak pgtable_cache_init(void) { }

void __init __weak trap_init(void) { }

bool initcall_debug;
core_param(initcall_debug, initcall_debug, bool, 0644);

#ifdef TRACEPOINTS_ENABLED
static void __init initcall_debug_enable(void);
#else
static inline void initcall_debug_enable(void)
{
}
#endif

#ifdef CONFIG_RANDOMIZE_KSTACK_OFFSET
DEFINE_STATIC_KEY_MAYBE_RO(CONFIG_RANDOMIZE_KSTACK_OFFSET_DEFAULT,
			   randomize_kstack_offset);
DEFINE_PER_CPU(u32, kstack_offset);

static int __init early_randomize_kstack_offset(char *buf)
{
	int ret;
	bool bool_result;

	ret = kstrtobool(buf, &bool_result);
	if (ret)
		return ret;

	if (bool_result)
		static_branch_enable(&randomize_kstack_offset);
	else
		static_branch_disable(&randomize_kstack_offset);
	return 0;
}
early_param("randomize_kstack_offset", early_randomize_kstack_offset);
#endif

static void __init print_unknown_bootoptions(void)
{
	char *unknown_options;
	char *end;
	const char *const *p;
	size_t len;

	if (panic_later || (!argv_init[1] && !envp_init[2]))
		return;

	/*
	 * Determine how many options we have to print out, plus a space
	 * before each
	 */
	len = 1; /* null terminator */
	for (p = &argv_init[1]; *p; p++) {
		len++;
		len += strlen(*p);
	}
	for (p = &envp_init[2]; *p; p++) {
		len++;
		len += strlen(*p);
	}

	unknown_options = memblock_alloc(len, SMP_CACHE_BYTES);
	if (!unknown_options) {
		pr_err("%s: Failed to allocate %zu bytes\n",
			__func__, len);
		return;
	}
	end = unknown_options;

	for (p = &argv_init[1]; *p; p++)
		end += sprintf(end, " %s", *p);
	for (p = &envp_init[2]; *p; p++)
		end += sprintf(end, " %s", *p);

	/* Start at unknown_options[1] to skip the initial space */
	pr_notice("Unknown kernel command line parameters \"%s\", will be passed to user space.\n",
		&unknown_options[1]);
	memblock_free(unknown_options, len);
}

static void __init early_numa_node_init(void)
{
#ifdef CONFIG_USE_PERCPU_NUMA_NODE_ID
#ifndef cpu_to_node
	int cpu;

	/* The early_cpu_to_node() should be ready here. */
	for_each_possible_cpu(cpu)
		set_cpu_numa_node(cpu, early_cpu_to_node(cpu));
#endif
#endif
}

#ifdef CONFIG_GKI_DYNAMIC_TASK_STRUCT_SIZE
static void __init setup_arch_task_struct_size(void)
{
	arch_task_struct_size = sizeof(struct task_struct);
}

static int __init task_struct_vendor_size_setup(char *str)
{
	u64 size;

	if (!str)
		return -EINVAL;

	size = memparse(str, &str);

	if (size < 0 || size > CONFIG_GKI_TASK_STRUCT_VENDOR_SIZE_MAX)
		return -EINVAL;

	arch_task_struct_size = sizeof(struct task_struct) + size;

	return 0;
}
early_param("android_arch_task_struct_size", task_struct_vendor_size_setup);
#endif

#define KERNEL_CMDLINE_PREFIX		"Kernel command line: "
#define KERNEL_CMDLINE_PREFIX_LEN	(sizeof(KERNEL_CMDLINE_PREFIX) - 1)
#define KERNEL_CMDLINE_CONTINUATION	" \\"
#define KERNEL_CMDLINE_CONTINUATION_LEN	(sizeof(KERNEL_CMDLINE_CONTINUATION) - 1)

#define MIN_CMDLINE_LOG_WRAP_IDEAL_LEN	(KERNEL_CMDLINE_PREFIX_LEN + \
					 KERNEL_CMDLINE_CONTINUATION_LEN)
#define CMDLINE_LOG_WRAP_IDEAL_LEN	(CONFIG_CMDLINE_LOG_WRAP_IDEAL_LEN > \
					 MIN_CMDLINE_LOG_WRAP_IDEAL_LEN ? \
					 CONFIG_CMDLINE_LOG_WRAP_IDEAL_LEN : \
					 MIN_CMDLINE_LOG_WRAP_IDEAL_LEN)

#define IDEAL_CMDLINE_LEN		(CMDLINE_LOG_WRAP_IDEAL_LEN - KERNEL_CMDLINE_PREFIX_LEN)
#define IDEAL_CMDLINE_SPLIT_LEN		(IDEAL_CMDLINE_LEN - KERNEL_CMDLINE_CONTINUATION_LEN)

/**
 * print_kernel_cmdline() - Print the kernel cmdline with wrapping.
 * @cmdline: The cmdline to print.
 *
 * Print the kernel command line, trying to wrap based on the Kconfig knob
 * CONFIG_CMDLINE_LOG_WRAP_IDEAL_LEN.
 *
 * Wrapping is based on spaces, ignoring quotes. All lines are prefixed
 * with "Kernel command line: " and lines that are not the last line have
 * a " \" suffix added to them. The prefix and suffix count towards the
 * line length for wrapping purposes. The ideal length will be exceeded
 * if no appropriate place to wrap is found.
 *
 * Example output if CONFIG_CMDLINE_LOG_WRAP_IDEAL_LEN is 40:
 *   Kernel command line: loglevel=7 \
 *   Kernel command line: init=/sbin/init \
 *   Kernel command line: root=PARTUUID=8c3efc1a-768b-6642-8d0c-89eb782f19f0/PARTNROFF=1 \
 *   Kernel command line: rootwait ro \
 *   Kernel command line: my_quoted_arg="The \
 *   Kernel command line: quick brown fox \
 *   Kernel command line: jumps over the \
 *   Kernel command line: lazy dog."
 */
static void __init print_kernel_cmdline(const char *cmdline)
{
	size_t len;

	/* Config option of 0 or anything longer than the max disables wrapping */
	if (CONFIG_CMDLINE_LOG_WRAP_IDEAL_LEN == 0 ||
	    IDEAL_CMDLINE_LEN >= COMMAND_LINE_SIZE - 1) {
		pr_notice("%s%s\n", KERNEL_CMDLINE_PREFIX, cmdline);
		return;
	}

	len = strlen(cmdline);
	while (len > IDEAL_CMDLINE_LEN) {
		const char *first_space;
		const char *prev_cutoff;
		const char *cutoff;
		int to_print;
		size_t used;

		/* Find the last ' ' that wouldn't make the line too long */
		prev_cutoff = NULL;
		cutoff = cmdline;
		while (true) {
			cutoff = strchr(cutoff + 1, ' ');
			if (!cutoff || cutoff - cmdline > IDEAL_CMDLINE_SPLIT_LEN)
				break;
			prev_cutoff = cutoff;
		}
		if (prev_cutoff)
			cutoff = prev_cutoff;
		else if (!cutoff)
			break;

		/* Find the beginning and end of the string of spaces */
		first_space = cutoff;
		while (first_space > cmdline && first_space[-1] == ' ')
			first_space--;
		to_print = first_space - cmdline;
		while (*cutoff == ' ')
			cutoff++;
		used = cutoff - cmdline;

		/* If the whole string is used, break and do the final printout */
		if (len == used)
			break;

		if (to_print)
			pr_notice("%s%.*s%s\n", KERNEL_CMDLINE_PREFIX,
				  to_print, cmdline, KERNEL_CMDLINE_CONTINUATION);

		len -= used;
		cmdline += used;
	}
	if (len)
		pr_notice("%s%s\n", KERNEL_CMDLINE_PREFIX, cmdline);
}

#include <linux/font.h>
#include <linux/io.h>
#include <asm/cacheflush.h>

#define VERMEER_FB_PHYS 0xb8000000UL
#define VERMEER_FB_WIDTH 1440
#define VERMEER_FB_STRIDE 5760
#define VERMEER_LOG_TOP 128
#define VERMEER_LOG_ROWS 158

static u32 *vermeer_fb;
static unsigned int vermeer_row, vermeer_col;

static void __maybe_unused vermeer_result_banner(bool pass)
{
    const char *label = pass ? "DM PASS" : "DM INCOMPLETE";
    const u8 *font = font_vga_8x16.data;
    const unsigned int scale = 8;
    const unsigned int top = 2976;
    const unsigned int left = 160;
    const unsigned int width = 1120;
    const unsigned int height = 208;
    const u32 background = pass ? 0x00006400 : 0x00880000;
    u32 *start = vermeer_fb + top * VERMEER_FB_WIDTH;

    for (unsigned int y = 0; y < height; y++) {
        for (unsigned int x = 0; x < width; x++)
            start[y * VERMEER_FB_WIDTH + left + x] = background;
    }
    for (unsigned int i = 0; label[i]; i++) {
        for (unsigned int y = 0; y < 16 * scale; y++) {
            u8 bits = font[(unsigned char)label[i] * 16 + y / scale];
            for (unsigned int x = 0; x < 8 * scale; x++) {
                if (bits & (0x80 >> (x / scale)))
                    start[(y + 38) * VERMEER_FB_WIDTH + left + 72 +
                          i * 8 * scale + x] = 0x00ffffff;
            }
        }
    }
    dcache_clean_poc((unsigned long)start,
                     (unsigned long)(start + height * VERMEER_FB_WIDTH));
}

/* v4 bottom status panel: fixed rows, so a missing result is visibly pending. */
#define VERMEER_FOOTER_TOP 2674
#define VERMEER_FOOTER_ROWS 25
#define VERMEER_FOOTER_STEP 21

static const char *vermeer_strnstr_last(const char *text, unsigned int count,
					const char *needle)
{
	const char *last = NULL;
	const char *p = text;

	while (p < text + count) {
		p = strnstr(p, needle, count - (p - text));
		if (!p)
			break;
		last = p;
		p++;
	}
	return last;
}

static void vermeer_footer_row(unsigned int row, const char *text, unsigned int len)
{
	const u8 *font = font_vga_8x16.data;
	u32 *base;
	unsigned int i, x, y;

	if (row >= VERMEER_FOOTER_ROWS || !vermeer_fb)
		return;
	base = vermeer_fb + (VERMEER_FOOTER_TOP + row * VERMEER_FOOTER_STEP) *
		VERMEER_FB_WIDTH;
	for (y = 0; y < VERMEER_FOOTER_STEP - 2; y++)
		for (x = 0; x < VERMEER_FB_WIDTH; x++)
			base[y * VERMEER_FB_WIDTH + x] = 0x00101030;
	len = min(len, 176U);
	for (i = 0; i < len; i++) {
		u8 c = text[i];

		if (c < 32 || c > 126)
			c = '?';
		for (y = 0; y < 16; y++) {
			u8 bits = font[c * 16 + y];

			for (x = 0; x < 8; x++)
				if (bits & (0x80 >> x))
					base[(y + 2) * VERMEER_FB_WIDTH + 12 + i * 8 + x] =
						0x00ffffff;
		}
	}
	dcache_clean_poc((unsigned long)base,
			 (unsigned long)(base + (VERMEER_FOOTER_STEP - 1) *
					 VERMEER_FB_WIDTH));
}

static void vermeer_footer_show(unsigned int row, const char *prefix,
				const char *start, unsigned int count)
{
	char line[192];
	unsigned int len;
	int n;

	len = strnlen(start, count);
	len = min(len, 160U);
	n = scnprintf(line, sizeof(line), "%s%.*s", prefix, (int)len, start);
	vermeer_footer_row(row, line, n);
}

static void vermeer_footer_marker(unsigned int row, const char *prefix,
				  const char *text, unsigned int count,
				  const char *marker)
{
	const char *start = vermeer_strnstr_last(text, count, marker);
	size_t mlen = strlen(marker);
	size_t off;

	if (!start)
		return;
	off = start - text;
	if (off + mlen >= count)
		return;
	vermeer_footer_show(row, prefix, start + mlen,
			    (unsigned int)(count - off - mlen));
}


static void vermeer_footer_from(unsigned int row, const char *text,
				unsigned int count, const char *marker)
{
	const char *start = vermeer_strnstr_last(text, count, marker);

	if (start)
		vermeer_footer_show(row, "", start,
				    (unsigned int)(count - (start - text)));
}

static void vermeer_footer_placeholders(void)
{
	static const char * const pending[VERMEER_FOOTER_ROWS] = {
		"CMA: pending",
		"NODE t=27 PID1: pending",
		"OPEN smci: pending",
		"OPEN heap: pending",
		"OPEN ta: pending",
		"HEAPTEST qsee: pending",
		"HEAPTEST ta: pending",
		"ALLOC heap: pending",
		"ALLOC ta: pending",
		"TEE listener: pending",
		"TEE accept: pending",
		"EXIT qseecom-service: pending",
		"EXIT keymint: pending",
		"KM LOG: pending",
		"QCD LOG: pending",
		"SVC LOG: pending",
		"TEE invoke: pending",
		"SCM: pending",
		"CB dispatch: pending",
		"CB accept: pending",
		"TEE result: pending",
		"INV fail: pending",
		"KM SYNC: pending",
		"KM FAULT: pending",
		"KM CFI: pending",
	};
	unsigned int i;

	for (i = 0; i < VERMEER_FOOTER_ROWS; i++)
		vermeer_footer_row(i, pending[i], strlen(pending[i]));
}

static void vermeer_footer_open(void)
{
	static const char * const tags[VERMEER_OPEN_KINDS] = { "smci", "heap", "ta" };
	char line[192];
	unsigned int i;

	for (i = 0; i < VERMEER_OPEN_KINDS; i++) {
		const struct vermeer_open_note *note = &vermeer_open_notes[i];
		int n;

		if (!note->count)
			continue;
		n = scnprintf(line, sizeof(line),
			      "OPEN %s: %s pid=%d rc=%d n=%u",
			      tags[i], note->exe[0] ? note->exe : "?",
			      note->pid, note->rc, note->count);
		vermeer_footer_row(2 + i, line, n);
	}
}

static void vermeer_footer_service(unsigned int row, const char *text,
				   unsigned int count, const char *driver,
				   const char *service)
{
	const char *start;
	size_t off;

	start = vermeer_strnstr_last(text, count, driver);
	if (start) {
		vermeer_footer_show(row, "", start,
				    (unsigned int)(count - (start - text)));
		return;
	}
	start = vermeer_strnstr_last(text, count, service);
	if (!start)
		return;
	off = start - text;
	if (!strnstr(start, " exited ", count - off) &&
	    !strnstr(start, " received signal ", count - off))
		return;
	vermeer_footer_show(row, "", start, (unsigned int)(count - off));
}

/* Compact boot summary, separate from the scrolling kernel log. */
static void vermeer_heap_footer(const char *text, unsigned int count)
{
	const char *start;
	unsigned int off;

	if (strnstr(text, "VERMEER: diagnostic framebuffer console online", count))
		vermeer_footer_placeholders();

	if (strnstr(text, "K70OPEN: ", count))
		vermeer_footer_open();

	vermeer_footer_marker(0, "CMA ", text, count, "K70CMA: ");
	vermeer_footer_marker(1, "NODE ", text, count, "K70N27: ");

	start = vermeer_strnstr_last(text, count, "K70RT: alloc qcom,qseecom ");
	if (start) {
		off = start - text;
		if (!strnstr(start, "comm=heap-test", count - off))
			vermeer_footer_show(7, "", start, count - off);
	}

	start = vermeer_strnstr_last(text, count, "K70RT: alloc qcom,qseecom-ta ");
	if (start) {
		off = start - text;
		if (!strnstr(start, "comm=heap-test", count - off))
			vermeer_footer_show(8, "", start, count - off);
	}

	vermeer_footer_from(5, text, count, "HEAPTEST: qcom,qseecom alloc ");
	vermeer_footer_from(6, text, count, "HEAPTEST: qcom,qseecom-ta alloc ");
	vermeer_footer_from(9, text, count, "K70TEE: listener ");
	vermeer_footer_from(10, text, count, "K70TEE: accept ");
	vermeer_footer_service(11, text, count,
			       "K70RT: exit qseecom-service ",
			       "Service 'qseecom-service' (pid ");
	vermeer_footer_service(12, text, count,
			       "K70RT: exit vendor.keymint-qti ",
			       "Service 'vendor.keymint-qti' (pid ");

	vermeer_footer_marker(13, "KM LOG: ", text, count, "K70KM: ");
	vermeer_footer_marker(15, "SVC LOG: ", text, count, "K70SVC: ");
	vermeer_footer_marker(16, "TEE invoke: ", text, count, "K70INV: ");
	vermeer_footer_marker(17, "SCM ", text, count, "K70SCM: ");
	vermeer_footer_marker(14, "QCD LOG: ", text, count, "K70QCD: ");
	vermeer_footer_marker(18, "CB dispatch: ", text, count, "K70CB: ");
	vermeer_footer_marker(19, "CB accept: ", text, count, "K70AC: ");
	vermeer_footer_marker(20, "TEE result: ", text, count, "K70RES: ");
	vermeer_footer_marker(21, "INV fail: ", text, count, "K70FAIL: ");
	vermeer_footer_marker(22, "KM SYNC: ", text, count, "K70KMS: ");
	vermeer_footer_marker(23, "SHM: ", text, count, "K70SHM: ");
	vermeer_footer_marker(24, "LOGFS: ", text, count, "K70LOGFS: ");
}



#define VERMEER_TEXT_RING (256 * 1024)
static char vermeer_text_ring[VERMEER_TEXT_RING];
static size_t vermeer_text_len;
static DEFINE_SPINLOCK(vermeer_text_lock);

static void vermeer_text_append(const char *text, unsigned int count)
{
	unsigned long flags;
	size_t drop;

	if (!count)
		return;
	spin_lock_irqsave(&vermeer_text_lock, flags);
	if (count >= VERMEER_TEXT_RING) {
		text += count - (VERMEER_TEXT_RING - 1);
		count = VERMEER_TEXT_RING - 1;
	}
	if (vermeer_text_len + count > VERMEER_TEXT_RING - 1) {
		drop = vermeer_text_len + count - (VERMEER_TEXT_RING - 1);
		memmove(vermeer_text_ring, vermeer_text_ring + drop,
			vermeer_text_len - drop);
		vermeer_text_len -= drop;
	}
	memcpy(vermeer_text_ring + vermeer_text_len, text, count);
	vermeer_text_len += count;
	vermeer_text_ring[vermeer_text_len] = '\0';
	spin_unlock_irqrestore(&vermeer_text_lock, flags);
}

extern struct block_device *blkdev_get_no_open(dev_t dev, bool autoload);
extern void blkdev_put_no_open(struct block_device *bdev);

static int vermeer_match_partlabel(struct device *dev, const void *data)
{
	struct block_device *bdev = dev_to_bdev(dev);
	const char *label = data;

	if (!bdev || !bdev->bd_meta_info)
		return 0;
	return strcmp(label, bdev->bd_meta_info->volname) == 0;
}

static bool vermeer_find_log_dev(dev_t *part_devt, dev_t *disk_devt_out)
{
	struct device *dev;
	struct block_device *bdev;

	dev = class_find_device(&block_class, NULL, "bk010",
				vermeer_match_partlabel);
	if (!dev)
		return false;
	bdev = dev_to_bdev(dev);
	*part_devt = dev->devt;
	*disk_devt_out = (bdev && bdev->bd_disk && bdev->bd_disk->part0) ?
			 bdev->bd_disk->part0->bd_dev : MKDEV(0, 0);
	put_device(dev);
	return true;
}

static void vermeer_logfs_dump(struct work_struct *work);
static DECLARE_DELAYED_WORK(vermeer_logfs_work, vermeer_logfs_dump);
static DEFINE_MUTEX(vermeer_logfs_mutex);
static unsigned int vermeer_logfs_count;
static bool vermeer_logfs_enabled = false;
module_param_named(vermeer_logfs, vermeer_logfs_enabled, bool, 0400);

static struct {
	const char *path;
	const char *label;
	pid_t tgid;
} vermeer_gfx_processes[] = {
	{ "/system/bin/surfaceflinger", "surfaceflinger" },
	{ "/vendor/bin/hw/vendor.qti.hardware.display.composer-service", "composer" },
	{ "/vendor/bin/hw/vendor.qti.hardware.display.allocator-service", "allocator" },
};

void vermeer_gfx_exec(const char *path)
{
	unsigned int i;

	if (!vermeer_logfs_enabled)
		return;
	for (i = 0; i < ARRAY_SIZE(vermeer_gfx_processes); i++) {
		if (strcmp(path, vermeer_gfx_processes[i].path))
			continue;
		WRITE_ONCE(vermeer_gfx_processes[i].tgid, task_tgid_nr(current));
		pr_info("K70GFX: %s exec pid=%d\n", vermeer_gfx_processes[i].label,
			task_tgid_nr(current));
		return;
	}
}

const char *vermeer_gfx_service(void)
{
	unsigned int i;
	pid_t pid;

	if (!vermeer_logfs_enabled)
		return NULL;
	pid = task_tgid_nr(current);
	if (pid <= 0)
		return NULL;
	for (i = 0; i < ARRAY_SIZE(vermeer_gfx_processes); i++) {
		if (pid == READ_ONCE(vermeer_gfx_processes[i].tgid))
			return vermeer_gfx_processes[i].label;
	}
	return NULL;
}

int vermeer_vold_tgid;
static char vermeer_ice_banner[2048];
static size_t vermeer_ice_banner_len;
static DEFINE_SPINLOCK(vermeer_ice_banner_lock);

void vermeer_ice_note(const char *fmt, ...)
{
	va_list args;
	unsigned long flags;
	int n;

	spin_lock_irqsave(&vermeer_ice_banner_lock, flags);
	if (vermeer_ice_banner_len < sizeof(vermeer_ice_banner) - 2) {
		va_start(args, fmt);
		n = vsnprintf(vermeer_ice_banner + vermeer_ice_banner_len,
			      sizeof(vermeer_ice_banner) - vermeer_ice_banner_len - 1,
			      fmt, args);
		va_end(args);
		if (n > 0) {
			vermeer_ice_banner_len = min_t(size_t,
				vermeer_ice_banner_len + n,
				sizeof(vermeer_ice_banner) - 2);
			vermeer_ice_banner[vermeer_ice_banner_len] = '\0';
		}
	}
	spin_unlock_irqrestore(&vermeer_ice_banner_lock, flags);
}
EXPORT_SYMBOL_GPL(vermeer_ice_note);

struct vermeer_late_rule {
	const char *marker;
	const char *context;
	bool keep_last;
};

static const struct vermeer_late_rule vermeer_late_rules[] = {
	{ "init: Received sys.powerctl", NULL, true },
	{ "init: Clear action queue", NULL, true },
	{ "VERMEER INIT: restart", NULL, true },
	{ "init: critical", NULL, true },
	{ "init: Rebooting", NULL, true },
	{ "init: Shutdown", NULL, true },
	{ "init: Control message:", "powerctl", true },
	{ "init: Service", "exited with status", true },
	{ "K70USB: configfs bind", NULL, true },
	{ "K70USB: run_stop", NULL, true },
	{ "K70ROUTEB:", NULL, true },
	{ "K70CONN:", NULL, true },
	{ "ath12k", NULL, true },
	{ "mhi", "fail", false },
	{ "qca", "fail", false },
	{ "hci0", NULL, true },
	{ "K70DISP: atomic", NULL, true },
	{ "K70GPU: submit", NULL, true },
	{ "K70TOUCH:", NULL, true },
	{ "init: starting service 'bootanim'", NULL, false },
	{ "Service 'bootanim'", NULL, true },
	{ "init: starting service 'adbd'", NULL, false },
	{ "adreno", "fail", false },
	{ "gmu", "fail", false },
	{ "gmu", "timeout", false },
	{ "goodix", "fail", false },
	{ "goodix", "invalid", false },
	{ "geni_spi", "fail", false },
	{ "msm_dpu", "error", false },
	{ "msm_dpu", "timeout", false },
	{ "msm_dsi", "fail", false },
	{ "msm_dsi", "error", false },
	{ "init: starting service 'surfaceflinger'", NULL, false },
	{ "K70GFX: surfaceflinger exec", NULL, false },
	{ "K70GFX: composer exec", NULL, false },
	{ "K70GFX: allocator exec", NULL, false },
	{ "K70GFX: surfaceflinger log", NULL, true },
	{ "K70GFX: composer log", NULL, true },
	{ "K70GFX: allocator log", NULL, true },
	{ "K70GFX: surfaceflinger open", "/dev/dri/", false },
	{ "K70GFX: composer open", "/dev/dri/", false },
	{ "K70GFX: allocator open", "/dev/dma_heap/", false },
	{ "K70GFX: surfaceflinger exit", NULL, true },
	{ "K70GFX: composer exit", NULL, true },
	{ "K70GFX: allocator exit", NULL, true },
	{ "K70BOOT: f2fs_add_key", NULL, true },
	{ "installkey /data", "failed", false },
	{ "vold:", "fscrypt_initialize_systemwide_keys", true },
	{ "vold:", "Failed to read key", false },
	{ "K70BOOT: vold:", "priority=6", true },
	{ "K70BOOT: keystore2:", "create_operation", true },
	{ "K70BOOT: keymint:", "begin", true },
	{ "vdc: Command: cryptfs enablefilecrypto", "Failed:", false },
	{ "enablefilecrypto_failed", NULL, false },
	{ "Could not reboot into recovery", NULL, false },
	{ "apexd: Failed to activate packages", NULL, false },
	{ "apexd: Failed to decompress", "com.android.tethering", false },
	{ "apexd: Marking APEXd as activated", NULL, false },
	{ "init_user0)", "exited with status", false },
	{ "K70BOOT: exec /system/bin/false", NULL, true },
	{ "K70BOOT: exec /apex/com.android.tethering", NULL, true },
	{ "K70BOOT: exec /system/bin/bpfloader", NULL, true },
	{ "Service 'bpfloader'", "exited with status", false },
	{ "reboot_on_failure", "failed, shutting down", false },
	{ "Reboot start, reason:", NULL, false },
};

static char vermeer_late_lines[ARRAY_SIZE(vermeer_late_rules)][194];
static DEFINE_SPINLOCK(vermeer_late_lock);

static void vermeer_late_append(const char *text, unsigned int count)
{
	unsigned long flags;
	unsigned int i;
	const char *line = text;
	size_t len;

	if (!vermeer_logfs_enabled)
		return;
	while (count) {
		const char *end = memchr(line, '\n', count);
		len = end ? end - line : count;
		for (i = 0; i < ARRAY_SIZE(vermeer_late_rules); i++) {
			const struct vermeer_late_rule *rule = &vermeer_late_rules[i];
			size_t copy;

			if (!strnstr(line, rule->marker, len) ||
			    (rule->context && !strnstr(line, rule->context, len)))
				continue;
			spin_lock_irqsave(&vermeer_late_lock, flags);
			if (!vermeer_late_lines[i][0] || rule->keep_last) {
				copy = min_t(size_t, len, sizeof(vermeer_late_lines[i]) - 1);
				memcpy(vermeer_late_lines[i], line, copy);
				vermeer_late_lines[i][copy] = '\0';
			}
			spin_unlock_irqrestore(&vermeer_late_lock, flags);
		}
		if (!end)
			break;
		line = end + 1;
		count -= len + 1;
	}
}

#define VERMEER_INIT_HISTORY 5

/* The raw printk snapshot is temporary RAM only and is never persisted. */
static char vermeer_kmsg_snapshot[64 * 1024];
static char vermeer_init_history[VERMEER_INIT_HISTORY][155];

static bool vermeer_contains_hex_blob(const char *line, size_t len)
{
	unsigned int digits = 0;
	unsigned int i;

	for (i = 0; i < len; i++) {
		if (isxdigit(line[i])) {
			if (++digits == 40)
				return true;
		} else {
			digits = 0;
		}
	}
	return false;
}

static size_t vermeer_dump_recent_init(char *buf, size_t limit)
{
	struct kmsg_dump_iter iter;
	const char *line = vermeer_kmsg_snapshot;
	unsigned int found = 0, i;
	size_t remaining, recorded = 0;

	kmsg_dump_rewind(&iter);
	if (!kmsg_dump_get_buffer(&iter, false, vermeer_kmsg_snapshot,
				  sizeof(vermeer_kmsg_snapshot), &remaining))
		return 0;
	vermeer_late_append(vermeer_kmsg_snapshot, remaining);
	while (remaining) {
		const char *end = memchr(line, '\n', remaining);
		size_t len = end ? end - line : remaining;
		const char *tag = strnstr(line, "init:", len);

		if ((tag || strnstr(line, "vdc:", len) || strnstr(line, "vold:", len) ||
		     strnstr(line, "K70BOOT: keystore2:", len) ||
		     strnstr(line, "K70BOOT: keymint:", len)) &&
		    !strnstr(line, "init:   #", len) &&
		    !vermeer_contains_hex_blob(line, len)) {
			char *entry = vermeer_init_history[found++ % VERMEER_INIT_HISTORY];
			size_t count = min(len, sizeof(vermeer_init_history[0]) - 1);

			memcpy(entry, line, count);
			entry[count] = '\0';
		}
		if (!end)
			break;
		line = end + 1;
		remaining -= len + 1;
	}
	for (i = found > VERMEER_INIT_HISTORY ? found - VERMEER_INIT_HISTORY : 0;
	     i < found; i++)
		recorded += scnprintf(buf + recorded, limit - recorded, "%s\n",
				      vermeer_init_history[i % VERMEER_INIT_HISTORY]);
	memzero_explicit(vermeer_kmsg_snapshot, sizeof(vermeer_kmsg_snapshot));
	return recorded;
}

static int vermeer_diag_page_io(struct block_device *bdev, struct page *page,
				sector_t sector, blk_opf_t op)
{
	struct bio *bio = bio_alloc(bdev, 1, op, GFP_KERNEL);
	int ret = -EIO;

	bio->bi_iter.bi_sector = sector;
	if (bio_add_page(bio, page, PAGE_SIZE, 0) == PAGE_SIZE)
		ret = submit_bio_wait(bio);
	bio_put(bio);
	return ret;
}

void vermeer_logfs_flush_now(void)
{
	static const char marker[] = "K70V105REL\n";
	const sector_t sector = 51200;
	struct file *file;
	struct block_device *bdev, *whole;
	struct page *page;
	char *buf;
	unsigned long flags;
	dev_t part_devt, disk_devt;
	bool part_ro, whole_ro, disk_ro;
	size_t recorded;
	unsigned int i;
	int ret;

	BUILD_BUG_ON(PAGE_SIZE != 4096);
	if (!vermeer_logfs_enabled || in_interrupt() || irqs_disabled())
		return;

	mutex_lock(&vermeer_logfs_mutex);
	if (!vermeer_find_log_dev(&part_devt, &disk_devt))
		goto out_unlock;
	file = bdev_file_open_by_dev(part_devt, BLK_OPEN_READ, NULL, NULL);
	if (IS_ERR(file))
		goto out_unlock;
	bdev = file_bdev(file);
	if (bdev_nr_sectors(bdev) != 53248)
		goto out_file;
	page = alloc_page(GFP_KERNEL);
	if (!page)
		goto out_file;
	buf = page_address(page);
	ret = vermeer_diag_page_io(bdev, page, sector, REQ_OP_READ);
	if (ret || (memcmp(buf, marker, sizeof(marker) - 1) &&
		    memchr_inv(buf, 0, PAGE_SIZE)))
		goto out_page;

	memset(buf, 0, PAGE_SIZE);
	spin_lock_irqsave(&vermeer_ice_banner_lock, flags);
	recorded = scnprintf(buf, PAGE_SIZE, "%sboot_ms=%llu; %.1350s\n", marker,
			     div_u64(ktime_get_boottime_ns(), NSEC_PER_MSEC),
			     vermeer_ice_banner);
	spin_unlock_irqrestore(&vermeer_ice_banner_lock, flags);
	if (ktime_get_boottime_seconds() >= 16)
		recorded += vermeer_dump_recent_init(buf + recorded,
						   min_t(size_t, 450, PAGE_SIZE - recorded));
	spin_lock_irqsave(&vermeer_late_lock, flags);
	for (i = 0; i < ARRAY_SIZE(vermeer_late_lines); i++) {
		if (vermeer_late_lines[i][0])
			recorded += scnprintf(buf + recorded, PAGE_SIZE - recorded,
					      "%s\n", vermeer_late_lines[i]);
	}
	spin_unlock_irqrestore(&vermeer_late_lock, flags);
	/* Preserve the previous K70 logger's access to this scratch page. */
	whole = bdev_whole(bdev);
	part_ro = bdev_test_flag(bdev, BD_READ_ONLY);
	whole_ro = bdev_test_flag(whole, BD_READ_ONLY);
	disk_ro = test_bit(GD_READ_ONLY, &bdev->bd_disk->state);
	bdev_clear_flag(bdev, BD_READ_ONLY);
	bdev_clear_flag(whole, BD_READ_ONLY);
	clear_bit(GD_READ_ONLY, &bdev->bd_disk->state);
	ret = vermeer_diag_page_io(bdev, page, sector,
				  REQ_OP_WRITE | REQ_SYNC | REQ_FUA);
	if (disk_ro)
		set_bit(GD_READ_ONLY, &bdev->bd_disk->state);
	if (whole_ro)
		bdev_set_flag(whole, BD_READ_ONLY);
	if (part_ro)
		bdev_set_flag(bdev, BD_READ_ONLY);
	if (ret)
		pr_warn_ratelimited("K70LOGFS: compact write returned %d\n", ret);

out_page:
	__free_page(page);
out_file:
	fput(file);
out_unlock:
	mutex_unlock(&vermeer_logfs_mutex);
}

static void vermeer_logfs_dump(struct work_struct *work)
{
	u64 sec = ktime_get_boottime_seconds();
	unsigned long next_delay;

	if (vermeer_logfs_count++ >= 200)
		return;

	vermeer_logfs_flush_now();
	if (sec < 10)
		next_delay = HZ / 2; /* 500ms early capture */
	else if (sec >= 21 && sec < 35)
		next_delay = HZ / 4; /* 250ms high-res capture across late-fs / boot */
	else if (sec >= 18 && sec < 45)
		next_delay = HZ / 2;
	else
		next_delay = 4 * HZ;
	schedule_delayed_work(&vermeer_logfs_work, next_delay);
}

static int __init vermeer_logfs_late_init(void)
{
	pr_info("K70_ICE_BANNER[len=%zu]: %.1500s\n",
		vermeer_ice_banner_len, vermeer_ice_banner);
	if (!vermeer_logfs_enabled) {
		pr_info("K70LOGFS: persistent partition logging disabled\n");
		return 0;
	}
	schedule_delayed_work(&vermeer_logfs_work, HZ / 2);
	return 0;
}
late_initcall(vermeer_logfs_late_init);

static void vermeer_log_write(struct console *console, const char *text,
                              unsigned int count)
{
    const u8 *font = font_vga_8x16.data;
    unsigned int y, x;
    u32 *line;

    vermeer_text_append(text, count);
    vermeer_late_append(text, count);
    vermeer_heap_footer(text, count);
    while (count--) {
        unsigned char c = *text++;
        if (c == '\r')
            continue;
        if (c == '\n' || vermeer_col == VERMEER_FB_WIDTH / 8) {
            vermeer_row = (vermeer_row + 1) % VERMEER_LOG_ROWS;
            vermeer_col = 0;
            if (c == '\n')
                continue;
        }
        line = vermeer_fb + (VERMEER_LOG_TOP + vermeer_row * 16) *
            (VERMEER_FB_STRIDE / sizeof(u32));
        if (!vermeer_col)
            memset(line, 0, 16 * VERMEER_FB_STRIDE);
        for (y = 0; y < 16; y++) {
            u32 *pixel = line + y * VERMEER_FB_WIDTH + vermeer_col * 8;
            for (x = 0; x < 8; x++)
                pixel[x] = (font[c * 16 + y] & (0x80 >> x)) ?
                    0x00ffffff : 0;
        }
        vermeer_col++;
        if (!count || *text == '\n' || vermeer_col == VERMEER_FB_WIDTH / 8)
            dcache_clean_poc((unsigned long)line,
                             (unsigned long)line + 16 * VERMEER_FB_STRIDE);
    }
}

static struct console vermeer_log_console = {
    .name = "vermeerfb",
    .write = vermeer_log_write,
    .flags = CON_ENABLED | CON_PRINTBUFFER,
    .index = 0,
};

static void __init vermeer_log_init(void)
{
    vermeer_fb = memremap(VERMEER_FB_PHYS, 3200 * VERMEER_FB_STRIDE, MEMREMAP_WB);
    if (!vermeer_fb)
        return;
    memset(vermeer_fb, 0, 3200 * VERMEER_FB_STRIDE);
    dcache_clean_poc((unsigned long)vermeer_fb,
                     (unsigned long)vermeer_fb + 3200 * VERMEER_FB_STRIDE);
    register_console(&vermeer_log_console);
    pr_emerg("VERMEER: diagnostic framebuffer console online\n");
    vermeer_footer_placeholders();
}

static int __init vermeer_log_console_stop(void)
{
	/* Leave early boot diagnostics in kmsg once normal boot starts. */
	if (vermeer_fb)
		unregister_console(&vermeer_log_console);
	return 0;
}
late_initcall(vermeer_log_console_stop);

asmlinkage __visible __init __no_sanitize_address __noreturn __no_stack_protector
void start_kernel(void)
{
	char *command_line;
	char *after_dashes;

	set_task_stack_end_magic(&init_task);
	smp_setup_processor_id();
	debug_objects_early_init();
	init_vmlinux_build_id();

	cgroup_init_early();

	local_irq_disable();
	early_boot_irqs_disabled = true;

	/*
	 * Interrupts are still disabled. Do necessary setups, then
	 * enable them.
	 */
	boot_cpu_init();
	page_address_init();
	pr_notice("%s", linux_banner);
#ifdef CONFIG_GKI_DYNAMIC_TASK_STRUCT_SIZE
	setup_arch_task_struct_size();
#endif
	setup_arch(&command_line);
	/* Static keys and static calls are needed by LSMs */
	jump_label_init();
	static_call_init();
	early_security_init();
	setup_boot_config();
	setup_command_line(command_line);
	setup_nr_cpu_ids();
	setup_per_cpu_areas();
	smp_prepare_boot_cpu();	/* arch-specific boot-cpu hooks */
	early_numa_node_init();
	boot_cpu_hotplug_init();

	print_kernel_cmdline(saved_command_line);
	/* parameters may set static keys */
	parse_early_param();
	after_dashes = parse_args("Booting kernel",
				  static_command_line, __start___param,
				  __stop___param - __start___param,
				  -1, -1, NULL, &unknown_bootoption);
	print_unknown_bootoptions();
	if (!IS_ERR_OR_NULL(after_dashes))
		parse_args("Setting init args", after_dashes, NULL, 0, -1, -1,
			   NULL, set_init_arg);
	if (extra_init_args)
		parse_args("Setting extra init args", extra_init_args,
			   NULL, 0, -1, -1, NULL, set_init_arg);

	/* Architectural and non-timekeeping rng init, before allocator init */
	random_init_early(command_line);

	/*
	 * These use large bootmem allocations and must precede
	 * initalization of page allocator
	 */
	setup_log_buf(0);
	vfs_caches_init_early();
	sort_main_extable();
	trap_init();
	mm_core_init();
	vermeer_log_init();
	maple_tree_init();
	poking_init();
	ftrace_init();

	/* trace_printk can be enabled here */
	early_trace_init();

	/*
	 * Set up the scheduler prior starting any interrupts (such as the
	 * timer interrupt). Full topology setup happens at smp_init()
	 * time - but meanwhile we still have a functioning scheduler.
	 */
	sched_init();

	if (WARN(!irqs_disabled(),
		 "Interrupts were enabled *very* early, fixing it\n"))
		local_irq_disable();
	radix_tree_init();

	/*
	 * Set up housekeeping before setting up workqueues to allow the unbound
	 * workqueue to take non-housekeeping into account.
	 */
	housekeeping_init();

	/*
	 * Allow workqueue creation and work item queueing/cancelling
	 * early.  Work item execution depends on kthreads and starts after
	 * workqueue_init().
	 */
	workqueue_init_early();

	rcu_init();
	kvfree_rcu_init();

	/* Trace events are available after this */
	trace_init();

	if (initcall_debug)
		initcall_debug_enable();

	context_tracking_init();
	/* init some links before init_ISA_irqs() */
	early_irq_init();
	init_IRQ();
	tick_init();
	rcu_init_nohz();
	timers_init();
	srcu_init();
	hrtimers_init();
	softirq_init();
	timekeeping_init();
	time_init();

	/* This must be after timekeeping is initialized */
	random_init();

	/* These make use of the fully initialized rng */
	kfence_init();
	boot_init_stack_canary();

	perf_event_init();
	profile_init();
	call_function_init();
	WARN(!irqs_disabled(), "Interrupts were enabled early\n");

	early_boot_irqs_disabled = false;
	local_irq_enable();

	kmem_cache_init_late();

	/*
	 * HACK ALERT! This is early. We're enabling the console before
	 * we've done PCI setups etc, and console_init() must be aware of
	 * this. But we do want output early, in case something goes wrong.
	 */
	console_init();
	if (panic_later)
		panic("Too many boot %s vars at `%s'", panic_later,
		      panic_param);

	lockdep_init();

	/*
	 * Need to run this when irqs are enabled, because it wants
	 * to self-test [hard/soft]-irqs on/off lock inversion bugs
	 * too:
	 */
	locking_selftest();

#ifdef CONFIG_BLK_DEV_INITRD
	if (initrd_start && !initrd_below_start_ok &&
	    page_to_pfn(virt_to_page((void *)initrd_start)) < min_low_pfn) {
		pr_crit("initrd overwritten (0x%08lx < 0x%08lx) - disabling it.\n",
		    page_to_pfn(virt_to_page((void *)initrd_start)),
		    min_low_pfn);
		initrd_start = 0;
	}
#endif
	setup_per_cpu_pageset();
	numa_policy_init();
	acpi_early_init();
	if (late_time_init)
		late_time_init();
	sched_clock_init();
	calibrate_delay();

	arch_cpu_finalize_init();

	pid_idr_init();
	anon_vma_init();
	thread_stack_cache_init();
	cred_init();
	fork_init();
	proc_caches_init();
	uts_ns_init();
	time_ns_init();
	key_init();
	security_init();
	dbg_late_init();
	net_ns_init();
	vfs_caches_init();
	pagecache_init();
	signals_init();
	seq_file_init();
	proc_root_init();
	nsfs_init();
	pidfs_init();
	cpuset_init();
	mem_cgroup_init();
	cgroup_init();
	taskstats_init_early();
	delayacct_init();

	acpi_subsystem_init();
	arch_post_acpi_subsys_init();
	kcsan_init();

	/* Do the rest non-__init'ed, we're now alive */
	rest_init();

	/*
	 * Avoid stack canaries in callers of boot_init_stack_canary for gcc-10
	 * and older.
	 */
#if !__has_attribute(__no_stack_protector__)
	prevent_tail_call_optimization();
#endif
}

/* Call all constructor functions linked into the kernel. */
static void __init do_ctors(void)
{
/*
 * For UML, the constructors have already been called by the
 * normal setup code as it's just a normal ELF binary, so we
 * cannot do it again - but we do need CONFIG_CONSTRUCTORS
 * even on UML for modules.
 */
#if defined(CONFIG_CONSTRUCTORS) && !defined(CONFIG_UML)
	ctor_fn_t *fn = (ctor_fn_t *) __ctors_start;

	for (; fn < (ctor_fn_t *) __ctors_end; fn++)
		(*fn)();
#endif
}

#ifdef CONFIG_KALLSYMS
struct blacklist_entry {
	struct list_head next;
	char *buf;
};

static __initdata_or_module LIST_HEAD(blacklisted_initcalls);

static int __init initcall_blacklist(char *str)
{
	char *str_entry;
	struct blacklist_entry *entry;

	/* str argument is a comma-separated list of functions */
	do {
		str_entry = strsep(&str, ",");
		if (str_entry) {
			pr_debug("blacklisting initcall %s\n", str_entry);
			entry = memblock_alloc_or_panic(sizeof(*entry),
					       SMP_CACHE_BYTES);
			entry->buf = memblock_alloc_or_panic(strlen(str_entry) + 1,
						    SMP_CACHE_BYTES);
			strcpy(entry->buf, str_entry);
			list_add(&entry->next, &blacklisted_initcalls);
		}
	} while (str_entry);

	return 1;
}

static bool __init_or_module initcall_blacklisted(initcall_t fn)
{
	struct blacklist_entry *entry;
	char fn_name[KSYM_SYMBOL_LEN];
	unsigned long addr;

	if (list_empty(&blacklisted_initcalls))
		return false;

	addr = (unsigned long) dereference_function_descriptor(fn);
	sprint_symbol_no_offset(fn_name, addr);

	/*
	 * fn will be "function_name [module_name]" where [module_name] is not
	 * displayed for built-in init functions.  Strip off the [module_name].
	 */
	strreplace(fn_name, ' ', '\0');

	list_for_each_entry(entry, &blacklisted_initcalls, next) {
		if (!strcmp(fn_name, entry->buf)) {
			pr_debug("initcall %s blacklisted\n", fn_name);
			return true;
		}
	}

	return false;
}
#else
static int __init initcall_blacklist(char *str)
{
	pr_warn("initcall_blacklist requires CONFIG_KALLSYMS\n");
	return 0;
}

static bool __init_or_module initcall_blacklisted(initcall_t fn)
{
	return false;
}
#endif
__setup("initcall_blacklist=", initcall_blacklist);

static __init_or_module void
trace_initcall_start_cb(void *data, initcall_t fn)
{
	ktime_t *calltime = data;

	printk(KERN_DEBUG "calling  %pS @ %i\n", fn, task_pid_nr(current));
	*calltime = ktime_get();
}

static __init_or_module void
trace_initcall_finish_cb(void *data, initcall_t fn, int ret)
{
	ktime_t rettime, *calltime = data;

	rettime = ktime_get();
	printk(KERN_DEBUG "initcall %pS returned %d after %lld usecs\n",
		 fn, ret, (unsigned long long)ktime_us_delta(rettime, *calltime));
}

static __init_or_module void
trace_initcall_level_cb(void *data, const char *level)
{
	printk(KERN_DEBUG "entering initcall level: %s\n", level);
}

static ktime_t initcall_calltime;

#ifdef TRACEPOINTS_ENABLED
static void __init initcall_debug_enable(void)
{
	int ret;

	ret = register_trace_initcall_start(trace_initcall_start_cb,
					    &initcall_calltime);
	ret |= register_trace_initcall_finish(trace_initcall_finish_cb,
					      &initcall_calltime);
	ret |= register_trace_initcall_level(trace_initcall_level_cb, NULL);
	WARN(ret, "Failed to register initcall tracepoints\n");
}
# define do_trace_initcall_start	trace_initcall_start
# define do_trace_initcall_finish	trace_initcall_finish
# define do_trace_initcall_level	trace_initcall_level
#else
static inline void do_trace_initcall_start(initcall_t fn)
{
	if (!initcall_debug)
		return;
	trace_initcall_start_cb(&initcall_calltime, fn);
}
static inline void do_trace_initcall_finish(initcall_t fn, int ret)
{
	if (!initcall_debug)
		return;
	trace_initcall_finish_cb(&initcall_calltime, fn, ret);
}
static inline void do_trace_initcall_level(const char *level)
{
	if (!initcall_debug)
		return;
	trace_initcall_level_cb(NULL, level);
}
#endif /* !TRACEPOINTS_ENABLED */

int __init_or_module do_one_initcall(initcall_t fn)
{
	int count = preempt_count();
	char msgbuf[64];
	int ret;

	if (initcall_blacklisted(fn))
		return -EPERM;

	do_trace_initcall_start(fn);
	ret = fn();
	do_trace_initcall_finish(fn, ret);

	msgbuf[0] = 0;

	if (preempt_count() != count) {
		sprintf(msgbuf, "preemption imbalance ");
		preempt_count_set(count);
	}
	if (irqs_disabled()) {
		strlcat(msgbuf, "disabled interrupts ", sizeof(msgbuf));
		local_irq_enable();
	}
	WARN(msgbuf[0], "initcall %pS returned with %s\n", fn, msgbuf);

	add_latent_entropy();
	return ret;
}


static initcall_entry_t *initcall_levels[] __initdata = {
	__initcall0_start,
	__initcall1_start,
	__initcall2_start,
	__initcall3_start,
	__initcall4_start,
	__initcall5_start,
	__initcall6_start,
	__initcall7_start,
	__initcall_end,
};

/* Keep these in sync with initcalls in include/linux/init.h */
static const char *initcall_level_names[] __initdata = {
	"pure",
	"core",
	"postcore",
	"arch",
	"subsys",
	"fs",
	"device",
	"late",
};

static int __init ignore_unknown_bootoption(char *param, char *val,
			       const char *unused, void *arg)
{
	return 0;
}

static void __init do_initcall_level(int level, char *command_line)
{
	initcall_entry_t *fn;

	parse_args(initcall_level_names[level],
		   command_line, __start___param,
		   __stop___param - __start___param,
		   level, level,
		   NULL, ignore_unknown_bootoption);

	do_trace_initcall_level(initcall_level_names[level]);
	for (fn = initcall_levels[level]; fn < initcall_levels[level+1]; fn++)
		do_one_initcall(initcall_from_entry(fn));
}

static void __init do_initcalls(void)
{
	int level;
	size_t len = saved_command_line_len + 1;
	char *command_line;

	command_line = kzalloc(len, GFP_KERNEL);
	if (!command_line)
		panic("%s: Failed to allocate %zu bytes\n", __func__, len);

	for (level = 0; level < ARRAY_SIZE(initcall_levels) - 1; level++) {
		/* Parser modifies command_line, restore it each time */
		strcpy(command_line, saved_command_line);
		do_initcall_level(level, command_line);
	}

	kfree(command_line);
}

/*
 * Ok, the machine is now initialized. None of the devices
 * have been touched yet, but the CPU subsystem is up and
 * running, and memory and process management works.
 *
 * Now we can finally start doing some real work..
 */
static void __init do_basic_setup(void)
{
	cpuset_init_smp();
	driver_init();
	init_irq_proc();
	do_ctors();
	do_initcalls();
}

static void __init do_pre_smp_initcalls(void)
{
	initcall_entry_t *fn;

	do_trace_initcall_level("early");
	for (fn = __initcall_start; fn < __initcall0_start; fn++)
		do_one_initcall(initcall_from_entry(fn));
}

static int run_init_process(const char *init_filename)
{
	const char *const *p;

	argv_init[0] = init_filename;
	pr_info("Run %s as init process\n", init_filename);
	pr_debug("  with arguments:\n");
	for (p = argv_init; *p; p++)
		pr_debug("    %s\n", *p);
	pr_debug("  with environment:\n");
	for (p = envp_init; *p; p++)
		pr_debug("    %s\n", *p);
	return kernel_execve(init_filename, argv_init, envp_init);
}

static int try_to_run_init_process(const char *init_filename)
{
	int ret;

	ret = run_init_process(init_filename);

	if (ret && ret != -ENOENT) {
		pr_err("Starting init: %s exists but couldn't execute it (error %d)\n",
		       init_filename, ret);
	}

	return ret;
}

static noinline void __init kernel_init_freeable(void);

#if defined(CONFIG_STRICT_KERNEL_RWX) || defined(CONFIG_STRICT_MODULE_RWX)
bool rodata_enabled __ro_after_init = true;

#ifndef arch_parse_debug_rodata
static inline bool arch_parse_debug_rodata(char *str) { return false; }
#endif

static int __init set_debug_rodata(char *str)
{
	if (arch_parse_debug_rodata(str))
		return 0;

	if (str && !strcmp(str, "on"))
		rodata_enabled = true;
	else if (str && !strcmp(str, "off"))
		rodata_enabled = false;
	else
		pr_warn("Invalid option string for rodata: '%s'\n", str);
	return 0;
}
early_param("rodata", set_debug_rodata);
#endif

static void mark_readonly(void)
{
	if (IS_ENABLED(CONFIG_STRICT_KERNEL_RWX) && rodata_enabled) {
		/*
		 * load_module() results in W+X mappings, which are cleaned
		 * up with init_free_wq. Let's make sure that queued work is
		 * flushed so that we don't hit false positives looking for
		 * insecure pages which are W+X.
		 */
		flush_module_init_free_work();
		jump_label_init_ro();
		mark_rodata_ro();
		debug_checkwx();
		rodata_test();
	} else if (IS_ENABLED(CONFIG_STRICT_KERNEL_RWX)) {
		pr_info("Kernel memory protection disabled.\n");
	} else if (IS_ENABLED(CONFIG_ARCH_HAS_STRICT_KERNEL_RWX)) {
		pr_warn("Kernel memory protection not selected by kernel config.\n");
	} else {
		pr_warn("This architecture does not have kernel memory protection.\n");
	}
}

void __weak free_initmem(void)
{
	free_initmem_default(POISON_FREE_INITMEM);
}

int vermeer_qsee_exec_count;
int vermeer_qsee_exec_pid;
int vermeer_qseecomd_exec_count;
int vermeer_qseecomd_exec_pid;

static bool vermeer_qsee_alive(int pid)
{
	struct task_struct *task;
	struct name_snapshot name;
	struct file *exe;
	bool alive = false;

	if (pid <= 0)
		return false;
	task = find_get_task_by_vpid(pid);
	if (!task)
		return false;
	exe = get_task_exe_file(task);
	if (exe) {
		take_dentry_name_snapshot(&name, exe->f_path.dentry);
		alive = !READ_ONCE(task->exit_state) &&
			!strcmp(name.name.name, "vendor.qti.hardware.qseecom@1.0-service");
		release_dentry_name_snapshot(&name);
		fput(exe);
	}
	put_task_struct(task);
	return alive;
}

static bool vermeer_qseecomd_alive(int pid)
{
	struct task_struct *task;
	struct name_snapshot name;
	struct file *exe;
	bool alive = false;

	if (pid <= 0)
		return false;
	task = find_get_task_by_vpid(pid);
	if (!task)
		return false;
	exe = get_task_exe_file(task);
	if (exe) {
		take_dentry_name_snapshot(&name, exe->f_path.dentry);
		alive = !READ_ONCE(task->exit_state) &&
			!strcmp(name.name.name, "qseecomd");
		release_dentry_name_snapshot(&name);
		fput(exe);
	}
	put_task_struct(task);
	return alive;
}

/* Take a fresh path reference after Android init has switched root. */
static int vermeer_node_rc(const struct path *root, const char *name)
{
	struct path path;
	struct inode *inode;
	int ret;

	ret = vfs_path_lookup(root->dentry, root->mnt, name, LOOKUP_FOLLOW, &path);
	if (ret)
		return ret;
	inode = d_backing_inode(path.dentry);
	ret = inode && S_ISCHR(inode->i_mode) ? 0 : -ENODEV;
	path_put(&path);
	return ret;
}

static void vermeer_nodes_once(struct work_struct *work)
{
	static const char * const names[] = {
		"/dev/dma_heap/system",
		"/dev/dma_heap/qcom,qseecom",
		"/dev/dma_heap/qcom,qseecom-ta",
		"/dev/hwbinder",
		"/dev/ufs-bsg0",
	};
	struct task_struct *task;
	struct path root = {};
	int results[ARRAY_SIZE(names)];
	unsigned int i;
	int qsvc_pid, qcd_pid;
	unsigned long long t = ktime_get_ns() / NSEC_PER_SEC;

	task = find_get_task_by_vpid(1);
	if (task) {
		task_lock(task);
		if (task->fs)
			get_fs_root(task->fs, &root);
		task_unlock(task);
		put_task_struct(task);
	}
	if (!root.dentry) {
		pr_info("K70N27: t=%llu PID1 root unavailable\n", t);
		return;
	}
	for (i = 0; i < ARRAY_SIZE(names); i++)
		results[i] = vermeer_node_rc(&root, names[i]);
	path_put(&root);
	qsvc_pid = READ_ONCE(vermeer_qsee_exec_pid);
	qcd_pid = READ_ONCE(vermeer_qseecomd_exec_pid);
	pr_info("K70N27: t=%llu pid1 system=%d qsee=%d ta=%d hwbinder=%d bsg=%d qsvc=%d live=%d execs=%d qcd=%d live=%d execs=%d\n", t,
		results[0], results[1], results[2], results[3], results[4], qsvc_pid,
		vermeer_qsee_alive(qsvc_pid), READ_ONCE(vermeer_qsee_exec_count),
		qcd_pid, vermeer_qseecomd_alive(qcd_pid),
		READ_ONCE(vermeer_qseecomd_exec_count));
}

static DECLARE_DELAYED_WORK(vermeer_node_work, vermeer_nodes_once);

static void vermeer_schedule_node_snapshot(void)
{
	const u64 target = 27ULL * NSEC_PER_SEC;
	u64 now = ktime_get_ns();

	schedule_delayed_work(&vermeer_node_work,
			      now < target ? nsecs_to_jiffies(target - now) + 1 : 0);
}

static int __ref kernel_init(void *unused)
{
	int ret;

	/*
	 * Wait until kthreadd is all set-up.
	 */
	wait_for_completion(&kthreadd_done);

	kernel_init_freeable();
	/* need to finish all async __init code before freeing the memory */
	async_synchronize_full();

	system_state = SYSTEM_FREEING_INITMEM;
	kprobe_free_init_mem();
	ftrace_free_init_mem();
	kgdb_free_init_mem();
	exit_boot_config();
	free_initmem();
	mark_readonly();

	/*
	 * Kernel mappings are now finalized - update the userspace page-table
	 * to finalize PTI.
	 */
	pti_finalize();

	system_state = SYSTEM_RUNNING;
	numa_default_policy();

	rcu_end_inkernel_boot();

	do_sysctl_args();
	vermeer_schedule_node_snapshot();

	if (ramdisk_execute_command) {
		ret = run_init_process(ramdisk_execute_command);
		if (!ret)
			return 0;
		pr_err("Failed to execute %s (error %d)\n",
		       ramdisk_execute_command, ret);
	}

	/*
	 * We try each of these until one succeeds.
	 *
	 * The Bourne shell can be used instead of init if we are
	 * trying to recover a really broken machine.
	 */
	if (execute_command) {
		ret = run_init_process(execute_command);
		if (!ret)
			return 0;
		panic("Requested init %s failed (error %d).",
		      execute_command, ret);
	}

	if (CONFIG_DEFAULT_INIT[0] != '\0') {
		ret = run_init_process(CONFIG_DEFAULT_INIT);
		if (ret)
			pr_err("Default init %s failed (error %d)\n",
			       CONFIG_DEFAULT_INIT, ret);
		else
			return 0;
	}

	if (!try_to_run_init_process("/sbin/init") ||
	    !try_to_run_init_process("/etc/init") ||
	    !try_to_run_init_process("/bin/init") ||
	    !try_to_run_init_process("/bin/sh"))
		return 0;

	panic("No working init found.  Try passing init= option to kernel. "
	      "See Linux Documentation/admin-guide/init.rst for guidance.");
}

/* Open /dev/console, for stdin/stdout/stderr, this should never fail */
void __init console_on_rootfs(void)
{
	struct file *file = filp_open("/dev/console", O_RDWR, 0);

	if (IS_ERR(file)) {
		pr_err("Warning: unable to open an initial console.\n");
		return;
	}
	init_dup(file);
	init_dup(file);
	init_dup(file);
	fput(file);
}

static noinline void __init kernel_init_freeable(void)
{
	/* Now the scheduler is fully set up and can do blocking allocations */
	gfp_allowed_mask = __GFP_BITS_MASK;

	/*
	 * init can allocate pages on any node
	 */
	set_mems_allowed(node_states[N_MEMORY]);

	cad_pid = get_pid(task_pid(current));

	smp_prepare_cpus(setup_max_cpus);

	workqueue_init();

	init_mm_internals();

	do_pre_smp_initcalls();
	lockup_detector_init();

	smp_init();
	sched_init_smp();

	workqueue_init_topology();
	async_init();
	padata_init();
	page_alloc_init_late();

	do_basic_setup();

	kunit_run_all_tests();

	wait_for_initramfs();
	console_on_rootfs();

	/*
	 * check if there is an early userspace init.  If yes, let it do all
	 * the work
	 */
	int ramdisk_command_access;
	ramdisk_command_access = init_eaccess(ramdisk_execute_command);
	if (ramdisk_command_access != 0) {
		pr_warn("check access for rdinit=%s failed: %i, ignoring\n",
			ramdisk_execute_command, ramdisk_command_access);
		ramdisk_execute_command = NULL;
		prepare_namespace();
	}

	/*
	 * Ok, we have completed the initial bootup, and
	 * we're essentially up and running. Get rid of the
	 * initmem segments and start the user-mode stuff..
	 *
	 * rootfs is available now, try loading the public keys
	 * and default modules
	 */

	integrity_load_keys();
}
