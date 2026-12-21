// SPDX-License-Identifier: GPL-2.0-only
/*
 * Vermeer secured CPU subsystem guest. Adapted from Qualcomm guestvm_loader.c
 * (OnePlusOSS/android_kernel_oneplus_sm8550, 0d8983c498c4).
 * Copyright (c) 2020-2021, The Linux Foundation. All rights reserved.
 */
#include <crypto/sha2.h>
#include <linux/auxiliary_bus.h>
#include <linux/completion.h>
#include <linux/elf.h>
#include <linux/firmware.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/kthread.h>
#include <linux/unaligned.h>
#include <linux/vermeer_gunyah.h>
#include <linux/of_address.h>
#include <linux/soc/qcom/mdt_loader.h>
#include <clocksource/arm_arch_timer.h>

#include "../../../virt/gunyah/rsc_mgr.h"
#include "guest_log.h"
#include "cpusys_device.h"

#define CPUSYS_BASE	0x80a00000
#define CPUSYS_VMID	0x32
#define CPUSYS_PAS	0x23
#define CPUSYS_MDT	"cpusys_vm.mdt"
#define VM_ALLOC_VMID	0x56000001
#define VM_SET_TIME_BASE 0x56000030

/* One immutable RM and one reserved guest per boot. RM calls can outlive
 * the sysfs writer, so keep all state in the built-in driver.
 */
static struct gunyah_rm *rm;
static DECLARE_COMPLETION(ready);
static DECLARE_COMPLETION(done);
static DECLARE_COMPLETION(reset_done);
enum boot_state { IDLE, PREPARING, STARTING, ABANDONED };
static atomic_t requested = ATOMIC_INIT(IDLE);
static int result;
enum guest_state { DISARMED, WAIT_AUTH, WAIT_READY, GUEST_READY, GUEST_FAILED, WAIT_RESET, RESET_OK };
static atomic_t guest_state = ATOMIC_INIT(DISARMED);

#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
/* Keep the first failing operation across cleanup and early log rollover. */
static const char *phase = "idle";
static int vm_status = -1, os_status = -1, app_status = -1;
static const char *event_phase = "none";
static int shutdown_rc = -ENODATA, dealloc_rc = -ENODATA;
static bool finished, writer_timeout;
static struct task_struct *guest_worker;
static const char *cleanup_phase;
static size_t metadata_offset, metadata_size;
static const char *readback = "none";
static const char *auth_log = "none";
static const char *rm_log = "none";
static int query_rc = -ENODATA, query_vm = -1, query_os = -1, query_app = -1;

struct guest_reply {
	u32 id, error;
	size_t size;
};

static struct guest_reply boot_reply, cleanup_reply;

/* Called synchronously in the sender. Keep only the last reply in each
 * phase, never request data, handles or authentication material.
 */
void vermeer_guest_reply(u32 id, u32 error, size_t size)
{
	struct guest_reply *reply;

	if (current != READ_ONCE(guest_worker))
		return;
	reply = cleanup_phase == NULL ? &boot_reply : &cleanup_reply;
	WRITE_ONCE(reply->id, id);
	WRITE_ONCE(reply->error, error);
	WRITE_ONCE(reply->size, size);
}

static void guest_cleanup(const char *name)
{
	WRITE_ONCE(cleanup_phase, name);
}

static void guest_metadata(size_t offset, size_t length)
{
	WRITE_ONCE(metadata_offset, offset);
	WRITE_ONCE(metadata_size, length);
}

static void guest_phase(const char *name)
{
	WRITE_ONCE(phase, name);
}

/* OS4 VM_GET_STATUS returns a four-byte status without a VMID prefix. */
static void query_guest_status(void)
{
	__le32 req = cpu_to_le32(CPUSYS_VMID);
	u8 *reply = NULL;
	size_t size;
	int ret;

	ret = gunyah_rm_call(rm, VERMEER_VM_GET_STATUS, &req, sizeof(req),
			     (void **)&reply, &size);
	if (!ret) {
		if (size != 4 || !reply) {
			ret = -EPROTO;
		} else {
			WRITE_ONCE(query_vm, reply[0]);
			WRITE_ONCE(query_os, reply[1]);
			WRITE_ONCE(query_app, get_unaligned_le16(reply + 2));
		}
		kfree(reply);
	}
	if (!ret && query_vm == GUNYAH_RM_VM_STATUS_INIT_FAILED &&
	    !strcmp(auth_log, "absent"))
		WRITE_ONCE(rm_log, vermeer_guest_log_query(rm));
	smp_store_release(&query_rc, ret);
}

static ssize_t boot_status_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	bool ended = smp_load_acquire(&finished);
	int status = smp_load_acquire(&query_rc);
	const char *cleanup = READ_ONCE(cleanup_phase);

	return sysfs_emit(buf, "stage=%s done=%d rc=%d vm_status=%d writer_timeout=%d rm_log=%s "
			  "event_stage=%s os_status=%d app_status=%d shutdown_rc=%d dealloc_rc=%d "
			  "mdt_offset=%zx mdt_size=%zu rpc=%08x rm_error=%08x reply_size=%zu "
			  "cleanup=%s cleanup_rpc=%08x cleanup_error=%08x cleanup_size=%zu readback=%s auth_log=%s "
			  "query_rc=%d query_vm=%d query_os=%d query_app=%d\n",
			  READ_ONCE(phase), ended, ended ? result : -EINPROGRESS,
			  READ_ONCE(vm_status), READ_ONCE(writer_timeout), READ_ONCE(rm_log),
			  READ_ONCE(event_phase), READ_ONCE(os_status), READ_ONCE(app_status),
			  READ_ONCE(shutdown_rc), READ_ONCE(dealloc_rc),
			  READ_ONCE(metadata_offset), READ_ONCE(metadata_size),
			  READ_ONCE(boot_reply.id), READ_ONCE(boot_reply.error),
			  READ_ONCE(boot_reply.size), cleanup ?: "none",
			  READ_ONCE(cleanup_reply.id), READ_ONCE(cleanup_reply.error),
			  READ_ONCE(cleanup_reply.size), READ_ONCE(readback),
			  READ_ONCE(auth_log), status, READ_ONCE(query_vm),
			  READ_ONCE(query_os), READ_ONCE(query_app));
}
static struct kobj_attribute boot_status = __ATTR(boot_status, 0400, boot_status_show, NULL);
#else
static inline void guest_phase(const char *name) { }
static inline void guest_cleanup(const char *name) { }
static inline void guest_metadata(size_t offset, size_t length) { }
#endif

static int vm_event(struct notifier_block *nb, unsigned long event, void *data)
{
	const struct gunyah_rm_vm_status_payload *msg = data;
	struct gunyah_rm_vm_status_payload exit = {};
	int state;

	if (event == GUNYAH_RM_NOTIFICATION_VM_EXITED && data) {
		const struct gunyah_rm_vm_exited_payload *payload = data;

		exit.vmid = payload->vmid;
		exit.vm_status = GUNYAH_RM_VM_STATUS_EXITED;
		msg = &exit;
	} else if (event != GUNYAH_RM_NOTIFICATION_VM_STATUS) {
		return NOTIFY_DONE;
	}
	if (!msg || le16_to_cpu(msg->vmid) != CPUSYS_VMID)
		return NOTIFY_DONE;

	/* Cleanup notifications must not overwrite the original failure. */
	state = atomic_read(&guest_state);
	if (state == WAIT_RESET) {
		if (msg->vm_status == GUNYAH_RM_VM_STATUS_RESET ||
		    msg->vm_status == GUNYAH_RM_VM_STATUS_RESET_FAILED) {
			atomic_set(&guest_state, msg->vm_status == GUNYAH_RM_VM_STATUS_RESET ?
				   RESET_OK : GUEST_FAILED);
			complete(&reset_done);
		}
		return NOTIFY_DONE;
	}
	if (state != WAIT_AUTH && state != WAIT_READY && state != GUEST_READY)
		return NOTIFY_DONE;
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	WRITE_ONCE(event_phase, READ_ONCE(phase));
	WRITE_ONCE(vm_status, msg->vm_status);
	WRITE_ONCE(os_status, msg->os_status);
	WRITE_ONCE(app_status, le16_to_cpu(msg->app_status));
#endif
	switch (msg->vm_status) {
	case GUNYAH_RM_VM_STATUS_READY:
		if (state == WAIT_READY &&
		    atomic_cmpxchg(&guest_state, WAIT_READY, GUEST_READY) == WAIT_READY)
			complete(&ready);
		break;
	case GUNYAH_RM_VM_STATUS_INIT_FAILED:
	case GUNYAH_RM_VM_STATUS_EXITED:
	case GUNYAH_RM_VM_STATUS_RESETTING:
	case GUNYAH_RM_VM_STATUS_RESET:
	case GUNYAH_RM_VM_STATUS_RESET_FAILED:
		cpusys_guest_exited();
		/* Authentication may finish concurrently with this notification. */
		if (state == WAIT_AUTH) {
			state = atomic_cmpxchg(&guest_state, WAIT_AUTH, GUEST_FAILED);
			if (state != WAIT_READY)
				break;
		}
		if (atomic_cmpxchg(&guest_state, state, GUEST_FAILED) == state)
			complete(&ready);
		break;
	}
	return NOTIFY_DONE;
}

static struct notifier_block vm_nb = { .notifier_call = vm_event };

static bool guest_region(struct resource *res)
{
	struct device_node *np __free(device_node) =
		of_find_node_by_path("/reserved-memory/cpusys-vm-region@80a00000");

	return np && of_device_is_available(np) && of_property_read_bool(np, "no-map") &&
	       !of_address_to_resource(np, 0, res) && res->start == CPUSYS_BASE &&
	       resource_size(res) == SZ_4M;
}

static int load_guest(struct device *dev, bool *pas_initialized)
{
	struct qcom_scm_pas_metadata metadata = {};
	const struct firmware *fw;
	struct resource res;
	void *base;
	int ret;

	guest_phase("region");
	if (!guest_region(&res))
		return -ENODEV;
	guest_phase("firmware");
	ret = request_firmware(&fw, CPUSYS_MDT, dev);
	if (ret) {
		dev_err(dev, "cpusys_vm: firmware request failed (%d)\n", ret);
		return ret;
	}
	guest_phase("map");
	base = memremap(res.start, SZ_4M, MEMREMAP_WC);
	if (!base) {
		ret = -ENOMEM;
		goto release;
	}
	/* Keep the DMA metadata alive through authentication, as in qcom_q6v5_pas.
	 * Track PAS ownership separately from loading the split segments.
	 */
	guest_phase("pas_init");
	ret = qcom_mdt_pas_init(dev, fw, CPUSYS_MDT, CPUSYS_PAS, res.start, &metadata);
	if (ret)
		goto unmap;
	*pas_initialized = true;
	guest_phase("mdt");
	ret = qcom_mdt_load_no_init(dev, fw, CPUSYS_MDT, base, res.start, SZ_4M, NULL);
	if (ret) {
		dev_err(dev, "cpusys_vm: MDT load failed (%d)\n", ret);
		goto unmap;
	}

	/*
	 * Publish the WC segment writes before handing the image to PAS.
	 * Keep the mapping until secure firmware finishes authentication.
	 */
	guest_phase("auth");
	atomic_set(&guest_state, WAIT_READY);
	wmb();
	ret = qcom_scm_pas_auth_and_reset(CPUSYS_PAS);
	if (ret)
		dev_err(dev, "cpusys_vm: PAS authentication failed (%d)\n", ret);
unmap:
	qcom_scm_pas_metadata_release(&metadata);
	memunmap(base);
release:
	release_firmware(fw);
	return ret;
}

static void set_time_base(void)
{
	struct {
		__le16 vmid, reserved;
		__le64 ns, counter;
	} __packed req = { .vmid = cpu_to_le16(CPUSYS_VMID) };
	unsigned long flags;
	int ret;

	local_irq_save(flags);
	req.ns = cpu_to_le64(ktime_get_real_ns());
	req.counter = cpu_to_le64(arch_timer_read_counter());
	local_irq_restore(flags);
	ret = gunyah_rm_call(rm, VM_SET_TIME_BASE, &req, sizeof(req), NULL, NULL);
	if (ret)
		pr_warn("cpusys_vm: time base unavailable (%d)\n", ret);
}

/*
 * OS4 gunyah.ko uses the secure loader even for cpusys_vm. The signed MDT
 * metadata goes at the page-aligned end of the same parcel as the segments.
 * Only RM performs authentication on this path. Never try both loaders.
 */
struct guest_image {
	struct gunyah_rm_mem_parcel parcel;
	struct gunyah_rm_mem_acl_entry acl;
	struct gunyah_rm_mem_entry mem;
	u64 owners;
	bool assigned, lent, configured, uncertain_lend;
};

#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
/* OS4 split MDT has four ELF32 program headers and a v7 hash segment.
 * Use fixed ranges only while HLOS owns the mapping. These checks compare
 * copies, never establish trust or substitute for RM authentication.
 */
static const char *check_staged_image(const u8 *base, const u8 *metadata, size_t length)
{
	const struct elf32_hdr *ehdr = (const void *)metadata;
	const struct elf32_phdr *phdr = (const void *)(ehdr + 1);
	const size_t header = sizeof(*ehdr) + 4 * sizeof(*phdr);
	const u8 *hashes;
	u8 digest[SHA384_DIGEST_SIZE];

	if (memcmp(base + SZ_4M - ALIGN(length, SZ_4K), metadata, length))
		return "metadata";
	if (length != header + 16320 || ehdr->e_phoff != sizeof(*ehdr) ||
	    ehdr->e_phnum != 4 || ehdr->e_phentsize != sizeof(*phdr) ||
	    phdr[0].p_filesz != header || phdr[3].p_filesz != 16320 ||
	    phdr[1].p_paddr != CPUSYS_BASE || phdr[1].p_filesz != 0x7e000 ||
	    phdr[2].p_paddr != CPUSYS_BASE + SZ_2M || phdr[2].p_filesz != 0x120d ||
	    get_unaligned_le32(metadata + header + 4) != 7)
		return "unknown";

	/* v7 header and metadata occupy 512 bytes before the digest table. */
	hashes = metadata + header + 512;
	sha384(metadata, header, digest);
	if (memcmp(digest, hashes, sizeof(digest)))
		return "header";
	sha384(base, 0x7e000, digest);
	if (memcmp(digest, hashes + sizeof(digest), sizeof(digest)))
		return "b01";
	sha384(base + SZ_2M, 0x120d, digest);
	if (memcmp(digest, hashes + 2 * sizeof(digest), sizeof(digest)))
		return "b02";
	return "match";
}
#endif

static int stage_image(struct device *dev, const struct resource *res,
		       size_t *offset, size_t *length)
{
	const struct firmware *fw;
	void *metadata, *base;
	int ret;

	guest_phase("firmware");
	ret = request_firmware(&fw, CPUSYS_MDT, dev);
	if (ret)
		return ret;
	guest_phase("metadata");
	metadata = qcom_mdt_read_metadata(fw, length, CPUSYS_MDT, dev);
	if (IS_ERR(metadata)) {
		ret = PTR_ERR(metadata);
		goto release;
	}
	if (!*length || *length > SZ_4M - SZ_4K) {
		ret = -EINVAL;
		goto free_metadata;
	}
	*offset = SZ_4M - ALIGN(*length, SZ_4K);
	guest_metadata(*offset, *length);
	guest_phase("map");
	base = memremap(res->start, SZ_4M, MEMREMAP_WC);
	if (!base) {
		ret = -ENOMEM;
		goto free_metadata;
	}

	/* The parcel includes gaps and page padding outside the signed data. */
	memset(base, 0, SZ_4M);
	/* Stage metadata first and bound segment writes to the prefix. */
	memcpy(base + *offset, metadata, *length);
	guest_phase("mdt");
	ret = qcom_mdt_load_no_init(dev, fw, CPUSYS_MDT, base, res->start, *offset, NULL);
	if (!ret) {
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
		guest_phase("readback");
		mb();
		WRITE_ONCE(readback, check_staged_image(base, metadata, *length));
#endif
		/* Publish WC writes before transferring ownership to the guest. */
		wmb();
	}
	memunmap(base);
free_metadata:
	kfree(metadata);
release:
	release_firmware(fw);
	return ret;
}

static int assign_image(struct guest_image *image, bool to_guest)
{
	struct qcom_scm_vmperm dst = {
		.vmid = to_guest ? CPUSYS_VMID : QCOM_SCM_VMID_HLOS,
		.perm = QCOM_SCM_PERM_RWX,
	};

	if (to_guest)
		image->owners = BIT_ULL(QCOM_SCM_VMID_HLOS);
	return qcom_scm_assign_mem(CPUSYS_BASE, SZ_4M, &image->owners, &dst, 1);
}

static int load_rm_guest(struct device *dev, struct guest_image *image)
{
	struct gunyah_rm_vm_authenticate_param_entry auth = {
		.param_type = GUNYAH_VM_AUTH_PARAM_PAS_ID,
		.param = CPUSYS_PAS,
	};
	struct gunyah_rm_mem_parcel *parcel = &image->parcel;
	struct resource res;
	size_t offset, length;
	int ret;

	guest_phase("region");
	if (!guest_region(&res))
		return -ENODEV;
	/* This legacy transport has no SCM platform hooks. Never assign twice. */
	if (IS_ENABLED(CONFIG_GUNYAH_QCOM_PLATFORM))
		return -EOPNOTSUPP;
	ret = stage_image(dev, &res, &offset, &length);
	if (ret)
		return ret;
	if (atomic_read(&requested) != PREPARING)
		return -ECANCELED;

	image->acl.vmid = cpu_to_le16(CPUSYS_VMID);
	image->acl.perms = GUNYAH_RM_ACL_R | GUNYAH_RM_ACL_W | GUNYAH_RM_ACL_X;
	image->mem.phys_addr = cpu_to_le64(res.start);
	image->mem.size = cpu_to_le64(SZ_4M);
	parcel->mem_type = GUNYAH_RM_MEM_TYPE_NORMAL;
	parcel->mem_handle = GUNYAH_MEM_HANDLE_INVAL;
	parcel->n_acl_entries = 1;
	parcel->acl_entries = &image->acl;
	parcel->n_mem_entries = 1;
	parcel->mem_entries = &image->mem;

	guest_phase("assign");
	ret = assign_image(image, true);
	if (ret)
		return ret;
	image->assigned = true;
	guest_phase("lend");
	ret = gunyah_rm_mem_share(rm, parcel);
	if (ret) {
		/* A malformed success may have transferred ownership. */
		image->uncertain_lend = ret == -EPROTO;
		return ret;
	}
	image->lent = true;
	if (atomic_read(&requested) != PREPARING)
		return -ECANCELED;
	guest_phase("configure");
	atomic_set(&guest_state, WAIT_AUTH);
	ret = gunyah_rm_vm_configure(rm, CPUSYS_VMID, GUNYAH_RM_VM_AUTH_QCOM_TRUSTED_VM,
				     parcel->mem_handle, offset, length, 0, 0);
	/* A non-empty success still requires reset before reclaim. */
	image->configured = !ret || ret == -EPROTO;
	if (ret)
		return ret;
	if (atomic_read(&requested) != PREPARING)
		return -ECANCELED;
	if (atomic_read(&guest_state) != WAIT_AUTH)
		return -EIO;
	guest_phase("auth");
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	vermeer_guest_log_begin();
#endif
	ret = gunyah_rm_vm_authenticate(rm, CPUSYS_VMID, 1, &auth);
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	WRITE_ONCE(auth_log, vermeer_guest_log_end());
#endif
	if (ret)
		return ret;
	if (atomic_read(&requested) != PREPARING)
		return -ECANCELED;
	if (atomic_cmpxchg(&guest_state, WAIT_AUTH, WAIT_READY) != WAIT_AUTH)
		return -EIO;
	guest_phase("init");
	return gunyah_rm_vm_init(rm, CPUSYS_VMID);
}

/* Never restore host ownership unless RM has released the entire parcel. */
static int release_rm_guest(struct guest_image *image)
{
	int ret;

	if (image->uncertain_lend) {
		guest_cleanup("retain");
		return -EPROTO;
	}
	if (image->configured) {
		guest_cleanup("reset");
		atomic_set(&guest_state, WAIT_RESET);
		ret = gunyah_rm_vm_reset(rm, CPUSYS_VMID);
		if (ret)
			return ret;
		if (!wait_for_completion_timeout(&reset_done, msecs_to_jiffies(1000)))
			return -ETIMEDOUT;
		if (atomic_read(&guest_state) != RESET_OK)
			return -EIO;
	}
	if (image->lent) {
		guest_cleanup("reclaim");
		ret = gunyah_rm_mem_reclaim(rm, &image->parcel);
		if (ret)
			return ret;
	}
	if (!image->assigned)
		return 0;
	guest_cleanup("restore");
	return assign_image(image, false);
}

/* OS4 can acknowledge a reservation with no payload or return a VMID.
 * Never lend to, or deallocate, an unconfirmed or substituted guest.
 */
static int alloc_legacy_vmid(void)
{
	__le32 req = cpu_to_le32(CPUSYS_VMID);
	void *reply = NULL;
	size_t size;
	int ret;

	ret = gunyah_rm_call(rm, VM_ALLOC_VMID, &req, sizeof(req), &reply, &size);
	if (ret)
		return ret;
	if (size && (size != sizeof(req) || get_unaligned_le32(reply) != CPUSYS_VMID)) {
		guest_phase("vmid_reply");
		ret = -EPROTO;
	}
	kfree(reply);
	return ret;
}

static int start_guest(void *unused)
{
	struct gunyah_rm_hyp_resources *resources = NULL;
	struct device *dev = gunyah_rm_get(rm);
	struct guest_image image = {};
	bool use_rm = vermeer_legacy_rm();
	bool pas_initialized = false;
	int ret, cleanup;

#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	WRITE_ONCE(guest_worker, current);
#endif
	guest_phase("notifier");
	ret = gunyah_rm_notifier_register(rm, &vm_nb);
	if (ret)
		goto out;
	guest_phase("vmid");
	ret = use_rm ? alloc_legacy_vmid() : gunyah_rm_alloc_vmid(rm, CPUSYS_VMID);
	if (ret)
		goto unregister;
	if (atomic_read(&requested) != PREPARING) {
		ret = -ETIMEDOUT;
		goto dealloc;
	}
	ret = use_rm ? load_rm_guest(dev, &image) : load_guest(dev, &pas_initialized);
	if (ret)
		goto shutdown;
	guest_phase("ready");
	if (!wait_for_completion_timeout(&ready, msecs_to_jiffies(3000))) {
		ret = -ETIMEDOUT;
		goto shutdown;
	}
	if (atomic_read(&guest_state) != GUEST_READY) {
		ret = -EIO;
		goto shutdown;
	}
	guest_phase("resources");
	ret = gunyah_rm_get_hyp_resources(rm, CPUSYS_VMID, &resources);
	if (ret)
		goto shutdown;
	kfree(resources);
	if (use_rm) {
		guest_phase("vcpu");
		ret = cpusys_wait_run();
		if (ret)
			goto shutdown;
	}
	guest_phase("time_base");
	set_time_base();
	/* Never initiate a late start after the caller abandoned preparation. */
	guest_phase("commit");
	if (atomic_cmpxchg(&requested, PREPARING, STARTING) != PREPARING ||
	    atomic_read(&guest_state) != GUEST_READY) {
		ret = -ECANCELED;
		goto shutdown;
	}
	guest_phase("start");
	ret = gunyah_rm_vm_start(rm, CPUSYS_VMID);
	if (!ret)
		goto unregister;
shutdown:
	if (use_rm) {
		if (!image.assigned)
			goto dealloc;
		cleanup = release_rm_guest(&image);
	} else {
		if (!pas_initialized)
			goto dealloc;
		guest_cleanup("pas_shutdown");
		cleanup = qcom_scm_pas_shutdown(CPUSYS_PAS);
	}
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	WRITE_ONCE(shutdown_rc, cleanup);
#endif
	if (cleanup) {
		pr_err("cpusys_vm: guest cleanup failed (%d), retaining VMID\n", cleanup);
		goto unregister;
	}
dealloc:
	guest_cleanup("dealloc");
	cleanup = gunyah_rm_dealloc_vmid(rm, CPUSYS_VMID);
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	WRITE_ONCE(dealloc_rc, cleanup);
#endif
	if (cleanup)
		pr_err("cpusys_vm: VMID deallocation failed (%d)\n", cleanup);
unregister:
	/* The pinned guest's control vCPU waits on the exit notification. */
	if (ret || !use_rm)
		gunyah_rm_notifier_unregister(rm, &vm_nb);
out:
	if (ret)
		pr_err("cpusys_vm: secure start failed (%d)\n", ret);
	else
		pr_info("cpusys_vm: RM accepted secure start\n");
	result = ret;
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	WRITE_ONCE(guest_worker, NULL);
	if (use_rm && boot_reply.id == 0x5600000a && boot_reply.error == 8 &&
	    shutdown_rc == -EOPNOTSUPP && cleanup_reply.id == 0x56000006)
		WRITE_ONCE(query_rc, -EINPROGRESS);
	smp_store_release(&finished, true);
#endif
	if (use_rm)
		cpusys_boot_complete(ret);
	complete(&done);
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	if (READ_ONCE(query_rc) == -EINPROGRESS)
		query_guest_status();
#endif
	gunyah_rm_put(rm);
	return 0;
}

void cpusys_abandon(void)
{
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	WRITE_ONCE(writer_timeout, true);
#endif
	atomic_cmpxchg(&requested, PREPARING, ABANDONED);
}

int cpusys_prepare(void)
{
	struct task_struct *task;

	if (atomic_cmpxchg(&requested, IDLE, PREPARING))
		return -EALREADY;
	task = kthread_run(start_guest, NULL, "cpusys_vm");
	if (IS_ERR(task)) {
		atomic_set(&requested, IDLE);
		return PTR_ERR(task);
	}
	return 0;
}

static ssize_t boot_guestvm_store(struct kobject *kobj, struct kobj_attribute *attr,
				  const char *buf, size_t count)
{
	int ret;
	bool boot;

	if (!uid_eq(current_euid(), GLOBAL_ROOT_UID))
		return -EPERM;
	if (memchr(buf, 0, count) || kstrtobool(buf, &boot) || !boot)
		return -EINVAL;
	ret = cpusys_prepare();
	if (ret)
		return ret;
	if (!wait_for_completion_timeout(&done, msecs_to_jiffies(5000))) {
		cpusys_abandon();
		return -ETIMEDOUT;
	}
	return result ? result : count;
}

static struct kobj_attribute boot_guestvm =
	__ATTR(boot_guestvm, 0220, NULL, boot_guestvm_store);

static int cpusys_probe(struct auxiliary_device *adev, const struct auxiliary_device_id *id)
{
	struct kobject *dir;
	struct resource res;
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return -ENODEV;
	if (!qcom_scm_is_available())
		return -EPROBE_DEFER;
	/*
	 * PIL PAS_IS_SUPPORTED is an optional query. Like the SM8550 guest
	 * loader, require the reserved region here and authenticate the MDT
	 * through SCM on every launch. A failed authentication stops boot.
	 */
	if (!guest_region(&res))
		return dev_err_probe(&adev->dev, -EINVAL, "invalid cpusys_vm region\n");
	rm = dev_get_platdata(&adev->dev);
	if (!rm)
		return dev_err_probe(&adev->dev, -EINVAL, "missing resource manager\n");
	dir = kobject_create_and_add("load_guestvm_cpusys_vm", kernel_kobj);
	if (!dir)
		return -ENOMEM;
	/* Never expose two launch paths for the same reserved memory. */
	if (vermeer_legacy_rm())
		ret = cpusys_device_register();
	else
		ret = sysfs_create_file(dir, &boot_guestvm.attr);
	if (ret) {
		kobject_put(dir);
		return dev_err_probe(&adev->dev, ret, "cpusys_vm registration failed\n");
	}
#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
	if (sysfs_create_file(dir, &boot_status.attr))
		dev_warn(&adev->dev, "cpusys_vm: boot status unavailable\n");
#endif
	dev_info(&adev->dev, "cpusys_vm: secure loader registered\n");
	return 0;
}

static const struct auxiliary_device_id cpusys_ids[] = {
	{ .name = "gunyah_rsc_mgr.gh_rm_core" },
	{}
};

/* Both the RM and this driver are built in. No userspace unbind. */
static struct auxiliary_driver cpusys_driver = {
	.driver.suppress_bind_attrs = true,
	.probe = cpusys_probe,
	.id_table = cpusys_ids,
};

static int __init cpusys_init(void)
{
	return auxiliary_driver_register(&cpusys_driver);
}
late_initcall(cpusys_init);
