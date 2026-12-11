#ifndef __SMCINVOKE_COMPAT_QSEECOM_KERNEL_H
#define __SMCINVOKE_COMPAT_QSEECOM_KERNEL_H
#include <linux/types.h>

static inline int qseecom_process_listener_from_smcinvoke(uint32_t *result,
		u64 *response_type, unsigned int *data)
{
	return -EOPNOTSUPP;
}
#endif
