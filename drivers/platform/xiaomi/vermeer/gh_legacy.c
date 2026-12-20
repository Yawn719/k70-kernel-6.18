// SPDX-License-Identifier: GPL-2.0-only
/* OS4 gh_ctrl and gh_msgq use the pre-SMCCC Gunyah message queue ABI. */
#include <linux/arm-smccc.h>
#include <linux/gunyah.h>
#include <linux/vermeer_gunyah.h>
#include <asm/virt.h>

void vermeer_gh_identify(u64, u64, u64, u64, struct arm_smccc_res *);
void vermeer_gh_send(u64, size_t, const void *, u64, struct arm_smccc_res *);
void vermeer_gh_recv(u64, void *, size_t, u64, struct arm_smccc_res *);

static bool legacy_uid(const struct arm_smccc_res *id)
{
	return id->a0 == 0x19bd54bd && id->a1 == 0x0b37571b &&
	       id->a2 == 0x946f609b && id->a3 == 0x54539de6;
}

bool __init vermeer_gh_probe(void)
{
	struct arm_smccc_res res;

	if (!vermeer_legacy_rm() || is_kernel_in_hyp_mode())
		return false;
	/* Only issue legacy HVCs on a matching hypervisor, never on DT alone. */
	arm_smccc_1_1_smc(ARM_SMCCC_VENDOR_HYP_CALL_UID_FUNC_ID, &res);
	if (!legacy_uid(&res)) {
		pr_warn("Vermeer: legacy Gunyah UID not recognized\n");
		return false;
	}
	vermeer_gh_identify(0, 0, 0, 0, &res);
	if (FIELD_GET(GUNYAH_API_INFO_API_VERSION_MASK, res.a0) != GUNYAH_API_V1) {
		pr_warn("Vermeer: unsupported legacy Gunyah API\n");
		return false;
	}
	pr_info("Vermeer: legacy Gunyah v1 resource manager\n");
	return true;
}

int vermeer_gh_tx(u64 cap, size_t size, const void *buf, u64 flags, bool *ready)
{
	struct arm_smccc_res res;

	vermeer_gh_send(cap, size, buf, flags, &res);
	*ready = !res.a0 && res.a1;
	return res.a0;
}

int vermeer_gh_rx(u64 cap, void *buf, size_t size, size_t *len, bool *ready)
{
	struct arm_smccc_res res;

	vermeer_gh_recv(cap, buf, size, 0, &res);
	if (res.a0)
		return res.a0;
	if (res.a1 > size)
		return GUNYAH_ERROR_ARG_SIZE;
	*len = res.a1;
	*ready = !!res.a2;
	return GUNYAH_ERROR_OK;
}
