// SPDX-License-Identifier: GPL-2.0-only
/*
 * Downstream SM8550 adsprpc character device bridge for Vermeer ADSP/CDSP.
 *
 * Exposes /dev/adsprpc-smd and /dev/adsprpc-smd-secure and translates the
 * stock OS4.0.2.0 libcdsprpc.so ioctl ABI onto the mainline FastRPC CDSP
 * channel (domain 3) and ADSP channel (domain 0, e.g. CamX sensorspd direct
 * channel). MDSP/SDSP remain rejected with -ENODEV.
 */
#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <uapi/misc/fastrpc.h>

#include "../../../misc/fastrpc_vermeer_compat.h"
#include "adsprpc_compat_abi.h"

#define VERMEER_ADSPRPC_PROC_ATTR_MASK \
	(FASTRPC_MODE_DEBUG | FASTRPC_MODE_PTRACE | FASTRPC_MODE_CRC | \
	 FASTRPC_MODE_UNSIGNED_MODULE | FASTRPC_MODE_ADAPTIVE_QOS | \
	 FASTRPC_MODE_SYSTEM_PROCESS | FASTRPC_MODE_PRIVILEGED)

/* OS4 also maps ADD_PAGES by fd. Only fall back when no allocated
 * buffer matched. Preserve transport errors and the retryable mapping.
 */
static int fastrpc_compat_mmap_fd(struct fastrpc_user *fl, struct fastrpc_req_mmap *req)
{
	if (req->flags != ADSPRPC_MMAP_ADD_PAGES || req->fd <= 0 || !req->size)
		return -EINVAL;
	return fastrpc_compat_map_pages(fl, req);
}

static int fastrpc_compat_munmap(struct fastrpc_user *fl, const struct fastrpc_req_munmap *req)
{
	bool missing = false;
	int ret = fastrpc_compat_unmap_buffer(fl, req, &missing);

	if (!missing)
		return ret;
	return fastrpc_compat_unmap_pages(fl, req);
}

struct vermeer_adsprpc_file {
	struct mutex lock;
	struct fastrpc_user *fl;
	bool secure;
	bool domain_selected;
	u32 domain;
	u32 mode;
};

static DEFINE_MUTEX(vermeer_rpc_lock);
static struct fastrpc_channel_ctx *vermeer_adsp_cctx;
static struct fastrpc_channel_ctx *vermeer_cdsp_cctx;

static struct fastrpc_channel_ctx **vermeer_adsprpc_domain_slot(u32 domain)
{
	switch (domain) {
	case ADSPRPC_DOMAIN_ADSP:
		return &vermeer_adsp_cctx;
	case ADSPRPC_DOMAIN_CDSP:
		return &vermeer_cdsp_cctx;
	default:
		return NULL;
	}
}

void vermeer_adsprpc_adsp_probe(struct fastrpc_channel_ctx *cctx)
{
	mutex_lock(&vermeer_rpc_lock);
	vermeer_adsp_cctx = cctx;
	mutex_unlock(&vermeer_rpc_lock);
	pr_info("vermeer-adsprpc: ADSP FastRPC channel attached\n");
}

void vermeer_adsprpc_adsp_remove(struct fastrpc_channel_ctx *cctx)
{
	mutex_lock(&vermeer_rpc_lock);
	if (vermeer_adsp_cctx == cctx)
		vermeer_adsp_cctx = NULL;
	mutex_unlock(&vermeer_rpc_lock);
	pr_info("vermeer-adsprpc: ADSP FastRPC channel detached\n");
}

void vermeer_adsprpc_cdsp_probe(struct fastrpc_channel_ctx *cctx)
{
	mutex_lock(&vermeer_rpc_lock);
	vermeer_cdsp_cctx = cctx;
	mutex_unlock(&vermeer_rpc_lock);
	pr_info("vermeer-adsprpc: CDSP FastRPC channel attached\n");
}

void vermeer_adsprpc_cdsp_remove(struct fastrpc_channel_ctx *cctx)
{
	mutex_lock(&vermeer_rpc_lock);
	if (vermeer_cdsp_cctx == cctx)
		vermeer_cdsp_cctx = NULL;
	mutex_unlock(&vermeer_rpc_lock);
	pr_info("vermeer-adsprpc: CDSP FastRPC channel detached\n");
}

#ifdef CONFIG_XIAOMI_VERMEER_DEBUG
void vermeer_adsprpc_snapshot(const char *phase, u32 seq)
{
	struct vermeer_rpc_stats stats = {};
	int ret = -EBUSY;

	if (mutex_trylock(&vermeer_rpc_lock)) {
		ret = vermeer_cdsp_cctx ? 0 : -ENODEV;
		if (!ret)
			fastrpc_compat_snapshot(vermeer_cdsp_cctx, &stats);
		mutex_unlock(&vermeer_rpc_lock);
	}
	pr_info("K70CDSPRPC: seq=%u phase=%s ret=%d waiting=%u clients=%#x release=%u first=%#x/%#x\n",
		seq, phase, ret, stats.waiting, stats.clients, stats.release,
		stats.handle, stats.sc);
}
#endif

static bool vermeer_adsprpc_domain_present(u32 domain)
{
	struct fastrpc_channel_ctx **slot;
	bool ready = false;

	slot = vermeer_adsprpc_domain_slot(domain);
	if (!slot)
		return false;

	mutex_lock(&vermeer_rpc_lock);
	ready = *slot && fastrpc_compat_channel_ready(*slot);
	mutex_unlock(&vermeer_rpc_lock);
	return ready;
}

static int vermeer_adsprpc_select_domain(struct vermeer_adsprpc_file *fctx,
					 u32 domain)
{
	if (!adsprpc_domain_is_supported(domain) ||
	    !vermeer_adsprpc_domain_present(domain))
		return -ENODEV;

	mutex_lock(&fctx->lock);
	if ((fctx->domain_selected || fctx->fl) && fctx->domain != domain) {
		mutex_unlock(&fctx->lock);
		return -EINVAL;
	}
	fctx->domain = domain;
	fctx->domain_selected = true;
	mutex_unlock(&fctx->lock);
	return 0;
}

static int vermeer_adsprpc_ensure_user(struct vermeer_adsprpc_file *fctx,
				       struct fastrpc_user **out)
{
	struct fastrpc_channel_ctx **slot;
	struct fastrpc_user *fl;
	u32 domain;

	mutex_lock(&fctx->lock);
	domain = fctx->domain_selected ? fctx->domain : ADSPRPC_DOMAIN_CDSP;
	if (!adsprpc_domain_is_supported(domain)) {
		mutex_unlock(&fctx->lock);
		return -ENODEV;
	}
	if (fctx->fl) {
		*out = fctx->fl;
		mutex_unlock(&fctx->lock);
		return 0;
	}

	slot = vermeer_adsprpc_domain_slot(domain);
	if (!slot) {
		mutex_unlock(&fctx->lock);
		return -ENODEV;
	}

	mutex_lock(&vermeer_rpc_lock);
	if (!*slot || !fastrpc_compat_channel_ready(*slot)) {
		mutex_unlock(&vermeer_rpc_lock);
		mutex_unlock(&fctx->lock);
		return -ENODEV;
	}
	fl = fastrpc_compat_open_user(*slot, fctx->secure,
				      slot == &vermeer_cdsp_cctx &&
				      of_machine_is_compatible("xiaomi,vermeer"));
	mutex_unlock(&vermeer_rpc_lock);

	if (IS_ERR(fl)) {
		mutex_unlock(&fctx->lock);
		return PTR_ERR(fl);
	}

	fctx->domain = domain;
	fctx->domain_selected = true;
	fctx->fl = fl;
	*out = fl;
	mutex_unlock(&fctx->lock);
	return 0;
}

static int vermeer_adsprpc_do_invoke(struct vermeer_adsprpc_file *fctx,
				     const struct adsprpc_ioctl_invoke *inv,
				     u64 fds_ptr)
{
	struct fastrpc_user *fl;
	struct adsprpc_remote_arg *pra = NULL;
	struct fastrpc_invoke_args *args = NULL;
	s32 *fds = NULL;
	u32 nscalars = ADSPRPC_SCALARS_LENGTH(inv->sc);
	u32 i;
	int ret;

	ret = vermeer_adsprpc_ensure_user(fctx, &fl);
	if (ret)
		return ret;

	if (nscalars) {
		if (!inv->pra)
			return -EINVAL;

		pra = kcalloc(nscalars, sizeof(*pra), GFP_KERNEL);
		if (!pra)
			return -ENOMEM;

		if (copy_from_user(pra, u64_to_user_ptr(inv->pra),
				   nscalars * sizeof(*pra))) {
			ret = -EFAULT;
			goto out;
		}

		if (fds_ptr) {
			fds = kcalloc(nscalars, sizeof(*fds), GFP_KERNEL);
			if (!fds) {
				ret = -ENOMEM;
				goto out;
			}
			if (copy_from_user(fds, u64_to_user_ptr(fds_ptr),
					   nscalars * sizeof(*fds))) {
				ret = -EFAULT;
				goto out;
			}
		}

		args = kcalloc(nscalars, sizeof(*args), GFP_KERNEL);
		if (!args) {
			ret = -ENOMEM;
			goto out;
		}

		/*
		 * Downstream invoke attrs (NOVA=1, NON_COHERENT=2, COHERENT=4,
		 * KEEP_MAP=8, NOFLUSH=0x20, NOINVALIDATE=0x40) do not share
		 * bit positions with mainline FASTRPC_ATTR_SECUREMAP (1).
		 * Always zero args[i].attr so NOVA never triggers SCM assign.
		 */
		for (i = 0; i < nscalars; i++) {
			args[i].ptr = pra[i].pv;
			args[i].length = pra[i].len;
			args[i].fd = fds ? fds[i] : -1;
			args[i].attr = 0;
		}
	}

	ret = fastrpc_compat_invoke(fl, inv->handle, inv->sc, args);
out:
	kfree(args);
	kfree(fds);
	kfree(pra);
	return ret;
}

static int vermeer_adsprpc_do_init(struct vermeer_adsprpc_file *fctx,
				   const struct adsprpc_ioctl_init *init,
				   u32 attrs, u32 siglen)
{
	struct fastrpc_init_create kinit = { 0 };
	struct fastrpc_user *fl;
	void *file_buf = NULL;
	s32 filefd;
	int ret;

	ret = vermeer_adsprpc_ensure_user(fctx, &fl);
	if (ret)
		return ret;

	switch (init->flags) {
	case ADSPRPC_INIT_ATTACH:
		return fastrpc_compat_init_attach(fl, 0);
	case ADSPRPC_INIT_ATTACH_SNS:
		return fastrpc_compat_init_attach(fl, 2);
	case ADSPRPC_INIT_CREATE_STATIC:
		return -EOPNOTSUPP;
	case ADSPRPC_INIT_CREATE:
		break;
	default:
		return -EINVAL;
	}

	filefd = adsprpc_sanitize_filefd(init->filefd);
	if (!adsprpc_init_file_valid(init->filelen, filefd, init->file))
		return -EINVAL;

	kinit.filelen = (u32)init->filelen;
	kinit.filefd = filefd;
	kinit.attrs = attrs & VERMEER_ADSPRPC_PROC_ATTR_MASK;
	kinit.siglen = siglen;
	kinit.file = init->file;

	/*
	 * Mainline fastrpc_init_create_process() invokes with kernel=true, so
	 * fastrpc_get_args() memcpy()s args[2].ptr when filefd == 0. Stage the
	 * ELF in a kernel buffer here to avoid reading a user pointer directly
	 * under PAN.
	 */
	if (kinit.filelen && !kinit.filefd) {
		file_buf = kvmalloc(kinit.filelen, GFP_KERNEL);
		if (!file_buf)
			return -ENOMEM;
		if (copy_from_user(file_buf, u64_to_user_ptr(init->file),
				   kinit.filelen)) {
			kvfree(file_buf);
			return -EFAULT;
		}
		kinit.file = (u64)(uintptr_t)file_buf;
	}

	ret = fastrpc_compat_init_create(fl, &kinit);
	kvfree(file_buf);
	return ret;
}

static int vermeer_adsprpc_do_mmap(struct vermeer_adsprpc_file *fctx,
				   char __user *argp)
{
	struct adsprpc_ioctl_mmap req;
	struct fastrpc_user *fl;
	int ret;

	if (copy_from_user(&req, argp, sizeof(req)))
		return -EFAULT;

	ret = vermeer_adsprpc_ensure_user(fctx, &fl);
	if (ret)
		return ret;

	if (req.flags == ADSPRPC_MMAP_ADD_PAGES) {
		struct fastrpc_req_mmap mreq = {
			.fd = req.fd,
			.flags = req.flags,
			.vaddrin = req.vaddrin,
			.size = req.size,
		};

		if (req.fd > 0)
			ret = fastrpc_compat_mmap_fd(fl, &mreq);
		else
			ret = fastrpc_compat_mmap(fl, &mreq);
		if (ret)
			return ret;
		req.vaddrout = mreq.vaddrout;
	} else if (req.fd > 0 && req.size) {
		struct fastrpc_mem_map mreq = {
			.fd = req.fd,
			.flags = req.flags,
			.vaddrin = req.vaddrin,
			.length = req.size,
			.attrs = 0,
		};

		ret = fastrpc_compat_mem_map(fl, &mreq);
		if (ret)
			return ret;
		req.vaddrout = mreq.vaddrout;
	} else {
		return -EINVAL;
	}

	if (copy_to_user(argp, &req, sizeof(req))) {
		if (req.flags == ADSPRPC_MMAP_ADD_PAGES) {
			struct fastrpc_req_munmap ureq = {
				.vaddrout = req.vaddrout,
				.size = req.size,
			};

			fastrpc_compat_munmap(fl, &ureq);
		} else {
			struct fastrpc_mem_unmap ureq = {
				.fd = req.fd,
				.vaddr = req.vaddrout,
				.length = req.size,
			};

			fastrpc_compat_mem_unmap(fl, &ureq);
		}
		return -EFAULT;
	}

	return 0;
}

static int vermeer_adsprpc_do_munmap(struct vermeer_adsprpc_file *fctx,
				     char __user *argp)
{
	struct adsprpc_ioctl_munmap req;
	struct fastrpc_req_munmap ureq;
	struct fastrpc_user *fl;
	int ret;

	if (copy_from_user(&req, argp, sizeof(req)))
		return -EFAULT;

	ret = vermeer_adsprpc_ensure_user(fctx, &fl);
	if (ret)
		return ret;

	ureq.vaddrout = req.vaddrout;
	ureq.size = req.size;
	ret = fastrpc_compat_munmap(fl, &ureq);
	if (ret == -EINVAL) {
		struct fastrpc_mem_unmap mreq = {
			.fd = -1,
			.vaddr = req.vaddrout,
			.length = req.size,
		};

		ret = fastrpc_compat_mem_unmap(fl, &mreq);
	}
	return ret;
}

static int vermeer_adsprpc_do_munmap_fd(struct vermeer_adsprpc_file *fctx,
					char __user *argp)
{
	struct adsprpc_ioctl_munmap_fd req;
	struct fastrpc_mem_unmap mreq = { 0 };
	struct fastrpc_user *fl;
	int ret;

	if (copy_from_user(&req, argp, sizeof(req)))
		return -EFAULT;
	if (req.len < 0)
		return -EINVAL;

	ret = vermeer_adsprpc_ensure_user(fctx, &fl);
	if (ret)
		return ret;

	mreq.fd = req.fd;
	mreq.vaddr = req.va;
	mreq.length = (u64)req.len;
	return fastrpc_compat_mem_unmap(fl, &mreq);
}

static int vermeer_adsprpc_do_mem_map(struct vermeer_adsprpc_file *fctx,
				      char __user *argp)
{
	struct adsprpc_ioctl_mem_map req;
	struct fastrpc_mem_map mreq = { 0 };
	struct fastrpc_user *fl;
	int ret;

	if (copy_from_user(&req, argp, sizeof(req)))
		return -EFAULT;
	if (req.fd < 0 || !req.length)
		return -EINVAL;

	ret = vermeer_adsprpc_ensure_user(fctx, &fl);
	if (ret)
		return ret;

	mreq.version = req.version;
	mreq.fd = req.fd;
	mreq.offset = req.offset;
	mreq.flags = req.flags;
	mreq.vaddrin = req.vaddrin;
	mreq.length = req.length;
	/* Non-secure CDSP has no VMID list; avoid triggering SCM assign. */
	mreq.attrs = 0;

	ret = fastrpc_compat_mem_map(fl, &mreq);
	if (ret)
		return ret;

	req.vaddrout = mreq.vaddrout;
	if (copy_to_user(argp, &req, sizeof(req))) {
		struct fastrpc_mem_unmap ureq = {
			.fd = req.fd,
			.vaddr = mreq.vaddrout,
			.length = req.length,
		};

		fastrpc_compat_mem_unmap(fl, &ureq);
		return -EFAULT;
	}
	return 0;
}

static int vermeer_adsprpc_do_mem_unmap(struct vermeer_adsprpc_file *fctx,
					char __user *argp)
{
	struct adsprpc_ioctl_mem_unmap req;
	struct fastrpc_mem_unmap mreq = { 0 };
	struct fastrpc_user *fl;
	int ret;

	if (copy_from_user(&req, argp, sizeof(req)))
		return -EFAULT;

	ret = vermeer_adsprpc_ensure_user(fctx, &fl);
	if (ret)
		return ret;

	mreq.vesion = req.version;
	mreq.fd = req.fd;
	mreq.vaddr = req.vaddr;
	mreq.length = req.length;
	return fastrpc_compat_mem_unmap(fl, &mreq);
}

static int vermeer_adsprpc_do_getinfo(struct vermeer_adsprpc_file *fctx,
				      char __user *argp)
{
	u32 domain;

	if (copy_from_user(&domain, argp, sizeof(domain)))
		return -EFAULT;
	return vermeer_adsprpc_select_domain(fctx, domain);
}

static int vermeer_adsprpc_do_get_dsp_cap(struct vermeer_adsprpc_file *fctx,
					  char __user *argp)
{
	struct adsprpc_ioctl_dsp_cap req;
	struct fastrpc_ioctl_capability cap = { 0 };
	struct fastrpc_user *fl;
	int ret;

	if (copy_from_user(&req, argp, sizeof(req)))
		return -EFAULT;
	if (req.attribute_id >= ADSPRPC_MAX_DSP_ATTRIBUTES)
		return -EINVAL;

	ret = vermeer_adsprpc_select_domain(fctx, req.domain);
	if (ret)
		return ret;

	ret = vermeer_adsprpc_ensure_user(fctx, &fl);
	if (ret)
		return ret;

	cap.attribute_id = req.attribute_id;
	ret = fastrpc_compat_get_dsp_info(fl, &cap);
	if (ret)
		return ret;

	req.capability = cap.capability;
	if (copy_to_user(argp, &req, sizeof(req)))
		return -EFAULT;
	return 0;
}

static int vermeer_adsprpc_do_get_dsp_info(struct vermeer_adsprpc_file *fctx,
					   char __user *argp)
{
	struct adsprpc_ioctl_dsp_info req;
	struct fastrpc_user *fl;
	u32 i;
	int ret;

	if (copy_from_user(&req, argp, sizeof(req)))
		return -EFAULT;

	ret = vermeer_adsprpc_select_domain(fctx, req.domain);
	if (ret)
		return ret;

	ret = vermeer_adsprpc_ensure_user(fctx, &fl);
	if (ret)
		return ret;

	for (i = 0; i < ARRAY_SIZE(req.dsp_caps); i++) {
		struct fastrpc_ioctl_capability cap = { .attribute_id = i };

		ret = fastrpc_compat_get_dsp_info(fl, &cap);
		if (ret)
			return ret;
		req.dsp_caps[i] = cap.capability;
	}

	if (copy_to_user(argp, &req, sizeof(req)))
		return -EFAULT;
	return 0;
}

static long vermeer_adsprpc_ioctl(struct file *file, unsigned int cmd,
				  unsigned long arg)
{
	struct vermeer_adsprpc_file *fctx = file->private_data;
	char __user *argp = (char __user *)arg;

	switch (cmd) {
	case ADSPRPC_IOCTL_INVOKE: {
		struct adsprpc_ioctl_invoke req;

		if (copy_from_user(&req, argp, sizeof(req)))
			return -EFAULT;
		return vermeer_adsprpc_do_invoke(fctx, &req, 0);
	}
	case ADSPRPC_IOCTL_INVOKE_FD: {
		struct adsprpc_ioctl_invoke_fd req;

		if (copy_from_user(&req, argp, sizeof(req)))
			return -EFAULT;
		return vermeer_adsprpc_do_invoke(fctx, &req.inv, req.fds);
	}
	case ADSPRPC_IOCTL_INVOKE_ATTRS: {
		struct adsprpc_ioctl_invoke_attrs req;

		if (copy_from_user(&req, argp, sizeof(req)))
			return -EFAULT;
		return vermeer_adsprpc_do_invoke(fctx, &req.inv, req.fds);
	}
	case ADSPRPC_IOCTL_INVOKE_CRC: {
		struct adsprpc_ioctl_invoke_crc req;

		if (copy_from_user(&req, argp, sizeof(req)))
			return -EFAULT;
		return vermeer_adsprpc_do_invoke(fctx, &req.inv, req.fds);
	}
	case ADSPRPC_IOCTL_INVOKE_PERF: {
		struct adsprpc_ioctl_invoke_perf req;

		if (copy_from_user(&req, argp, sizeof(req)))
			return -EFAULT;
		return vermeer_adsprpc_do_invoke(fctx, &req.inv, req.fds);
	}
	case ADSPRPC_IOCTL_INIT: {
		struct adsprpc_ioctl_init req;

		if (copy_from_user(&req, argp, sizeof(req)))
			return -EFAULT;
		return vermeer_adsprpc_do_init(fctx, &req, 0, 0);
	}
	case ADSPRPC_IOCTL_INIT_ATTRS: {
		struct adsprpc_ioctl_init_attrs req;

		if (copy_from_user(&req, argp, sizeof(req)))
			return -EFAULT;
		return vermeer_adsprpc_do_init(fctx, &req.init,
					       (u32)req.attrs, req.siglen);
	}
	case ADSPRPC_IOCTL_MMAP:
	case ADSPRPC_IOCTL_MMAP_64:
		return vermeer_adsprpc_do_mmap(fctx, argp);
	case ADSPRPC_IOCTL_MUNMAP:
	case ADSPRPC_IOCTL_MUNMAP_64:
		return vermeer_adsprpc_do_munmap(fctx, argp);
	case ADSPRPC_IOCTL_MUNMAP_FD:
		return vermeer_adsprpc_do_munmap_fd(fctx, argp);
	case ADSPRPC_IOCTL_MEM_MAP:
		return vermeer_adsprpc_do_mem_map(fctx, argp);
	case ADSPRPC_IOCTL_MEM_UNMAP:
		return vermeer_adsprpc_do_mem_unmap(fctx, argp);
	case ADSPRPC_IOCTL_GETINFO:
		return vermeer_adsprpc_do_getinfo(fctx, argp);
	case ADSPRPC_IOCTL_SETMODE:
		/* Downstream libcdsprpc.so passes the mode integer by value. */
		mutex_lock(&fctx->lock);
		fctx->mode = (u32)arg;
		mutex_unlock(&fctx->lock);
		return 0;
	case ADSPRPC_IOCTL_GET_DSP_INFO:
		return vermeer_adsprpc_do_get_dsp_info(fctx, argp);
	case ADSPRPC_IOCTL_GET_DSP_CAP:
		return vermeer_adsprpc_do_get_dsp_cap(fctx, argp);
	case ADSPRPC_IOCTL_GETPERF:
	case ADSPRPC_IOCTL_CONTROL:
	case ADSPRPC_IOCTL_INVOKE2:
	default:
		return -ENOTTY;
	}
}

static int vermeer_adsprpc_open_common(struct inode *inode, struct file *file,
				       bool secure)
{
	struct vermeer_adsprpc_file *fctx;

	fctx = kzalloc(sizeof(*fctx), GFP_KERNEL);
	if (!fctx)
		return -ENOMEM;

	mutex_init(&fctx->lock);
	fctx->secure = secure;
	file->private_data = fctx;
	return 0;
}

static int vermeer_adsprpc_open(struct inode *inode, struct file *file)
{
	return vermeer_adsprpc_open_common(inode, file, false);
}

static int vermeer_adsprpc_open_secure(struct inode *inode, struct file *file)
{
	return vermeer_adsprpc_open_common(inode, file, true);
}

static int vermeer_adsprpc_release(struct inode *inode, struct file *file)
{
	struct vermeer_adsprpc_file *fctx = file->private_data;

	if (!fctx)
		return 0;

	if (fctx->fl)
		fastrpc_compat_release_user(fctx->fl);

	mutex_destroy(&fctx->lock);
	kfree(fctx);
	file->private_data = NULL;
	return 0;
}

static const struct file_operations vermeer_adsprpc_fops = {
	.owner = THIS_MODULE,
	.open = vermeer_adsprpc_open,
	.release = vermeer_adsprpc_release,
	.unlocked_ioctl = vermeer_adsprpc_ioctl,
	.compat_ioctl = vermeer_adsprpc_ioctl,
};

static const struct file_operations vermeer_adsprpc_secure_fops = {
	.owner = THIS_MODULE,
	.open = vermeer_adsprpc_open_secure,
	.release = vermeer_adsprpc_release,
	.unlocked_ioctl = vermeer_adsprpc_ioctl,
	.compat_ioctl = vermeer_adsprpc_ioctl,
};

static struct miscdevice vermeer_adsprpc_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "adsprpc-smd",
	.mode = 0664,
	.fops = &vermeer_adsprpc_fops,
};

static struct miscdevice vermeer_adsprpc_secure_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "adsprpc-smd-secure",
	.mode = 0644,
	.fops = &vermeer_adsprpc_secure_fops,
};

static int __init vermeer_adsprpc_compat_init(void)
{
	int ret;

	ret = misc_register(&vermeer_adsprpc_dev);
	if (ret) {
		pr_err("vermeer-adsprpc: failed to register adsprpc-smd: %d\n",
		       ret);
		return ret;
	}

	ret = misc_register(&vermeer_adsprpc_secure_dev);
	if (ret) {
		pr_err("vermeer-adsprpc: failed to register adsprpc-smd-secure: %d\n",
		       ret);
		misc_deregister(&vermeer_adsprpc_dev);
		return ret;
	}

	return 0;
}
device_initcall(vermeer_adsprpc_compat_init);
