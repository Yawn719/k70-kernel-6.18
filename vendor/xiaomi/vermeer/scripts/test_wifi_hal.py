# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the actual DriverTool entry points without Android or a device."""
from pathlib import Path
import subprocess
import tempfile
import unittest


class WifiHal(unittest.TestCase):
    def test_driver_toggle(self):
        hal = Path(__file__).resolve().parents[1] / 'hal/wifi'
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'toggle'
            subprocess.run(['c++', '-std=c++17', '-I', hal, '-x', 'c++', '-',
                            '-o', exe], check=True, text=True, input=r"""
#include <cassert>
#include <cerrno>
#define VERMEER_KERNEL_VERSION "host-test"
#define open fake_open
#define close fake_close
#define write fake_write
#define usleep fake_sleep
#define if_nametoindex fake_index
#include "vermeer_wifi_hal.cpp"

static int error, ticks, opens, closes, on, off, ready, failure, busy_ticks;
static const char *status;
int *__errno() { return &error; }
static const char *last_error;
int __android_log_print(int level, const char *, const char *fmt, ...) {
    if (level == kLogError) last_error = fmt;
    return 0;
}
int property_set(const char *key, const char *value) {
    assert(!strcmp(key, "wlan.driver.status"));
    status = value;
    return 0;
}
int fake_sleep(unsigned int us) {
    assert(us == 50000 && ++ticks <= 100);
    return 0;
}
unsigned fake_index(const char *name) {
    assert(!strcmp(name, "wlan0"));
    return ticks >= ready;
}
int fake_open(const char *path, int flags, ...) {
    assert(!strcmp(path, "/dev/wlan") && flags == (1 | 0x800 | 0x80000));
    if (failure == ENOENT || failure == EACCES) {
        error = failure;
        return -1;
    }
    ++opens;
    return 42;
}
int fake_close(int fd) { assert(fd == 42); ++closes; return 0; }
int64_t fake_write(int fd, const void *buf, size_t len) {
    assert(fd == 42);
    if (!strcmp((const char *)buf, "OFF")) {
        assert(len == 3);
        ++off;
    } else {
        assert(len == 2 && !strcmp((const char *)buf, "ON"));
        ++on;
        if (failure == EAGAIN && ticks < busy_ticks) {
            error = ticks ? EAGAIN : EINTR;
            return -1;
        }
        if (failure == EIO) return 1;
    }
    return len;
}
static void check(int err, int deadline, int result, int sleeps,
                  int requests, int rollbacks) {
    ticks = opens = closes = on = off = 0;
    last_error = status = nullptr;
    failure = err;
    ready = deadline;
    assert(wifi_load_driver() == result);
    if (result)
        assert(last_error && !strcmp(last_error, rollbacks ?
            "wifi_load_driver: timed out waiting for wlan0 after ON" :
            "wifi_load_driver: /dev/wlan ON rc=%d"));
    else
        assert(!last_error);
    assert(status && !strcmp(status, result ? "failed" : "ok"));
    assert(ticks == sleeps && on == requests && off == rollbacks);
    assert(opens == closes && opens == on + off);
}
static int FakeInit(void **table) {
    for (size_t i = 0; i < kWifiHalFnSlots; ++i)
        table[i] = reinterpret_cast<void *>(&FakeInit);
    table[0x40 / 8] = nullptr; // optional slot
    return 0;
}
static int MissingApf(void **table) {
    FakeInit(table);
    table[0x2b0 / 8] = nullptr;
    return 0;
}
static int FailedInit(void **table) {
    FakeInit(table);
    return -1;
}
static void check_table() {
    void *table[kWifiHalFnSlots] = {};
    assert(!InstallKiwiTable(table, nullptr));
    assert(!InstallKiwiTable(table, MissingApf));
    assert(!InstallKiwiTable(table, FailedInit));
    for (void *entry : table) assert(!entry);
    assert(InstallKiwiTable(table, FakeInit));
    for (size_t i = 0; i < kWifiHalFnSlots; ++i) {
        void *expected = i == 0x40 / 8 ? reinterpret_cast<void *>(&HalStubNotSupported)
                                       : reinterpret_cast<void *>(&FakeInit);
        assert(table[i] == expected);
    }
}

int main() {
    check_table();
    busy_ticks = 100;
    check(EAGAIN, 0, -1, 100, 100, 0); // stale wlan0 while shutdown stays busy
    busy_ticks = 99;
    check(EAGAIN, 0, 0, 99, 100, 0);   // accepted on the last retry
    busy_ticks = 2;
    check(EAGAIN, 4, 0, 4, 3, 0);
    assert(!wifi_unload_driver() && off == 1 && opens == closes);
    check(0, 0, 0, 0, 1, 0);       // wlan0 survived OFF
    check(0, 101, -1, 100, 1, 1); // accepted ON, missing netdev
    check(ENOENT, 0, -1, 100, 0, 0);
    check(EACCES, 0, -1, 0, 0, 0);
    check(EIO, 0, -1, 0, 1, 0);   // short write
}
""")
            subprocess.run([exe], check=True, timeout=5)

    def test_rom_pair(self):
        import hashlib
        from unittest.mock import patch
        import overlay

        def digest(data):
            return hashlib.sha256(data).hexdigest()

        with patch.object(overlay, "KIWI_SERVICE_SHA", digest(b"service")), \
             patch.object(overlay, "KIWI_HAL_SHA", digest(b"library")), \
             patch.object(overlay, "read_vendor_file") as read:
            self.assertIsNone(overlay.kiwi_backend(None))
            read.assert_not_called()
            read.side_effect = [b"other"]
            self.assertIsNone(overlay.kiwi_backend("image"))
            read.side_effect = [b"service", b"mismatch"]
            self.assertIsNone(overlay.kiwi_backend("image"))
            read.side_effect = [b"service", b"library"]
            self.assertEqual(overlay.kiwi_backend("image"), b"library")
