# SPDX-License-Identifier: GPL-2.0-only
"""Exercise WCN7850 payload alignment using the driver functions."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ATH = Path(__file__).resolve().parents[4] / "drivers/net/wireless/ath/ath12k"


class WifiTxTest(unittest.TestCase):
    def test_align_preserves_skb(self):
        source = (ATH / "dp_tx.c").read_text()
        align = source[source.index("static void ath12k_dp_tx_move_payload("):
                       source.index("int ath12k_dp_tx(")]
        code = r"""
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
struct params { u32 iova_mask; };
struct ath12k_base { struct params *hw_params; bool tx_align_in_place; };
struct sk_buff {
    unsigned char *data, *head, *end;
    unsigned len, cb;
};
static unsigned char storage[1024] __attribute__((aligned(128)));
static unsigned char expanded[1024] __attribute__((aligned(128)));
static unsigned char payload[257];
static bool fail;
static unsigned int grows;
#define skb_headroom(s) ((s)->data - (s)->head)
#define skb_tailroom(s) ((s)->end - (s)->data - (s)->len)
#define skb_push(s, n) do { (s)->data -= (n); (s)->len += (n); } while (0)
#define skb_trim(s, n) ((s)->len = (n))
#define skb_put(s, n) ((s)->len += (n))
#define skb_pull(s, n) do { (s)->data += (n); (s)->len -= (n); } while (0)
#define skb_realloc_headroom(s, n) (assert(0), (struct sk_buff *)0)
#define dev_kfree_skb_any(s) assert(0)
static int skb_cow(struct sk_buff *s, unsigned int n)
{
    assert(n == 127);
    grows++;
    if (fail)
        return -ENOMEM;
    memcpy(expanded + 167, s->data, s->len);
    s->head = expanded;
    s->data = expanded + 167;
    s->end = expanded + sizeof(expanded);
    return 0;
}
""" + align + r"""
int main(void)
{
    struct params params = {127};
    struct ath12k_base ab = {&params, true};

    for (unsigned i = 0; i < sizeof(payload); i++)
        payload[i] = i;
    for (int offset = 1; offset < 128; offset++) {
        for (int path = 0; path < 4; path++) {
            unsigned char *start = storage + 128 + offset;
            struct sk_buff skb = {
                .data = start, .head = path == 0 ? storage : start,
                .end = start + sizeof(payload) + (path == 1 ? 128 : 0),
                .len = sizeof(payload), .cb = 0xa55a,
            };
            struct sk_buff *p = &skb;

            memcpy(start, payload, sizeof(payload));
            grows = 0;
            fail = path == 3;
            int ret = ath12k_dp_tx_align_payload(&ab, &p);
            assert(ret == (fail ? -ENOMEM : 0));
            assert(grows == (path >= 2));
            assert(p == &skb && p->cb == 0xa55a);
            assert(p->len == sizeof(payload));
            assert(!memcmp(p->data, payload, sizeof(payload)));
            if (fail) {
                assert(p->data == start);
                fail = false;
                assert(!ath12k_dp_tx_align_payload(&ab, &p));
                assert(p == &skb && !memcmp(p->data, payload, sizeof(payload)));
            }
            assert(!((uintptr_t)p->data & 127));
        }
    }
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "wifi-tx"
            subprocess.run(["cc", "-Wall", "-Werror", "-x", "c", "-", "-o", exe],
                           input=code, text=True, check=True)
            subprocess.run([exe], check=True, timeout=5)
