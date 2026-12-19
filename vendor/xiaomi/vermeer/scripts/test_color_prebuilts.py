# SPDX-License-Identifier: GPL-2.0-only
"""Host tests for Vermeer Composer3 and DisplayFeature color-temperature prebuilts."""
import hashlib
from pathlib import Path
import struct
import tempfile
import unittest

import overlay


class ColorPrebuiltsTest(unittest.TestCase):
    def test_composer3_unsigned_color_wheel_branch(self):
        path = overlay.BOARD / "prebuilts/composer3-service"
        data = path.read_bytes()
        self.assertEqual(data[:6], b"\x7fELF\x02\x01")
        self.assertEqual(data[16:20], b"\x03\0\xb7\0")
        self.assertIn(b"android.hardware.graphics.composer3.IComposer\0", data)
        self.assertEqual(hashlib.sha256(data).hexdigest(), overlay.COMPOSER3_SHA256)
        # HyperOS Settings encodes custom color wheel values as 0xFFRRGGBB (negative int32).
        # Ensure ct_level < 4 uses unsigned b.lo instead of signed b.lt so RGB unpacking runs.
        cmp_insn, branch_insn = struct.unpack_from("<II", data, 0x28744)
        self.assertEqual(cmp_insn, 0x7100111F)  # cmp w8, #4
        self.assertEqual(branch_insn, 0x540003C3)  # b.lo +0x78

    def test_displayfeature_preserves_negative_color_wheel_ct(self):
        path = overlay.BOARD / "prebuilts/displayfeature-service"
        data = path.read_bytes()
        self.assertEqual(data[:6], b"\x7fELF\x02\x01")
        self.assertEqual(data[16:20], b"\x03\0\xb7\0")
        self.assertIn(b"vendor.xiaomi.hardware.displayfeature@1.0.so\0", data)
        self.assertEqual(hashlib.sha256(data).hexdigest(), overlay.DISPLAYFEATURE_SHA256)
        # IDisplayFeature::setFeature(mode=0/1/2) must store negative 0xFFRRGGBB ct_level.
        expected = {
            0x49C4: 0x1400001F,  # mode==2: b 0x5a40
            0x4A3C: 0xD503201F,  # mode==0: nop (fall through to store ct_level)
            0x4A6C: 0x17FFFFF5,  # mode==1: b 0x5a40
        }
        for offset, word in expected.items():
            with self.subTest(offset=hex(offset)):
                self.assertEqual(struct.unpack_from("<I", data, offset)[0], word)

    def test_install_prebuilt_service_validates_and_preserves_inode(self):
        c3 = overlay.BOARD / "prebuilts/composer3-service"
        df = overlay.BOARD / "prebuilts/displayfeature-service"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for src, name, marker, rel, digest, label in (
                (c3, "composer3-service", b"android.hardware.graphics.composer3.IComposer\0",
                 "prebuilts/composer3-service", overlay.COMPOSER3_SHA256, "Composer3"),
                (df, "displayfeature-service", b"vendor.xiaomi.hardware.displayfeature@1.0.so\0",
                 "prebuilts/displayfeature-service", overlay.DISPLAYFEATURE_SHA256, "DisplayFeature"),
            ):
                target = root / name
                target.write_bytes(b"placeholder")
                orig_ino = target.stat().st_ino
                overlay.install_prebuilt_service(root, src, name, marker, rel, digest, label)
                self.assertEqual(target.stat().st_ino, orig_ino)
                self.assertEqual(target.read_bytes(), src.read_bytes())

                with self.assertRaisesRegex(ValueError, f"Unexpected bundled {label} digest"):
                    overlay.install_prebuilt_service(root, src, name, marker, rel, "0" * 64, label)

            bad = root / "not-an-elf"
            bad.write_bytes(b"not elf")
            with self.assertRaisesRegex(ValueError, "expected an arm64 Android DisplayFeature PIE"):
                overlay.install_prebuilt_service(
                    root, bad, "displayfeature-service",
                    b"vendor.xiaomi.hardware.displayfeature@1.0.so\0",
                    "prebuilts/displayfeature-service", overlay.DISPLAYFEATURE_SHA256,
                    "DisplayFeature",
                )

            missing_root = root / "empty"
            missing_root.mkdir()
            with self.assertRaisesRegex(ValueError, "Missing DisplayFeature service in overlay"):
                overlay.install_prebuilt_service(
                    missing_root, df, "displayfeature-service",
                    b"vendor.xiaomi.hardware.displayfeature@1.0.so\0",
                    "prebuilts/displayfeature-service", overlay.DISPLAYFEATURE_SHA256,
                    "DisplayFeature",
                )


class PanelN11ColorDriverTest(unittest.TestCase):
    def test_n11_auto_gamma_and_32pulse_em_cycle_sequences(self):
        panel_src = (
            overlay.BOARD.parent.parent.parent
            / "drivers/gpu/drm/panel/panel-xiaomi-vermeer-n11.c"
        ).read_text(encoding="utf-8")

        # Stock DTBO entry 53 thresholds and Novatek DCS payloads.
        expected_snippets = (
            "#define VERMEER_N11_3840PWM_DBV_THRESH\t0x62",
            "#define VERMEER_N11_BL_MIN_LEVEL\t0x19",
            "{ 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x02 }",
            "{ 0xcc, 0x00 }",
            "{ 0xf0, 0x55, 0xaa, 0x52, 0x08, 0x00 }",
            "{ 0x6f, 0x11 }",
            "{ 0xb2, 0x1f, 0x3f, 0x5f, 0x17, 0x03, 0x00, 0x00 }",
            "{ 0xb2, 0x0f, 0x2f, 0x4f, 0x0b, 0x03, 0x00, 0x00 }",
            "{ 0x51, 0x00, 0x62 }",
            "{ 0x51, 0x00, 0x63 }",
        )
        for snippet in expected_snippets:
            with self.subTest(snippet=snippet):
                self.assertIn(snippet, panel_src)

        # Refresh-rate switch must schedule auto-update-gamma restoration (cc 00).
        apply_rr = panel_src.split("static int vermeer_n11_apply_refresh_rate(", 1)[1].split(
            "\n}\n", 1
        )[0]
        self.assertIn("ctx->gamma_update_pending = true;", apply_rr)
        self.assertIn("mod_delayed_work(system_wq, &ctx->gamma_work,", apply_rr)

        # Backlight path must flush auto-gamma, update EM cycle, then write 0x51.
        send_bl = panel_src.split("static int vermeer_n11_send_bl(", 1)[1].split(
            "\n}\n", 1
        )[0]
        idx_gamma = send_bl.index("vermeer_n11_flush_gamma_update_locked(ctx)")
        idx_em = send_bl.index("vermeer_n11_send_em_cycle_locked(ctx, brightness)")
        idx_51 = send_bl.index("mipi_dsi_dcs_set_display_brightness_large(dsi, brightness)")
        self.assertLess(idx_gamma, idx_em)
        self.assertLess(idx_em, idx_51)
        self.assertNotIn("0x53, 0x20", send_bl)

        # LHBM exit must restore EM cycle matching current DBV.
        lhbm_fn = panel_src.split("static int vermeer_n11_send_lhbm_locked(", 1)[1].split(
            "\n}\n", 1
        )[0]
        self.assertIn(
            "vermeer_n11_send_em_cycle_no51_locked(ctx,\n\t\t\t\tbl <= VERMEER_N11_3840PWM_DBV_THRESH);",
            lhbm_fn,
        )

        # Lifecycle teardown must cancel gamma_work cleanly.
        for fn_name in (
            "vermeer_n11_disable(",
            "vermeer_n11_unprepare(",
            "vermeer_n11_remove(",
        ):
            body = panel_src.split(fn_name, 1)[1].split("\n}\n", 1)[0]
            with self.subTest(fn=fn_name):
                self.assertIn("cancel_delayed_work_sync(&ctx->gamma_work);", body)


if __name__ == "__main__":
    unittest.main()
