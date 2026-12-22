# SPDX-License-Identifier: GPL-2.0-only
"""Vermeer vendor module layout and non-blocking Kiwi startup."""
NAMES = ('wlan_firmware_service', 'cnss_plat_ipc_qmi_svc', 'cnss_utils',
         'cnss_prealloc', 'cnss_nl', 'cnss2', 'kiwi_v2')
HEADER = '#!/vendor/bin/sh\n'
LOADER = '''if [ "$1" = "vermeer-wlan" ]; then
  W=/second_stage_resources/vermeer-fstab/mnt/wlan_modules
  if [ "$0" = "/second_stage_resources/vermeer-fstab/mnt/vendor_modprobe.sh" ]; then
    set -- /skyward/vermeer-boot/busybox insmod
  else
    set -- /vendor/bin/insmod
  fi
  for w in %s; do
    echo "Vermeer WLAN loading $w"
    if output=$("$@" "$W/$w.ko" 2>&1); then
      [ -z "$output" ] || echo "$output"
    else
      rc=$?
      msg="Vermeer WLAN failed to load $w (exit $rc): $output"
      echo "$msg" >&2
      if [ "$1" = /vendor/bin/insmod ] && [ -x /system/bin/log ]; then
        /system/bin/log -p e -t vermeer-wlan "$msg" || :
      fi
      exit "$rc"
    fi
  done
  exit 0
fi
''' % ' '.join(NAMES)
SERVICE = '''
service vendor.vermeer-wlan /vendor/bin/vendor_modprobe.sh vermeer-wlan
    class late_start
    user root
    group root
    seclabel u:r:vendor_modprobe:s0
    disabled
    oneshot

on property:vendor.all.modules.ready=1%s
    start vendor.vermeer-wlan
'''


def group(module):
    family = module.parts[0]
    if family in ('platform', 'qcacld-3.0'):
        return 'wlan_modules'
    return 'ipa_modules' if family.startswith('ipa-') else 'camera_modules'


def configure_loader(script, rc, mode='ready'):
    if mode not in ('ready', 'late', 'off'):
        raise ValueError('WLAN_LOAD must be ready, late or off')
    if (not script.startswith(HEADER) or 'wlan_modules' in script or
            'vendor.vermeer-wlan' in rc or 'setprop vendor.all.modules.ready 1' not in script.splitlines()):
        raise ValueError('Unexpected vendor module loader')
    if mode != 'off':
        extra = ' && property:sys.boot_completed=1' if mode == 'late' else ''
        rc += SERVICE % extra
    return HEADER + LOADER + script[len(HEADER):], rc
