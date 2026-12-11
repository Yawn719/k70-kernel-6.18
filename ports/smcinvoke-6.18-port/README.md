# smcinvoke 6.18 port (Vermeer / SM8550)

This directory is the in-tree driver source used for the 6.18 test image.
It was integrated as drivers/misc/smcinvoke with CONFIG_QCOM_SMCINVOKE=y.

Files:

- smcinvoke.c, smcinvoke.h, smcinvoke_object.h, IClientEnv.h,
  trace_smcinvoke.h: vendor driver from LineageOS
  android_kernel_xiaomi_sm8550-modules, branch lineage-24.0,
  qcom/opensource/securemsm-kernel/smcinvoke.
- compat.c, compat/, misc/, smcinvoke_compat.h: 6.18 shims for
  qcom_scm_qtee_*, coherent DMA, qtee_shmbridge and mem-buf.
- smcinvoke_dlkm.ko: optional out-of-tree build with the same vermagic;
  the test image uses the built-in driver instead.

To build in-tree:

1. Copy this directory to drivers/misc/smcinvoke.
2. Add to drivers/misc/Kconfig:
       source "drivers/misc/smcinvoke/Kconfig"
3. Add to drivers/misc/Makefile:
       obj-$(CONFIG_QCOM_SMCINVOKE) += smcinvoke/
4. Set CONFIG_QCOM_SMCINVOKE=y in the kernel config.
5. Build Image as usual.

Known differences from the 5.15 vendor module:

- qcom_scm_invoke_smc -> qcom_scm_qtee_invoke_smc
- qcom_scm_invoke_callback_response -> qcom_scm_qtee_callback_response
- qtee_shmbridge / mem-buf -> coherent DMA + stubs (shmbridge disabled)
- ADCI get_root_obj() is a stub (-EOPNOTSUPP)
- legacy SMC returns -EOPNOTSUPP
- qseecom kernel-client API (smcinvoke_kernel.c) is not compiled

See ../outputs/README-smcinvoke-port-zh.md for the full analysis.
