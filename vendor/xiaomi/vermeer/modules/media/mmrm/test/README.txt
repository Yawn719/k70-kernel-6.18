MMRM platform tests
===================

Read the repository root AGENTS.md and vendor/xiaomi/vermeer/README.zh-CN.md
before changing this code. These Qualcomm tests are separate from the 15
release modules. The shipped resource manager is msm-mmrm.ko. The test
module mmrm_test_module.ko is excluded from the Vermeer release overlay.

Scope
-----
Kbuild combines mmrm_test.c and mmrm_test_internal.c when CONFIG_MSM_MMRM
is set. The driver matches qcom,msm-mmrm-test and selects test data by SoC
ID. The original Lahaina case checks clock clients. Waipio and Kailua also
exercise concurrent clients and voltage corners. Check the target's device
tree, clock tables and SoC ID before interpreting results. No Vermeer runtime
result is implied by the presence of this source.

Harness behavior
----------------
run.sh changes to the script directory and executes mmrm_test.sh. The latter
accepts no arguments. Any option, including --help, prints usage and exits
with status 1. It chooses /data/kernel-tests/modules if that directory exists,
otherwise /kernel-tests/modules/lib/modules/$(uname -r)/extra.

The script loads the test module, looks for it in lsmod and attempts to remove
it when found. It changes live kernel state and may affect multimedia clocks.
Use only on a designated test device with approval for module testing. Do not
run it as a host check or as part of normal image generation.

A missing lsmod entry can still produce a success exit. Driver registration
can also succeed without probing a matching node. Verify the probe, individual
client results, kernel messages and final unload state before reporting a pass.
