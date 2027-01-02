// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2016-2018, 2020-2021 The Linux Foundation. All rights reserved.
 * Copyright (C) 2013 Red Hat
 * Author: Rob Clark <robdclark@gmail.com>
 */

#include <linux/dma-buf.h>
#include <linux/vermeer_display.h>
#include "../../../gpu/drm/msm/msm_drv.h"

#define K70_VMID_CP_PIXEL		0x0a
#define K70_VMID_CP_CAMERA_PREVIEW	0x1d
#define K70_SDE_MAX_CRTCS		8

static DEFINE_MUTEX(k70_sde_sec_lock);
static bool k70_sde_sec_cam_active;
static u64 k70_sde_sec_cam_mask;
static u64 k70_sde_sec_cam_leaving[K70_SDE_MAX_CRTCS];
static u64 k70_sde_sec_pix_mask;
static u64 k70_sde_sec_pix_leaving[K70_SDE_MAX_CRTCS];
static const u32 k70_sde_sec_sids[] = { 0x2801, 0x2c01 };

/* Borrowed until the DPU teardown callback, serialized with attach. */
static struct device *secure_dev;
static struct iommu_domain *k70_sde_sec_domain;

/* Validate the entire scanout before publishing any plane to the DPU. */
int vermeer_sde_camera_iova(struct drm_gem_object **bos, int n, u64 *iova)
{
	int i;

	for (i = 0; i < n; i++) {
		struct drm_gem_object *obj = bos[i];
		phys_addr_t phys;

		if (!obj || !obj->import_attach)
			return -ERANGE;
		phys = k70_dmabuf_secure_phys(obj->import_attach->dmabuf);
		if (!phys || phys >= BIT_ULL(32) || obj->size > BIT_ULL(32) - phys)
			return -ERANGE;
		if (iova)
			iova[i] = phys;
	}
	return 0;
}

/* All planes share one translation mode and one security domain. */
int vermeer_sde_check_planes(struct drm_gem_object **bos, int n, bool *secure, bool *camera)
{
	int i;

	for (i = 0; i < n; i++) {
		struct dma_buf_attachment *attach = bos[i]->import_attach;
		bool protected = attach && k70_dmabuf_is_secure(attach->dmabuf);
		bool preview = protected && k70_dmabuf_is_secure_cam(attach->dmabuf);

		if (i && (protected != *secure || preview != *camera))
			return -EACCES;
		*secure = protected;
		*camera = preview;
	}
	return *camera ? vermeer_sde_camera_iova(bos, n, NULL) : 0;
}

void vermeer_sde_bind(struct device *dev)
{
	guard(mutex)(&k70_sde_sec_lock);
	secure_dev = dev;
	k70_sde_sec_domain = iommu_get_domain_for_dev(dev);
}

static int k70_sde_sec_cam_set_locked(bool enable)
{
	int ret, ret2;

	lockdep_assert_held(&k70_sde_sec_lock);
	if (!secure_dev)
		return -ENODEV;
	if (k70_sde_sec_cam_active == enable)
		return 0;

	if (enable) {
		ret = k70_arm_smmu_sid_switch(secure_dev, false);
		if (ret) {
			pr_err("K70SDE-SEC: sid_switch detach failed: %d\n", ret);
			return ret;
		}
		ret = k70_scm_mem_protect_sd_ctrl(K70_VMID_CP_CAMERA_PREVIEW,
						  k70_sde_sec_sids,
						  ARRAY_SIZE(k70_sde_sec_sids));
		if (ret) {
			pr_err("K70SDE-SEC: SD_CTRL(0x1d) failed: %d\n", ret);
			ret2 = k70_arm_smmu_sid_switch(secure_dev, true);
			if (ret2)
				pr_err("K70SDE-SEC: sid_switch rollback failed: %d\n", ret2);
			return ret;
		}
		WRITE_ONCE(k70_sde_sec_cam_active, true);
		pr_info("K70SDE-SEC: camera preview enabled\n");
		return 0;
	}

	ret = k70_scm_mem_protect_sd_ctrl(K70_VMID_CP_PIXEL,
					  k70_sde_sec_sids,
					  ARRAY_SIZE(k70_sde_sec_sids));
	ret2 = k70_arm_smmu_sid_switch(secure_dev, true);
	if (ret || ret2)
		pr_err("K70SDE-SEC: disable failed (scm=%d smmu=%d)\n", ret, ret2);
	else
		WRITE_ONCE(k70_sde_sec_cam_active, false);
	pr_info("K70SDE-SEC: camera preview disabled (scm=%d smmu=%d)\n", ret, ret2);
	return ret ? : ret2;
}

bool k70_sde_sec_cam_is_active(void)
{
	return READ_ONCE(k70_sde_sec_cam_active);
}

void k70_sde_sec_cam_prepare(struct drm_device *dev, struct drm_atomic_state *state)
{
	struct drm_plane *plane;
	struct drm_plane_state *old_state, *new_state;
	bool want_cam = false;
	int i;

	mutex_lock(&k70_sde_sec_lock);
	if (!secure_dev) {
		mutex_unlock(&k70_sde_sec_lock);
		return;
	}
	for_each_oldnew_plane_in_state(state, plane, old_state, new_state, i) {
		unsigned int idx = drm_plane_index(plane);
		u64 bit;
		bool old_sec, old_cam, new_sec, new_cam;

		if (idx >= 64)
			continue;
		bit = BIT_ULL(idx);
		old_sec = old_state->crtc && old_state->fb &&
			  msm_framebuffer_is_secure(old_state->fb);
		old_cam = old_sec && msm_framebuffer_is_secure_cam(old_state->fb);
		new_sec = new_state->crtc && new_state->fb &&
			  msm_framebuffer_is_secure(new_state->fb);
		new_cam = new_sec && msm_framebuffer_is_secure_cam(new_state->fb);

		if (new_cam) {
			k70_sde_sec_cam_mask |= bit;
			want_cam = true;
			if (new_state->crtc && drm_crtc_index(new_state->crtc) < K70_SDE_MAX_CRTCS)
				k70_sde_sec_cam_leaving[drm_crtc_index(new_state->crtc)] &= ~bit;
		} else if (old_cam && old_state->crtc &&
			   drm_crtc_index(old_state->crtc) < K70_SDE_MAX_CRTCS) {
			k70_sde_sec_cam_leaving[drm_crtc_index(old_state->crtc)] |= bit;
		}

		if (new_sec && !new_cam) {
			k70_sde_sec_pix_mask |= bit;
			if (new_state->crtc && drm_crtc_index(new_state->crtc) < K70_SDE_MAX_CRTCS)
				k70_sde_sec_pix_leaving[drm_crtc_index(new_state->crtc)] &= ~bit;
		} else if (old_sec && !old_cam && old_state->crtc &&
			   drm_crtc_index(old_state->crtc) < K70_SDE_MAX_CRTCS) {
			k70_sde_sec_pix_leaving[drm_crtc_index(old_state->crtc)] |= bit;
		}
	}

	if (want_cam && !k70_sde_sec_cam_active) {
		if (k70_sde_sec_pix_mask)
			pr_warn("K70SDE-SEC: deferring cam preview, CP_PIXEL active mask=0x%llx\n",
				k70_sde_sec_pix_mask);
		else
			k70_sde_sec_cam_set_locked(true);
	}
	mutex_unlock(&k70_sde_sec_lock);
}

void k70_sde_sec_cam_complete(struct drm_device *dev, unsigned int crtc_mask)
{
	int c;

	mutex_lock(&k70_sde_sec_lock);
	if (!secure_dev) {
		mutex_unlock(&k70_sde_sec_lock);
		return;
	}
	for (c = 0; c < K70_SDE_MAX_CRTCS; c++) {
		if (!(crtc_mask & BIT(c)))
			continue;
		if (k70_sde_sec_cam_leaving[c]) {
			k70_sde_sec_cam_mask &= ~k70_sde_sec_cam_leaving[c];
			k70_sde_sec_cam_leaving[c] = 0;
		}
		if (k70_sde_sec_pix_leaving[c]) {
			k70_sde_sec_pix_mask &= ~k70_sde_sec_pix_leaving[c];
			k70_sde_sec_pix_leaving[c] = 0;
		}
	}
	if (k70_sde_sec_cam_active && !k70_sde_sec_cam_mask)
		k70_sde_sec_cam_set_locked(false);
	mutex_unlock(&k70_sde_sec_lock);
}

void k70_sde_sec_cam_disable(void)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;

	mutex_lock(&k70_sde_sec_lock);
	k70_sde_sec_cam_mask = 0;
	memset(k70_sde_sec_cam_leaving, 0, sizeof(k70_sde_sec_cam_leaving));
	k70_sde_sec_pix_mask = 0;
	memset(k70_sde_sec_pix_leaving, 0, sizeof(k70_sde_sec_pix_leaving));
	if (k70_sde_sec_cam_active)
		k70_sde_sec_cam_set_locked(false);
	/* DPU drops the VM immediately after this callback returns. */
	secure_dev = NULL;
	k70_sde_sec_domain = NULL;
	mutex_unlock(&k70_sde_sec_lock);
}

int k70_sde_sec_attach(bool attach)
{
	int ret = 0;

	guard(mutex)(&k70_sde_sec_lock);
	if (!secure_dev || !k70_sde_sec_domain)
		return -ENODEV;
	if (attach)
		ret = iommu_attach_device(k70_sde_sec_domain, secure_dev);
	else
		iommu_detach_device(k70_sde_sec_domain, secure_dev);
	pr_info("K70SDE-SEC: sec_vm %s -> %d\n",
		attach ? "attach" : "detach", ret);
	return ret;
}
EXPORT_SYMBOL_GPL(k70_sde_sec_attach);
