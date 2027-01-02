# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the HCI socket limits and PAN forwarding rules."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]


class BluetoothPanTest(unittest.TestCase):
    def test_acl_and_pan_mss(self):
        src = (ROOT / "net/bluetooth/hci_sock.c").read_text()
        board = (ROOT / "drivers/platform/xiaomi/vermeer/compat.c").read_text()
        header = (ROOT / "include/net/bluetooth/hci.h").read_text()
        constants = "\n".join(re.findall(
            r"^#define HCI_(?:MAX_ACL_SIZE|MAX_FRAME_SIZE|ACLDATA_PKT)\s+.*$", header, re.M))
        bind = src.split("static int hci_sock_bind(", 1)[1].split("static int hci_sock_getname(", 1)[0]
        user = bind.split("case HCI_CHANNEL_USER:", 1)[1].split("break;", 1)[0]
        self.assertEqual(bind.count("vermeer_is_wcn7850_bt("), 1)
        send = src.split("static int hci_sock_sendmsg(", 1)[1]

        def section(text, start, end):
            i = text.index(start)
            return text[i:text.index(end, i)]

        code = (ROOT / "vendor/xiaomi/vermeer/scripts/test_bt_pan.c").read_text()
        xt = (ROOT / "net/netfilter/xt_TCPMSS.c").read_text()
        clamp = section(xt, "if (info->mss == XT_TCPMSS_CLAMP_PMTU)", "opt = (u_int8_t *)tcph;")
        parts = {
            "PAN_MSS": section(board, "u16 vermeer_pan_mss(", "\n}").rstrip() + "\n}",
            "CLAMP": clamp,
            "CONSTANTS": constants,
            "BOARD": section(board, "bool vermeer_is_wcn7850_bt(", "\n}").rstrip() + "\n}",
            "DETACH": section(bind, "if (IS_ENABLED(CONFIG_XIAOMI_VERMEER)", "write_lock("),
            "BIND": section(user, "if (!hci_pi(sk)->mtu", "/* Send event"),
            "DEFAULT": section(bind, "/* Default MTU", "sk->sk_state = BT_BOUND"),
            "LENGTH": section(send, "if (len < 4", "skb = bt_skb_sendmsg"),
            "RECHECK": section(send, "/* Recheck a full user frame", "switch (hci_pi"),
            "FRAME": section(send, "/* Only a full ACL frame", "/* No permission"),
        }
        for key, value in parts.items():
            code = code.replace("/* " + key + " */", value)
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "bt-pan"
            subprocess.run(["cc", "-std=gnu11", "-Wall", "-Werror", "-O2",
                            "-x", "c", "-", "-o", str(binary)], input=code,
                           text=True, check=True)
            subprocess.run([binary], check=True)
