# SPDX-License-Identifier: GPL-2.0-only
"""Run the N11 driver transitions against a recording DSI host."""
import hashlib
from pathlib import Path
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
PANEL = HERE.parents[3] / "drivers/gpu/drm/panel"
# OS4.0.2.0.XNKCNXM DTBO 53 and 54, identical on all three N11 timings.
# Hash (LP flag, dtype, delay in ms, payload length, payload) for each sequence.
# NOLP and HLPM use DBV 252, HLPM alpha is patched to 0x1e2b as on 5.15.
EXPECTED = {
    "doze-lbm-nolp": "d16743f4555b135ad65681f8794e89b066679c5d247d9d4b63267afcb1caf973",
    "doze-hbm-nolp": "97454d4af29779d6a53b6cd1738cbb289477b273a1e8a0c2da99c2f6f6e0ef5a",
    "doze-lbm": "86b56beafd5711d0f14bb0039a77988b6f984112954fb02b5b2980200aa8c2f4",
    "doze-hbm": "e0f9162d8b3c2d0a8d057a0ef22affb2b6f7c2ab7788b57f5987692851cce51a",
    "local-hbm-off-to-llpm": "6ef795e572137fba4ef09c6d2732408868d1785f4fdec655eb90b153fbeb53f8",
    "local-hbm-off-to-hlpm": "30ed730930ec652087a339ff69a138b997195b7d7ba504b2f6c35011d5a0a4b2",
    "local-hbm-hlpm-white-110nit": "93387292eca81bdd4681bc067f2c0c3b5412ae83623afab6ca385a87fcd6ce44",
    "local-hbm-hlpm-white-1000nit": "081c0b904aa6a6e3fdb9ef600f7da18b250406361a9c2f5a97e232badad14829",
    "nolp": "2e73dba777e11afa6fd8bc691553cc23f48189410fedc24dd0448fe40a92db63",
}


class N11DozeTest(unittest.TestCase):
    def test_ambient_overlay(self):
        import overlay

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            hal = root / "displayfeature-service"
            hal.write_bytes(b"display")
            hal.chmod(0o755)
            client = root / "client"
            client.write_bytes(b"sensor")
            overlay.install_aod(root, client)
            target = root / "vermeer-aod"
            self.assertEqual(target.read_bytes(), client.read_bytes())
            self.assertEqual(target.stat().st_mode, hal.stat().st_mode)
            self.assertEqual(hal.read_bytes(), b"display")
            rc = (root / "init.qcom.rc").read_text()
            self.assertIn("service vendor.vermeer-aod /vendor/vm-system/vermeer-aod", rc)
            self.assertIn("property:ro.build.version.incremental=OS4.0.2.0.XNKCNXM", rc)
            self.assertIn("    user system", rc)

    def test_unknown_sensor_hal(self):
        import overlay

        with self.assertRaisesRegex(ValueError, "Unexpected OS4 sensors"):
            overlay.fix_aod_sensor(bytes(1059104))

    def test_ambient_policy(self):
        code = r"""
#define HOST_TEST
#include "aod.c"
#include <assert.h>
int main(void)
{
    struct ambient a = {0};

    assert(!update(&a, LIGHT, -1, 0));
    assert(update(&a, PROXIMITY, 5, 0) == MIN_DBV);
    assert(light_dbv(0) == 341 && light_dbv(5) == 900);
    assert(light_dbv(20) == 1800 && light_dbv(70) == 3000);
    assert(light_dbv(150) == 3700 && light_dbv(300) == MAX_DBV);
    assert(light_dbv(4500) == MAX_DBV);
    for (unsigned int lux = 1; lux <= 300; ++lux)
        assert(light_dbv(lux) > light_dbv(lux - 1));
    assert(update(&a, LIGHT, 68, 0) == 2952);
    a.sent = 2952;
    /* Recorded indoor range, well above the old 596 code. */
    for (int i = 1; i <= 100; i++)
        assert(!update(&a, LIGHT, i % 2 ? 65 : 71, 20 * i));
    assert(!flush_light(&a, 2300));
    assert(!update(&a, LIGHT, 4500, 2400));
    assert(!flush_light(&a, 2649));
    assert(flush_light(&a, 2650) == MAX_DBV);
    a.sent = MAX_DBV;
    assert(!update(&a, LIGHT, 60, 2800));
    assert(!update(&a, PROXIMITY, 0, 2810));
    assert(next_timeout(&a, 2810) == 240);
    assert(expire(&a, 3050) == light_dbv(60));
    a.sent = a.dbv;
    assert(next_timeout(&a, 3050) == 260);
    /* A brief near/far pair must never send Display Off. */
    assert(!update(&a, PROXIMITY, 5, 3130));
    assert(next_timeout(&a, 3130) == -1 && !expire(&a, 3310));
    assert(!update(&a, PROXIMITY, 0, 3400));
    assert(!update(&a, PROXIMITY, 0, 3600));
    assert(!expire(&a, 3899));
    assert(expire(&a, 3900) == COVERED);
    write_result(&a, COVERED, true, 3900);
    assert(!update(&a, LIGHT, 20, 3920));
    assert(update(&a, PROXIMITY, 5, 3930) == 1800);
    write_result(&a, 1800, false, 3930);
    assert(next_timeout(&a, 3930) == 250);
    assert(!expire(&a, 4179));
    assert(expire(&a, 4180) == 1800);
    write_result(&a, 1800, true, 4180);
    assert(next_timeout(&a, 4180) == -1);
    assert(!update(&a, LIGHT, 0, 4200));
    assert(expire(&a, 4450) == MIN_DBV);
    write_result(&a, MIN_DBV, false, 4450);
    for (int i = 1; i <= 3; ++i) {
        int now = 4450 + i * 250;
        assert(expire(&a, now) == MIN_DBV);
        write_result(&a, MIN_DBV, false, now);
    }
    assert(next_timeout(&a, 5200) == -1);
    assert(!expire(&a, 6000));
    /* New session discards a pending cover and a failed restore. */
    write_result(&a, MIN_DBV, true, 6010);
    assert(!update(&a, PROXIMITY, 0, 6020));
    write_result(&a, MIN_DBV, false, 6030);
    a = (struct ambient){ .session = 3 };
    assert(next_timeout(&a, 6030) == -1 && !expire(&a, 7000));
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "ambient"
            subprocess.run(["cc", "-std=gnu11", "-Wall", "-Werror", "-O2",
                            "-I", str(HERE.parent / "hal/display"), "-x", "c",
                            "-", "-o", str(binary)], input=code, text=True, check=True)
            subprocess.run([binary], check=True)

    def test_transitions_and_packets(self):
        driver = (PANEL / "panel-xiaomi-vermeer-n11.c").read_text()

        def function(name, result="int"):
            start = driver.rindex(f"static {result} {name}(")
            return driver[start:driver.index("\n}", start) + 2]

        # Compile the actual transition and shared fingerprint tail with mock I/O.
        code = (HERE / "test_n11_doze.c").read_text().replace(
            "/* DRIVER */",
            driver[driver.index("#define MI_LHBM_OFF_FINGER_UP"):
                   driver.index("struct mi_disp_client {")]
            + function("vermeer_n11_send_lhbm_locked")
            + "\n" + function("n11_apply_doze_locked")
            + "\n" + function("n11_fod_locked")
            + "\n" + driver[driver.index("enum n11_request {"):
                            driver.index("static int n11_fod_locked(")]
            + function("n11_aod_session_locked", "void")
            + function("n11_ambient_locked")
            + function("n11_request"))
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "n11"
            subprocess.run(["cc", "-std=gnu11", "-Wall", "-Werror", "-O2",
                            "-I", str(PANEL), "-x", "c", "-", "-o", str(binary)],
                           input=code, text=True, check=True)
            lines = subprocess.check_output([binary], text=True).splitlines()
        packets = dict(line.split() for line in lines)
        self.assertEqual(packets.keys(), EXPECTED.keys())
        for name, data in packets.items():
            with self.subTest(name=name):
                self.assertEqual(hashlib.sha256(bytes.fromhex(data)).hexdigest(),
                                 EXPECTED[name])

    def test_rail_handoff(self):
        driver = (PANEL / "panel-xiaomi-vermeer-n11.c").read_text()
        sections = [
            ("#define N11_SLEEP_IN_MS", "struct vermeer_n11_cmd {"),
            ("static bool n11_can_hold(", "static void n11_rail_off_work("),
            ("static int vermeer_n11_prepare(", "static void n11_fod_ready("),
            ("static int vermeer_n11_disable(", "static const struct drm_display_mode"),
        ]
        functions = "\n".join(driver[driver.index(start):driver.index(end)]
                              for start, end in sections)
        code = (HERE / "test_n11_rails.c").read_text().replace("/* DRIVER */", functions)
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "rails"
            subprocess.run(["cc", "-std=gnu11", "-Wall", "-Werror", "-O2",
                            "-x", "c", "-", "-o", str(binary)], input=code,
                           text=True, check=True)
            subprocess.run([binary], check=True)
