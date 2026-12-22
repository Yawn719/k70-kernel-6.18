// SPDX-License-Identifier: Apache-2.0
/*
 * Vermeer (Redmi K70, WCN7850 / qcacld-kiwi-v2) nl80211 Wi-Fi Vendor HAL
 *
 * Implements the Android legacy Wi-Fi vendor HAL and DriverTool ABI for
 * QCACLD Kiwi v2 on SM8550, including Dual Wi-Fi (STA+STA DBS/HBS) radio
 * combinations matrix and concurrency capabilities.
 */

#include <stddef.h>
#include <stdint.h>

extern "C" {

void *dlopen(const char *, int);
void *dlsym(void *, const char *);
int dlclose(void *);
char *dlerror(void);
int pthread_once(int *, void (*)(void));
unsigned int if_nametoindex(const char *ifname);
int property_set(const char *key, const char *value);
int usleep(unsigned int usec);
int __android_log_print(int prio, const char *tag, const char *fmt, ...);
void *calloc(size_t nmemb, size_t size);
void *malloc(size_t size);
void free(void *ptr);
int pthread_mutex_init(void *mutex, const void *attr);
int pthread_mutex_lock(void *mutex);
int pthread_mutex_unlock(void *mutex);
int pthread_mutex_destroy(void *mutex);
int socket(int domain, int type, int protocol);
int setsockopt(int sockfd, int level, int optname, const void *optval, uint32_t optlen);
int bind(int sockfd, const void *addr, uint32_t addrlen);
int *__errno(void);
int open(const char *path, int flags, ...);
int close(int fd);
int pipe2(int pipefd[2], int flags);
int64_t write(int fd, const void *buf, size_t count);
int64_t read(int fd, void *buf, size_t count);
int poll(void *fds, unsigned long nfds, int timeout);
int snprintf(char *str, size_t size, const char *format, ...);
size_t strlen(const char *s);
void *memcpy(void *dest, const void *src, size_t n);
void *memset(void *s, int c, size_t n);
int strcmp(const char *s1, const char *s2);
int64_t sendto(int sockfd, const void *buf, size_t len, int flags,
               const void *dest_addr, uint32_t addrlen);
int64_t recv(int sockfd, void *buf, size_t len, int flags);

}  // extern "C"

namespace {

constexpr const char *kLogTag = "vermeer-wifi-hal";
constexpr int kLogInfo = 4;
constexpr int kLogError = 6;

constexpr int kWifiSuccess = 0;
constexpr int kWifiErrorUnknown = -1;
constexpr int kWifiErrorNotSupported = -3;
constexpr int kWifiErrorInvalidArgs = -5;
constexpr int kWifiErrorTimedOut = -7;
constexpr int kWifiErrorOutOfMemory = -9;

/* Android legacy wifi_hal.h feature bits */
constexpr uint64_t kWifiFeatureInfra = 0x00000001ULL;
constexpr uint64_t kWifiFeatureInfra5G = 0x00000002ULL;
constexpr uint64_t kWifiFeatureHotspot = 0x00000004ULL;
constexpr uint64_t kWifiFeatureP2p = 0x00000008ULL;
constexpr uint64_t kWifiFeatureSoftAp = 0x00000010ULL;
constexpr uint64_t kWifiFeatureAdditionalSta = 0x00000800ULL;
constexpr uint64_t kWifiFeatureApSta = 0x00008000ULL;
constexpr uint64_t kWifiFeatureInfra6G = 0x400000000ULL;

/* Android HIDL 1.6 wifi_radio_combination_matrix band & antenna constants */
constexpr uint32_t kWifiBand24GHz = 1;
constexpr uint32_t kWifiBand5GHz = 2;
constexpr uint32_t kWifiBand6GHz = 4;
constexpr uint32_t kWifiAntenna2x2 = 2;

/* Linux aarch64 UAPI socket / netlink / nl80211 constants */
constexpr int kAfNetlink = 16;
constexpr int kNetlinkGeneric = 16;
constexpr int kSockRaw = 3;
constexpr int kSockCloexec = 0x80000;
constexpr int kSolSocket = 1;
constexpr int kSoRcvBuf = 8;
constexpr int kSoRcvTimeo = 20;
constexpr int kONonblock = 0x800;
constexpr int kOCloexec = 0x80000;
constexpr short kPollIn = 1;
constexpr int kEintr = 4;
constexpr int kEnomem = 12;
constexpr int kEexist = 17;
constexpr int kEnodev = 19;

constexpr uint16_t kNlmFRequest = 0x0001;
constexpr uint16_t kNlmFMulti = 0x0002;
constexpr uint16_t kNlmFAck = 0x0004;
constexpr uint16_t kNlmFDump = 0x0300;
constexpr uint16_t kNlmsgError = 2;
constexpr uint16_t kNlmsgDone = 3;
constexpr uint16_t kGenlIdCtrl = 16;

constexpr uint8_t kCtrlCmdGetFamily = 3;
constexpr uint16_t kCtrlAttrFamilyId = 1;
constexpr uint16_t kCtrlAttrFamilyName = 2;

constexpr uint8_t kNl80211CmdGetWiphy = 1;
constexpr uint8_t kNl80211CmdGetInterface = 5;
constexpr uint8_t kNl80211CmdNewInterface = 7;
constexpr uint8_t kNl80211CmdDelInterface = 8;
constexpr uint8_t kNl80211CmdReqSetReg = 27;

constexpr uint16_t kNl80211AttrWiphy = 1;
constexpr uint16_t kNl80211AttrIfindex = 3;
constexpr uint16_t kNl80211AttrIfname = 4;
constexpr uint16_t kNl80211AttrIftype = 5;
constexpr uint16_t kNl80211AttrWiphyBands = 22;
constexpr uint16_t kNl80211AttrRegAlpha2 = 33;
constexpr uint16_t kNl80211AttrSplitWiphyDump = 174;

constexpr uint16_t kNl80211BandAttrFreqs = 1;
constexpr uint16_t kNl80211FreqAttrFreq = 1;
constexpr uint16_t kNl80211FreqAttrDisabled = 2;
constexpr uint16_t kNl80211FreqAttrRadar = 5;

constexpr uint32_t kNl80211IftypeStation = 2;
constexpr uint32_t kNl80211IftypeAp = 3;
constexpr uint32_t kNl80211IftypeP2pClient = 8;

constexpr int kMaxIfaces = 16;
constexpr int kMaxChannels = 256;
constexpr size_t kWifiHalFnSlots = 124;  // 0x3e0 bytes (exact HIDL 1.6 ABI)

struct Timeval64 {
    int64_t tv_sec;
    int64_t tv_usec;
};

struct PollFd {
    int fd;
    short events;
    short revents;
};

struct SockAddrNl {
    uint16_t nl_family;
    uint16_t nl_pad;
    uint32_t nl_pid;
    uint32_t nl_groups;
};

struct NlMsgHdr {
    uint32_t nlmsg_len;
    uint16_t nlmsg_type;
    uint16_t nlmsg_flags;
    uint32_t nlmsg_seq;
    uint32_t nlmsg_pid;
};

struct GenlMsgHdr {
    uint8_t cmd;
    uint8_t version;
    uint16_t reserved;
};

struct NlAttr {
    uint16_t nla_len;
    uint16_t nla_type;
};

struct NlMsgErr {
    int error;
    NlMsgHdr msg;
};

struct NlMsgBuf {
    uint8_t *buf;
    size_t len;
    size_t cap;
};

struct WifiInfo;

struct IfaceInfo {
    WifiInfo *handle;
    char name[17];
    uint32_t ifindex;
    uint32_t wiphy;
    uint32_t iftype;
};

struct ChannelInfo {
    int32_t freq;
    uint8_t radar;
};

struct WifiInfo {
    /* Bionic aarch64 pthread_mutex_t is 40 bytes; reserve 64 bytes aligned. */
    alignas(8) uint8_t mutex[64];
    int nl_sock;
    int nl80211_id;
    uint32_t nl_seq;
    int pipefd[2];
    uint8_t in_event_loop;
    uint8_t cleaning_up;
    void (*cleaned_up_handler)(void *);
    uint32_t primary_wiphy;
    uint8_t has_primary_wiphy;
    int num_ifaces;
    IfaceInfo ifaces[kMaxIfaces];
    IfaceInfo *iface_ptrs[kMaxIfaces];
    int num_channels;
    ChannelInfo channels[kMaxChannels];
};

struct WifiUsableChannel {
    int32_t freq;
    uint32_t bandwidth;
    uint32_t iface_mode_mask;
};

struct WifiRadioConfig {
    uint32_t band;
    uint32_t antenna_mode;
};

constexpr int32_t kFallbackFreqs[] = {
    2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472,
    5180, 5200, 5220, 5240, 5745, 5765, 5785, 5805, 5825,
};

constexpr size_t Align4(size_t n) {
    return (n + 3U) & ~static_cast<size_t>(3U);
}

void NlInitMsg(NlMsgBuf *msg, uint8_t *storage, size_t cap,
               uint16_t type, uint16_t flags, uint32_t seq, uint8_t cmd) {
    memset(storage, 0, sizeof(NlMsgHdr) + sizeof(GenlMsgHdr));
    auto *nlh = reinterpret_cast<NlMsgHdr *>(storage);
    auto *gnlh = reinterpret_cast<GenlMsgHdr *>(storage + sizeof(NlMsgHdr));
    nlh->nlmsg_len = static_cast<uint32_t>(sizeof(NlMsgHdr) + sizeof(GenlMsgHdr));
    nlh->nlmsg_type = type;
    nlh->nlmsg_flags = flags;
    nlh->nlmsg_seq = seq;
    nlh->nlmsg_pid = 0;
    gnlh->cmd = cmd;
    gnlh->version = 1;
    gnlh->reserved = 0;
    msg->buf = storage;
    msg->len = sizeof(NlMsgHdr) + sizeof(GenlMsgHdr);
    msg->cap = cap;
}

bool NlPutAttr(NlMsgBuf *msg, uint16_t type, const void *data, size_t data_len) {
    const size_t total = Align4(sizeof(NlAttr) + data_len);
    if (msg->len + total > msg->cap)
        return false;
    auto *attr = reinterpret_cast<NlAttr *>(msg->buf + msg->len);
    attr->nla_len = static_cast<uint16_t>(sizeof(NlAttr) + data_len);
    attr->nla_type = type;
    if (data_len > 0 && data != nullptr)
        memcpy(msg->buf + msg->len + sizeof(NlAttr), data, data_len);
    if (total > sizeof(NlAttr) + data_len)
        memset(msg->buf + msg->len + sizeof(NlAttr) + data_len, 0,
               total - (sizeof(NlAttr) + data_len));
    msg->len += total;
    reinterpret_cast<NlMsgHdr *>(msg->buf)->nlmsg_len = static_cast<uint32_t>(msg->len);
    return true;
}

bool NlPutU32(NlMsgBuf *msg, uint16_t type, uint32_t val) {
    return NlPutAttr(msg, type, &val, sizeof(val));
}

bool NlPutFlag(NlMsgBuf *msg, uint16_t type) {
    return NlPutAttr(msg, type, nullptr, 0);
}

bool NlPutString(NlMsgBuf *msg, uint16_t type, const char *str) {
    return NlPutAttr(msg, type, str, strlen(str) + 1);
}

using NlMsgCb = void (*)(const NlMsgHdr *nlh, void *ctx);

int NlSendRecv(int fd, const NlMsgBuf *req, NlMsgCb cb, void *ctx) {
    SockAddrNl dst = {};
    dst.nl_family = kAfNetlink;
    if (sendto(fd, req->buf, req->len, 0, &dst, sizeof(dst)) < 0)
        return -(*__errno());

    const auto *req_hdr = reinterpret_cast<const NlMsgHdr *>(req->buf);
    const uint32_t expect_seq = req_hdr->nlmsg_seq;
    const bool expect_dump = (req_hdr->nlmsg_flags & kNlmFDump) == kNlmFDump;

    constexpr size_t kRecvBufSize = 65536;
    auto *rbuf = static_cast<uint8_t *>(malloc(kRecvBufSize));
    if (!rbuf)
        return -kEnomem;

    int rc = 0;
    for (;;) {
        int64_t n = recv(fd, rbuf, kRecvBufSize, 0);
        if (n < 0) {
            int err = *__errno();
            if (err == kEintr)
                continue;
            rc = -err;
            break;
        }
        if (n == 0) {
            rc = 0;
            break;
        }

        size_t rem = static_cast<size_t>(n);
        uint8_t *ptr = rbuf;
        bool done = false;
        while (rem >= sizeof(NlMsgHdr)) {
            const auto *nlh = reinterpret_cast<const NlMsgHdr *>(ptr);
            if (nlh->nlmsg_len < sizeof(NlMsgHdr) || nlh->nlmsg_len > rem)
                break;

            if (nlh->nlmsg_seq == expect_seq) {
                if (nlh->nlmsg_type == kNlmsgDone) {
                    rc = 0;
                    done = true;
                    break;
                }
                if (nlh->nlmsg_type == kNlmsgError) {
                    if (nlh->nlmsg_len >= sizeof(NlMsgHdr) + sizeof(int)) {
                        const auto *err = reinterpret_cast<const NlMsgErr *>(
                            ptr + sizeof(NlMsgHdr));
                        rc = err->error;
                    } else {
                        rc = -1;
                    }
                    done = true;
                    break;
                }
                if (cb)
                    cb(nlh, ctx);
                if (!expect_dump && !(nlh->nlmsg_flags & kNlmFMulti)) {
                    rc = 0;
                    done = true;
                    break;
                }
            }

            size_t step = Align4(nlh->nlmsg_len);
            if (step > rem)
                break;
            ptr += step;
            rem -= step;
        }
        if (done)
            break;
    }

    free(rbuf);
    return rc;
}

void ParseFamilyIdCb(const NlMsgHdr *nlh, void *ctx) {
    auto *out_id = static_cast<int *>(ctx);
    const size_t hdr_len = sizeof(NlMsgHdr) + sizeof(GenlMsgHdr);
    if (nlh->nlmsg_len < hdr_len + sizeof(NlAttr))
        return;

    const uint8_t *p = reinterpret_cast<const uint8_t *>(nlh) + hdr_len;
    size_t rem = nlh->nlmsg_len - hdr_len;
    while (rem >= sizeof(NlAttr)) {
        const auto *a = reinterpret_cast<const NlAttr *>(p);
        if (a->nla_len < sizeof(NlAttr) || a->nla_len > rem)
            break;
        const uint16_t type = a->nla_type & 0x3fffU;
        if (type == kCtrlAttrFamilyId && a->nla_len >= sizeof(NlAttr) + sizeof(uint16_t)) {
            uint16_t id = 0;
            memcpy(&id, p + sizeof(NlAttr), sizeof(id));
            *out_id = static_cast<int>(id);
        }
        size_t step = Align4(a->nla_len);
        if (step > rem)
            break;
        p += step;
        rem -= step;
    }
}

void ParseGetInterfaceCb(const NlMsgHdr *nlh, void *ctx) {
    auto *info = static_cast<WifiInfo *>(ctx);
    if (info->num_ifaces >= kMaxIfaces)
        return;

    const size_t hdr_len = sizeof(NlMsgHdr) + sizeof(GenlMsgHdr);
    if (nlh->nlmsg_len < hdr_len + sizeof(NlAttr))
        return;

    char ifname[17] = {};
    uint32_t ifindex = 0;
    uint32_t wiphy = 0;
    uint32_t iftype = 0;

    const uint8_t *p = reinterpret_cast<const uint8_t *>(nlh) + hdr_len;
    size_t rem = nlh->nlmsg_len - hdr_len;
    while (rem >= sizeof(NlAttr)) {
        const auto *a = reinterpret_cast<const NlAttr *>(p);
        if (a->nla_len < sizeof(NlAttr) || a->nla_len > rem)
            break;
        const uint16_t type = a->nla_type & 0x3fffU;
        const size_t payload_len = a->nla_len - sizeof(NlAttr);
        const uint8_t *payload = p + sizeof(NlAttr);

        if (type == kNl80211AttrIfname && payload_len > 0) {
            size_t copy_len = payload_len < 16 ? payload_len : 16;
            memcpy(ifname, payload, copy_len);
            ifname[copy_len] = '\0';
        } else if (type == kNl80211AttrIfindex && payload_len >= 4) {
            memcpy(&ifindex, payload, sizeof(ifindex));
        } else if (type == kNl80211AttrWiphy && payload_len >= 4) {
            memcpy(&wiphy, payload, sizeof(wiphy));
        } else if (type == kNl80211AttrIftype && payload_len >= 4) {
            memcpy(&iftype, payload, sizeof(iftype));
        }

        size_t step = Align4(a->nla_len);
        if (step > rem)
            break;
        p += step;
        rem -= step;
    }

    if (ifname[0] == '\0')
        return;

    if (!info->has_primary_wiphy || strcmp(ifname, "wlan0") == 0) {
        info->primary_wiphy = wiphy;
        info->has_primary_wiphy = 1;
    }

    IfaceInfo *slot = &info->ifaces[info->num_ifaces];
    slot->handle = info;
    snprintf(slot->name, sizeof(slot->name), "%s", ifname);
    slot->ifindex = ifindex;
    slot->wiphy = wiphy;
    slot->iftype = iftype;
    info->iface_ptrs[info->num_ifaces] = slot;
    info->num_ifaces++;
}

void AddOrUpdateChannel(WifiInfo *info, int32_t freq, uint8_t radar) {
    if (freq <= 0)
        return;
    for (int i = 0; i < info->num_channels; i++) {
        if (info->channels[i].freq == freq) {
            info->channels[i].radar = radar ? 1 : 0;
            return;
        }
    }
    if (info->num_channels < kMaxChannels) {
        info->channels[info->num_channels].freq = freq;
        info->channels[info->num_channels].radar = radar ? 1 : 0;
        info->num_channels++;
    }
}

void ParseGetWiphyCb(const NlMsgHdr *nlh, void *ctx) {
    auto *info = static_cast<WifiInfo *>(ctx);
    const size_t hdr_len = sizeof(NlMsgHdr) + sizeof(GenlMsgHdr);
    if (nlh->nlmsg_len < hdr_len + sizeof(NlAttr))
        return;

    const uint8_t *p = reinterpret_cast<const uint8_t *>(nlh) + hdr_len;
    size_t rem = nlh->nlmsg_len - hdr_len;
    while (rem >= sizeof(NlAttr)) {
        const auto *a = reinterpret_cast<const NlAttr *>(p);
        if (a->nla_len < sizeof(NlAttr) || a->nla_len > rem)
            break;
        if ((a->nla_type & 0x3fffU) == kNl80211AttrWiphyBands &&
            a->nla_len >= sizeof(NlAttr) + sizeof(NlAttr)) {
            const uint8_t *bp = p + sizeof(NlAttr);
            size_t brem = a->nla_len - sizeof(NlAttr);
            while (brem >= sizeof(NlAttr)) {
                const auto *ba = reinterpret_cast<const NlAttr *>(bp);
                if (ba->nla_len < sizeof(NlAttr) || ba->nla_len > brem)
                    break;
                if (ba->nla_len >= sizeof(NlAttr) + sizeof(NlAttr)) {
                    const uint8_t *ip = bp + sizeof(NlAttr);
                    size_t irem = ba->nla_len - sizeof(NlAttr);
                    while (irem >= sizeof(NlAttr)) {
                        const auto *ia = reinterpret_cast<const NlAttr *>(ip);
                        if (ia->nla_len < sizeof(NlAttr) || ia->nla_len > irem)
                            break;
                        if ((ia->nla_type & 0x3fffU) == kNl80211BandAttrFreqs &&
                            ia->nla_len >= sizeof(NlAttr) + sizeof(NlAttr)) {
                            const uint8_t *fp = ip + sizeof(NlAttr);
                            size_t frem = ia->nla_len - sizeof(NlAttr);
                            while (frem >= sizeof(NlAttr)) {
                                const auto *fa = reinterpret_cast<const NlAttr *>(fp);
                                if (fa->nla_len < sizeof(NlAttr) || fa->nla_len > frem)
                                    break;
                                if (fa->nla_len >= sizeof(NlAttr) + sizeof(NlAttr)) {
                                    int32_t freq = 0;
                                    bool disabled = false;
                                    bool radar = false;
                                    const uint8_t *ap = fp + sizeof(NlAttr);
                                    size_t arem = fa->nla_len - sizeof(NlAttr);
                                    while (arem >= sizeof(NlAttr)) {
                                        const auto *ca = reinterpret_cast<const NlAttr *>(ap);
                                        if (ca->nla_len < sizeof(NlAttr) || ca->nla_len > arem)
                                            break;
                                        const uint16_t ctype = ca->nla_type & 0x3fffU;
                                        if (ctype == kNl80211FreqAttrFreq &&
                                            ca->nla_len >= sizeof(NlAttr) + 4) {
                                            memcpy(&freq, ap + sizeof(NlAttr), sizeof(freq));
                                        } else if (ctype == kNl80211FreqAttrDisabled) {
                                            disabled = true;
                                        } else if (ctype == kNl80211FreqAttrRadar) {
                                            radar = true;
                                        }
                                        size_t cstep = Align4(ca->nla_len);
                                        if (cstep > arem)
                                            break;
                                        ap += cstep;
                                        arem -= cstep;
                                    }
                                    if (freq > 0 && !disabled)
                                        AddOrUpdateChannel(info, freq, radar ? 1 : 0);
                                }
                                size_t fstep = Align4(fa->nla_len);
                                if (fstep > frem)
                                    break;
                                fp += fstep;
                                frem -= fstep;
                            }
                        }
                        size_t istep = Align4(ia->nla_len);
                        if (istep > irem)
                            break;
                        ip += istep;
                        irem -= istep;
                    }
                }
                size_t bstep = Align4(ba->nla_len);
                if (bstep > brem)
                    break;
                bp += bstep;
                brem -= bstep;
            }
        }
        size_t step = Align4(a->nla_len);
        if (step > rem)
            break;
        p += step;
        rem -= step;
    }
}

void RefreshIfacesLocked(WifiInfo *info) {
    info->num_ifaces = 0;
    if (info->nl_sock >= 0 && info->nl80211_id > 0) {
        uint8_t storage[256];
        NlMsgBuf msg;
        NlInitMsg(&msg, storage, sizeof(storage),
                  static_cast<uint16_t>(info->nl80211_id),
                  kNlmFRequest | kNlmFDump, ++info->nl_seq,
                  kNl80211CmdGetInterface);
        NlSendRecv(info->nl_sock, &msg, ParseGetInterfaceCb, info);
    }

    if (info->num_ifaces == 0) {
        unsigned int idx = if_nametoindex("wlan0");
        if (idx != 0) {
            IfaceInfo *slot = &info->ifaces[0];
            slot->handle = info;
            snprintf(slot->name, sizeof(slot->name), "%s", "wlan0");
            slot->ifindex = idx;
            slot->wiphy = 0;
            slot->iftype = kNl80211IftypeStation;
            info->iface_ptrs[0] = slot;
            info->num_ifaces = 1;
            info->primary_wiphy = 0;
            info->has_primary_wiphy = 1;
        }
    }
}

void RefreshChannelsLocked(WifiInfo *info) {
    info->num_channels = 0;
    if (info->nl_sock >= 0 && info->nl80211_id > 0) {
        uint8_t storage[256];
        NlMsgBuf msg;
        NlInitMsg(&msg, storage, sizeof(storage),
                  static_cast<uint16_t>(info->nl80211_id),
                  kNlmFRequest | kNlmFDump, ++info->nl_seq,
                  kNl80211CmdGetWiphy);
        NlPutFlag(&msg, kNl80211AttrSplitWiphyDump);
        if (info->has_primary_wiphy)
            NlPutU32(&msg, kNl80211AttrWiphy, info->primary_wiphy);
        NlSendRecv(info->nl_sock, &msg, ParseGetWiphyCb, info);
    }

    if (info->num_channels == 0) {
        for (int32_t freq : kFallbackFreqs)
            AddOrUpdateChannel(info, freq, 0);
    }
}

bool Has6GHzChannelsLocked(WifiInfo *info) {
    if (info->num_channels == 0)
        RefreshChannelsLocked(info);
    for (int i = 0; i < info->num_channels; i++) {
        if (info->channels[i].freq >= 5925)
            return true;
    }
    return false;
}

void DestroyWifiInfo(WifiInfo *info) {
    if (info->nl_sock >= 0)
        close(info->nl_sock);
    if (info->pipefd[0] >= 0)
        close(info->pipefd[0]);
    if (info->pipefd[1] >= 0)
        close(info->pipefd[1]);
    pthread_mutex_destroy(info->mutex);
    free(info);
}

int HalStubNotSupported() {
    return kWifiErrorNotSupported;
}

int HalSuccess() {
    return kWifiSuccess;
}

int HalInitialize(void **handle) {
    if (!handle)
        return kWifiErrorInvalidArgs;

    auto *info = static_cast<WifiInfo *>(calloc(1, sizeof(WifiInfo)));
    if (!info)
        return kWifiErrorOutOfMemory;

    pthread_mutex_init(info->mutex, nullptr);
    info->nl_sock = -1;
    info->nl80211_id = -1;
    info->pipefd[0] = -1;
    info->pipefd[1] = -1;

    int fd = socket(kAfNetlink, kSockRaw | kSockCloexec, kNetlinkGeneric);
    if (fd < 0) {
        info->nl_sock = -(*__errno());
    } else {
        int rcvbuf = 262144;
        setsockopt(fd, kSolSocket, kSoRcvBuf, &rcvbuf, sizeof(rcvbuf));
        Timeval64 tv = {2, 0};
        setsockopt(fd, kSolSocket, kSoRcvTimeo, &tv, sizeof(tv));
        SockAddrNl local = {};
        local.nl_family = kAfNetlink;
        if (bind(fd, &local, sizeof(local)) < 0) {
            int err = *__errno();
            close(fd);
            info->nl_sock = -err;
        } else {
            info->nl_sock = fd;
        }
    }

    if (info->nl_sock >= 0) {
        uint8_t storage[256];
        NlMsgBuf msg;
        NlInitMsg(&msg, storage, sizeof(storage),
                  kGenlIdCtrl, kNlmFRequest, ++info->nl_seq, kCtrlCmdGetFamily);
        NlPutString(&msg, kCtrlAttrFamilyName, "nl80211");
        int fam_id = -1;
        int rc = NlSendRecv(info->nl_sock, &msg, ParseFamilyIdCb, &fam_id);
        if (rc < 0)
            info->nl80211_id = rc;
        else
            info->nl80211_id = fam_id > 0 ? fam_id : -2;
    }

    if (pipe2(info->pipefd, kONonblock | kOCloexec) < 0) {
        info->pipefd[0] = -1;
        info->pipefd[1] = -1;
    }

    pthread_mutex_lock(info->mutex);
    RefreshIfacesLocked(info);
    RefreshChannelsLocked(info);
    pthread_mutex_unlock(info->mutex);

    __android_log_print(kLogInfo, kLogTag,
                        "wifi_initialize: nl80211_id=%d ifaces=%d chans=%d primary_wiphy=%u",
                        info->nl80211_id, info->num_ifaces, info->num_channels,
                        info->primary_wiphy);

    *handle = info;
    return kWifiSuccess;
}

// QCACLD stays loaded across toggles. Notify its idle and regulatory
// handlers even when the primary netdev survived the previous OFF.
int SetDriverState(const char *state) {
    constexpr int kWriteOnly = 1;
    int fd = open("/dev/wlan", kWriteOnly | kOCloexec | kONonblock);
    if (fd < 0)
        return -(*__errno());
    const size_t len = strlen(state);
    int64_t n = write(fd, state, len);
    int rc = n < 0 ? -(*__errno()) : (static_cast<size_t>(n) == len ? 0 : -5);
    close(fd);
    return rc;
}

int HalWaitForDriverReady() {
    // Android init loads CNSS and QCACLD asynchronously. Allow up to five
    // seconds for firmware startup without reporting a missing interface ready.
    for (int i = 0; i < 100; i++) {
        if (if_nametoindex("wlan0") != 0) {
            property_set("wlan.driver.status", "ok");
            return kWifiSuccess;
        }
        usleep(50000);
    }
    return kWifiErrorTimedOut;
}

void HalCleanup(void *handle, void (*handler)(void *)) {
    if (!handle) {
        if (handler)
            handler(nullptr);
        return;
    }

    auto *info = static_cast<WifiInfo *>(handle);
    __android_log_print(kLogInfo, kLogTag, "wifi_cleanup");

    pthread_mutex_lock(info->mutex);
    info->cleaning_up = 1;
    info->cleaned_up_handler = handler;
    bool running = info->in_event_loop != 0;
    if (running) {
        if (info->pipefd[1] >= 0) {
            uint8_t byte = 'q';
            (void)write(info->pipefd[1], &byte, 1);
        }
        pthread_mutex_unlock(info->mutex);
        return;
    }
    pthread_mutex_unlock(info->mutex);

    if (handler)
        handler(handle);
    DestroyWifiInfo(info);
}

void HalEventLoop(void *handle) {
    if (!handle)
        return;
    auto *info = static_cast<WifiInfo *>(handle);

    pthread_mutex_lock(info->mutex);
    if (info->cleaning_up) {
        auto cb = info->cleaned_up_handler;
        pthread_mutex_unlock(info->mutex);
        if (cb)
            cb(handle);
        return;
    }
    info->in_event_loop = 1;
    int rfd = info->pipefd[0];
    pthread_mutex_unlock(info->mutex);

    for (;;) {
        PollFd pfd = {rfd, kPollIn, 0};
        int prc = poll(&pfd, 1, 1000);
        if (prc > 0 && (pfd.revents & kPollIn)) {
            uint8_t drain[16];
            (void)read(rfd, drain, sizeof(drain));
        }

        pthread_mutex_lock(info->mutex);
        bool stop = info->cleaning_up != 0;
        pthread_mutex_unlock(info->mutex);
        if (stop)
            break;
    }

    pthread_mutex_lock(info->mutex);
    auto cb = info->cleaned_up_handler;
    info->in_event_loop = 0;
    pthread_mutex_unlock(info->mutex);

    if (cb)
        cb(handle);
    DestroyWifiInfo(info);
}

int HalGetSupportedFeatureSet(void *iface_handle, uint64_t *set) {
    if (!set)
        return kWifiErrorInvalidArgs;

    uint64_t features = kWifiFeatureInfra | kWifiFeatureInfra5G |
                        kWifiFeatureHotspot | kWifiFeatureP2p |
                        kWifiFeatureSoftAp | kWifiFeatureAdditionalSta |
                        kWifiFeatureApSta;

    if (iface_handle) {
        auto *iface = static_cast<IfaceInfo *>(iface_handle);
        WifiInfo *info = iface->handle;
        if (info) {
            pthread_mutex_lock(info->mutex);
            if (Has6GHzChannelsLocked(info))
                features |= kWifiFeatureInfra6G;
            pthread_mutex_unlock(info->mutex);
        }
    }

    *set = features;
    return kWifiSuccess;
}

int HalGetConcurrencyMatrix(void * /*iface_handle*/, int set_size_max,
                            uint64_t *set, int *set_size) {
    if (!set_size)
        return kWifiErrorInvalidArgs;
    if (set_size_max <= 0 || !set) {
        *set_size = 0;
        return kWifiSuccess;
    }

    const uint64_t combos[] = {
        kWifiFeatureInfra | kWifiFeatureInfra5G | kWifiFeatureAdditionalSta,
        kWifiFeatureInfra | kWifiFeatureInfra5G | kWifiFeatureSoftAp | kWifiFeatureApSta,
        kWifiFeatureInfra | kWifiFeatureInfra5G | kWifiFeatureP2p,
    };
    int count = static_cast<int>(sizeof(combos) / sizeof(combos[0]));
    if (count > set_size_max)
        count = set_size_max;
    for (int i = 0; i < count; i++)
        set[i] = combos[i];
    *set_size = count;
    return kWifiSuccess;
}

int HalGetIfaces(void *handle, int *num_ifaces, void ***ifaces) {
    if (!handle || !num_ifaces || !ifaces)
        return kWifiErrorInvalidArgs;

    auto *info = static_cast<WifiInfo *>(handle);
    pthread_mutex_lock(info->mutex);
    RefreshIfacesLocked(info);
    *num_ifaces = info->num_ifaces;
    *ifaces = reinterpret_cast<void **>(info->iface_ptrs);
    const char *first = info->num_ifaces > 0 ? info->ifaces[0].name : "-";
    pthread_mutex_unlock(info->mutex);

    __android_log_print(kLogInfo, kLogTag, "wifi_get_ifaces: count=%d first=%s",
                        *num_ifaces, first);
    return kWifiSuccess;
}

int HalGetIfaceName(void *iface_handle, char *name, size_t size) {
    if (!iface_handle || !name || size == 0)
        return kWifiErrorInvalidArgs;
    auto *iface = static_cast<IfaceInfo *>(iface_handle);
    snprintf(name, size, "%s", iface->name);
    return kWifiSuccess;
}

int HalGetValidChannels(void *iface_handle, int band, int max_channels,
                        int *channels, int *num_channels) {
    if (!iface_handle || max_channels <= 0 || !channels || !num_channels)
        return kWifiErrorInvalidArgs;

    auto *iface = static_cast<IfaceInfo *>(iface_handle);
    WifiInfo *info = iface->handle;
    if (!info)
        return kWifiErrorInvalidArgs;

    pthread_mutex_lock(info->mutex);
    if (info->num_channels == 0)
        RefreshChannelsLocked(info);

    int out = 0;
    for (int i = 0; i < info->num_channels && out < max_channels; i++) {
        const int f = info->channels[i].freq;
        const bool radar = info->channels[i].radar != 0;
        const bool is_2g = (f >= 2400 && f <= 2500);
        const bool is_5g = (f >= 4900 && f <= 5924);
        const bool is_6g = (f >= 5925 && f <= 7125);
        bool match = false;

        if (band == 0) {
            match = true;
        } else {
            if ((band & 1) && is_2g)
                match = true;
            if ((band & 2) && is_5g && !radar)
                match = true;
            if ((band & 4) && is_5g && radar)
                match = true;
            if ((band & 8) && is_6g)
                match = true;
        }
        if (match)
            channels[out++] = f;
    }

    pthread_mutex_unlock(info->mutex);
    *num_channels = out;
    return kWifiSuccess;
}

int HalSetCountryCode(void *iface_handle, const char *country_code) {
    if (!iface_handle || !country_code)
        return kWifiErrorInvalidArgs;
    auto *iface = static_cast<IfaceInfo *>(iface_handle);
    WifiInfo *info = iface->handle;
    if (!info || strlen(country_code) < 2)
        return kWifiErrorInvalidArgs;

    char alpha2[3] = {country_code[0], country_code[1], '\0'};
    int rc = 0;
    pthread_mutex_lock(info->mutex);
    if (info->nl_sock >= 0 && info->nl80211_id > 0) {
        uint8_t storage[256];
        NlMsgBuf msg;
        NlInitMsg(&msg, storage, sizeof(storage),
                  static_cast<uint16_t>(info->nl80211_id),
                  kNlmFRequest | kNlmFAck, ++info->nl_seq,
                  kNl80211CmdReqSetReg);
        NlPutString(&msg, kNl80211AttrRegAlpha2, alpha2);
        rc = NlSendRecv(info->nl_sock, &msg, nullptr, nullptr);
        RefreshChannelsLocked(info);
    }
    pthread_mutex_unlock(info->mutex);

    __android_log_print(kLogInfo, kLogTag, "wifi_set_country_code(%s) rc=%d",
                        alpha2, rc);
    return kWifiSuccess;
}

int HalGetFirmwareVersion(void * /*handle*/, char *buffer, int buffer_size) {
    if (!buffer || buffer_size <= 0)
        return kWifiErrorInvalidArgs;
    snprintf(buffer, static_cast<size_t>(buffer_size), "WCN7850-hw2.0");
    return kWifiSuccess;
}

int HalGetRingBuffersStatus(void * /*iface*/, uint32_t *num_rings, void * /*status*/) {
    if (num_rings)
        *num_rings = 0;
    return kWifiSuccess;
}

int HalGetLoggerFeatureSet(void * /*iface*/, unsigned int *support) {
    if (support)
        *support = 0;
    return kWifiSuccess;
}

int HalGetDriverVersion(void * /*handle*/, char *buffer, int buffer_size) {
    if (!buffer || buffer_size <= 0)
        return kWifiErrorInvalidArgs;
    snprintf(buffer, static_cast<size_t>(buffer_size), "qcacld-kiwi-v2-" VERMEER_KERNEL_VERSION);
    return kWifiSuccess;
}

int HalVirtualInterfaceCreate(void *handle, const char *ifname, uint32_t iface_type) {
    if (!handle || !ifname || ifname[0] == '\0')
        return kWifiErrorInvalidArgs;

    auto *info = static_cast<WifiInfo *>(handle);
    if (if_nametoindex(ifname) != 0) {
        pthread_mutex_lock(info->mutex);
        RefreshIfacesLocked(info);
        pthread_mutex_unlock(info->mutex);
        __android_log_print(kLogInfo, kLogTag,
                            "wifi_virtual_interface_create(%s, type=%u): already exists",
                            ifname, iface_type);
        return kWifiSuccess;
    }

    static constexpr uint32_t kIftypeMap[3] = {
        kNl80211IftypeStation,
        kNl80211IftypeAp,
        kNl80211IftypeP2pClient,
    };
    if (iface_type >= 3)
        return kWifiErrorNotSupported;

    const uint32_t nl_type = kIftypeMap[iface_type];
    int rc = -kEnodev;

    pthread_mutex_lock(info->mutex);
    if (info->nl_sock >= 0 && info->nl80211_id > 0) {
        uint8_t storage[256];
        NlMsgBuf msg;
        NlInitMsg(&msg, storage, sizeof(storage),
                  static_cast<uint16_t>(info->nl80211_id),
                  kNlmFRequest | kNlmFAck, ++info->nl_seq,
                  kNl80211CmdNewInterface);
        NlPutU32(&msg, kNl80211AttrWiphy, info->primary_wiphy);
        NlPutString(&msg, kNl80211AttrIfname, ifname);
        NlPutU32(&msg, kNl80211AttrIftype, nl_type);
        rc = NlSendRecv(info->nl_sock, &msg, nullptr, nullptr);
        RefreshIfacesLocked(info);
    }
    pthread_mutex_unlock(info->mutex);

    __android_log_print(kLogInfo, kLogTag,
                        "wifi_virtual_interface_create(%s, nl_type=%u) rc=%d",
                        ifname, nl_type, rc);
    return (rc == 0 || rc == -kEexist) ? kWifiSuccess : kWifiErrorUnknown;
}

int HalVirtualInterfaceDelete(void *handle, const char *ifname) {
    if (!handle || !ifname || ifname[0] == '\0')
        return kWifiErrorInvalidArgs;

    if (strcmp(ifname, "wlan0") == 0) {
        __android_log_print(kLogInfo, kLogTag,
                            "wifi_virtual_interface_delete(wlan0): keeping primary interface");
        return kWifiSuccess;
    }

    unsigned int idx = if_nametoindex(ifname);
    if (idx == 0)
        return kWifiErrorInvalidArgs;

    auto *info = static_cast<WifiInfo *>(handle);
    int rc = 0;
    pthread_mutex_lock(info->mutex);
    if (info->nl_sock >= 0 && info->nl80211_id > 0) {
        uint8_t storage[256];
        NlMsgBuf msg;
        NlInitMsg(&msg, storage, sizeof(storage),
                  static_cast<uint16_t>(info->nl80211_id),
                  kNlmFRequest | kNlmFAck, ++info->nl_seq,
                  kNl80211CmdDelInterface);
        NlPutU32(&msg, kNl80211AttrIfindex, idx);
        rc = NlSendRecv(info->nl_sock, &msg, nullptr, nullptr);
        RefreshIfacesLocked(info);
    }
    pthread_mutex_unlock(info->mutex);

    __android_log_print(kLogInfo, kLogTag,
                        "wifi_virtual_interface_delete(%s) rc=%d", ifname, rc);
    return kWifiSuccess;
}

int HalGetUsableChannels(void *handle, uint32_t band_mask, uint32_t iface_mode_mask,
                         uint32_t /*filter_mask*/, uint32_t max_size,
                         uint32_t *size, WifiUsableChannel *channels) {
    if (!handle || max_size == 0 || !size || !channels)
        return kWifiErrorInvalidArgs;

    auto *info = static_cast<WifiInfo *>(handle);
    pthread_mutex_lock(info->mutex);
    if (info->num_channels == 0)
        RefreshChannelsLocked(info);

    const uint32_t mode_mask = iface_mode_mask ? iface_mode_mask : 0x3fU;
    uint32_t out = 0;
    for (int i = 0; i < info->num_channels && out < max_size; i++) {
        const int32_t f = info->channels[i].freq;
        const bool m2 = (band_mask & 1U) && (f >= 2400 && f <= 2500);
        const bool m5 = (band_mask & 2U) && (f >= 4900 && f <= 5924);
        const bool m6 = (band_mask & 4U) && (f >= 5925 && f <= 7125);
        if (m2 || m5 || m6) {
            channels[out].freq = f;
            channels[out].bandwidth = 0;
            channels[out].iface_mode_mask = mode_mask;
            out++;
        }
    }

    pthread_mutex_unlock(info->mutex);
    *size = out;
    return kWifiSuccess;
}

/*
 * Exact packed ABI expected by android.hardware.wifi@1.0-service
 * convertLegacyRadioCombinationsMatrixToHidl():
 *   u32 num_radio_combinations;
 *   repeat num_radio_combinations times:
 *     u32 num_radio_configurations;
 *     repeat num_radio_configurations times:
 *       u32 band;          // 1=2.4G, 2=5G, 4=6G
 *       u32 antenna_mode;  // 2=2x2
 */
int HalGetSupportedRadioCombinationsMatrix(void *handle, uint32_t max_size,
                                           uint32_t *size, void *matrix) {
    if (!handle || !size || !matrix)
        return kWifiErrorInvalidArgs;

    auto *info = static_cast<WifiInfo *>(handle);
    pthread_mutex_lock(info->mutex);
    const bool has_6g = Has6GHzChannelsLocked(info);
    pthread_mutex_unlock(info->mutex);

    struct ComboSpec {
        uint32_t count;
        WifiRadioConfig cfgs[2];
    };

    const ComboSpec base_combos[] = {
        {1, {{kWifiBand24GHz, kWifiAntenna2x2}, {0, 0}}},
        {1, {{kWifiBand5GHz, kWifiAntenna2x2}, {0, 0}}},
        {2, {{kWifiBand24GHz, kWifiAntenna2x2}, {kWifiBand5GHz, kWifiAntenna2x2}}},
        {2, {{kWifiBand5GHz, kWifiAntenna2x2}, {kWifiBand5GHz, kWifiAntenna2x2}}},
    };
    const ComboSpec ext6g_combos[] = {
        {1, {{kWifiBand6GHz, kWifiAntenna2x2}, {0, 0}}},
        {2, {{kWifiBand24GHz, kWifiAntenna2x2}, {kWifiBand6GHz, kWifiAntenna2x2}}},
        {2, {{kWifiBand5GHz, kWifiAntenna2x2}, {kWifiBand6GHz, kWifiAntenna2x2}}},
    };

    uint32_t total_combos = 0;
    uint32_t needed = sizeof(uint32_t);
    for (const auto &c : base_combos) {
        total_combos++;
        needed += static_cast<uint32_t>(sizeof(uint32_t) + c.count * sizeof(WifiRadioConfig));
    }
    if (has_6g) {
        for (const auto &c : ext6g_combos) {
            total_combos++;
            needed += static_cast<uint32_t>(sizeof(uint32_t) + c.count * sizeof(WifiRadioConfig));
        }
    }

    if (needed > max_size)
        return kWifiErrorOutOfMemory;

    auto *out = static_cast<uint8_t *>(matrix);
    auto emit_u32 = [&out](uint32_t v) {
        memcpy(out, &v, sizeof(v));
        out += sizeof(v);
    };
    auto emit_combo = [&emit_u32, &out](const ComboSpec &c) {
        emit_u32(c.count);
        memcpy(out, c.cfgs, c.count * sizeof(WifiRadioConfig));
        out += c.count * sizeof(WifiRadioConfig);
    };

    emit_u32(total_combos);
    for (const auto &c : base_combos)
        emit_combo(c);
    if (has_6g) {
        for (const auto &c : ext6g_combos)
            emit_combo(c);
    }

    *size = needed;
    __android_log_print(kLogInfo, kLogTag,
                        "wifi_get_supported_radio_combinations_matrix: combos=%u has_6g=%d size=%u",
                        total_combos, has_6g ? 1 : 0, needed);
    return kWifiSuccess;
}

// OS4 HIDL 1.6. Use one implementation for the entire lifetime of all
// opaque Wi-Fi handles. DriverTool and /dev/wlan stay in this library.
using InitTable = int (*)(void **);
static InitTable vendor_init;
static int vendor_once;  // bionic pthread_once_t, PTHREAD_ONCE_INIT = 0

static void LoadKiwiHal() {
    constexpr int kRtldNow = 2;
    void *lib = dlopen("/vendor/lib64/libwifi-kiwi.so", kRtldNow);
    if (!lib) {
        __android_log_print(kLogInfo, kLogTag, "Kiwi HAL unavailable: %s", dlerror());
        return;
    }
    vendor_init = reinterpret_cast<InitTable>(dlsym(lib, "init_wifi_vendor_hal_func_table"));
    if (!vendor_init) {
        __android_log_print(kLogError, kLogTag, "Kiwi HAL entry missing: %s", dlerror());
        dlclose(lib);
    }
    // Retain the successful dlopen reference for callbacks and event threads.
}

static bool InstallKiwiTable(void **table, InitTable init) {
    void *candidate[kWifiHalFnSlots] = {};
    if (!init || init(candidate) != kWifiSuccess)
        return false;

    // Core lifecycle, iface enumeration, GSCAN, link stats, ND and APF.
    constexpr size_t required[] = {0x000, 0x008, 0x010, 0x018, 0x050, 0x058,
                                   0x070, 0x078, 0x0a8, 0x0b0, 0x0b8, 0x0c0,
                                   0x1e0, 0x2b0, 0x2b8, 0x2c0};
    for (size_t offset : required) {
        if (!candidate[offset / sizeof(void *)]) {
            __android_log_print(kLogError, kLogTag, "Kiwi HAL missing slot %zu", offset);
            return false;
        }
    }
    for (size_t i = 0; i < kWifiHalFnSlots; ++i)
        table[i] = candidate[i] ? candidate[i] : reinterpret_cast<void *>(&HalStubNotSupported);
    return true;
}

}  // namespace

extern "C" {

int is_wifi_driver_loaded() {
    unsigned int idx = if_nametoindex("wlan0");
    if (idx != 0)
        property_set("wlan.driver.status", "ok");
    return idx != 0 ? 1 : 0;
}

int wifi_load_driver() {
    constexpr int kEnoent = 2, kEagain = 11;
    int rc = -kEnoent;
    bool notified = false;
    __android_log_print(kLogInfo, kLogTag, "wifi_load_driver: requesting ON");
    for (int i = 0; i < 100; ++i) {
        if (!notified) {
            rc = SetDriverState("ON");
            if (rc && rc != -kEnoent && rc != -kEagain && rc != -kEintr)
                break;
            notified = rc == 0;
            if (notified)
                __android_log_print(kLogInfo, kLogTag,
                                    "wifi_load_driver: ON accepted on attempt %d", i + 1);
        }
        if (notified && is_wifi_driver_loaded()) {
            __android_log_print(kLogInfo, kLogTag,
                                "wifi_load_driver: wlan0 ready on attempt %d", i + 1);
            return 0;
        }
        usleep(50000);
    }
    if (notified) {
        __android_log_print(kLogError, kLogTag,
                            "wifi_load_driver: timed out waiting for wlan0 after ON");
        SetDriverState("OFF");
    } else {
        __android_log_print(kLogError, kLogTag, "wifi_load_driver: /dev/wlan ON rc=%d", rc);
    }
    property_set("wlan.driver.status", "failed");
    return -1;
}

int wifi_unload_driver() {
    int rc = SetDriverState("OFF");
    if (rc)
        __android_log_print(kLogError, kLogTag, "wifi_unload_driver: /dev/wlan OFF rc=%d", rc);
    return rc ? -1 : 0;
}

int wifi_reinstall_driver() {
    return wifi_load_driver();
}

const char *wifi_get_fw_path(int /*fw_type*/) {
    return nullptr;
}

int wifi_change_fw_path(const char * /*fwpath*/) {
    return 0;
}

int init_wifi_vendor_hal_func_table(void **fn_table) {
    if (!fn_table)
        return kWifiErrorUnknown;

    pthread_once(&vendor_once, LoadKiwiHal);
    if (vendor_init != &init_wifi_vendor_hal_func_table &&
        InstallKiwiTable(fn_table, vendor_init)) {
        __android_log_print(kLogInfo, kLogTag, "Kiwi vendor HAL table installed");
        return kWifiSuccess;
    }

    void *stub = reinterpret_cast<void *>(&HalStubNotSupported);
    for (size_t i = 0; i < kWifiHalFnSlots; i++)
        fn_table[i] = stub;

    auto set_slot = [fn_table](size_t byte_offset, auto fn_ptr) {
        fn_table[byte_offset / sizeof(void *)] = reinterpret_cast<void *>(fn_ptr);
    };

    set_slot(0x000, &HalInitialize);
    set_slot(0x008, &HalWaitForDriverReady);
    set_slot(0x010, &HalCleanup);
    set_slot(0x018, &HalEventLoop);
    set_slot(0x028, &HalGetSupportedFeatureSet);
    set_slot(0x030, &HalGetConcurrencyMatrix);
    set_slot(0x038, &HalSuccess);  // wifi_set_scanning_mac_oui
    set_slot(0x050, &HalGetIfaces);
    set_slot(0x058, &HalGetIfaceName);
    set_slot(0x060, &HalSuccess);  // wifi_set_iface_event_handler
    set_slot(0x068, &HalSuccess);  // wifi_reset_iface_event_handler
    set_slot(0x0c8, &HalGetValidChannels);
    set_slot(0x100, &HalSuccess);  // wifi_set_nodfs_flag
    set_slot(0x108, &HalSuccess);  // wifi_start_logging
    set_slot(0x120, &HalSetCountryCode);
    set_slot(0x130, &HalSuccess);  // wifi_set_log_handler
    set_slot(0x138, &HalSuccess);  // wifi_reset_log_handler
    set_slot(0x140, &HalSuccess);  // wifi_set_alert_handler
    set_slot(0x148, &HalSuccess);  // wifi_reset_alert_handler
    set_slot(0x150, &HalGetFirmwareVersion);
    set_slot(0x158, &HalGetRingBuffersStatus);
    set_slot(0x160, &HalGetLoggerFeatureSet);
    set_slot(0x190, &HalGetDriverVersion);
    set_slot(0x1f0, &HalSuccess);  // wifi_set_tx_power_scenario
    set_slot(0x2a0, &HalSuccess);  // wifi_reset_tx_power_scenario
    set_slot(0x2a8, &HalSuccess);  // wifi_set_latency_mode
    set_slot(0x2e0, &HalSuccess);  // wifi_set_radio_mode_change_handler
    set_slot(0x2e8, &HalSuccess);  // wifi_set_subsystem_restart_handler
    set_slot(0x2f0, &HalSuccess);  // wifi_select_tx_power_scenario
    set_slot(0x308, &HalVirtualInterfaceCreate);
    set_slot(0x310, &HalVirtualInterfaceDelete);
    set_slot(0x318, &HalSuccess);  // wifi_set_coex_unsafe_channels
    set_slot(0x338, &HalSuccess);  // wifi_set_voip_optimization_mode
    set_slot(0x340, &HalSuccess);  // wifi_set_dtim_config
    set_slot(0x348, &HalSuccess);  // wifi_set_multi_sta_primary_connection / noop
    set_slot(0x390, &HalSuccess);  // wifi_set_scan_mode
    set_slot(0x398, &HalGetUsableChannels);
    set_slot(0x3b0, &HalGetSupportedRadioCombinationsMatrix);

    __android_log_print(kLogInfo, kLogTag,
                        "init_wifi_vendor_hal_func_table: vermeer qcacld-kiwi-v2 nl80211 HAL initialized (DBS/HBS Dual-STA)");
    return kWifiSuccess;
}

}  // extern "C"

namespace android {
namespace wifi_hal {

class DriverTool {
public:
    static const int kFirmwareModeSta;
    static const int kFirmwareModeAp;
    static const int kFirmwareModeP2p;

    DriverTool() = default;
    virtual ~DriverTool() = default;

    virtual bool LoadDriver();
    virtual bool UnloadDriver();
    virtual bool IsDriverLoaded();
    virtual bool reinstallDriver();
    virtual bool IsFirmwareModeChangeNeeded(int mode);
    virtual bool ChangeFirmwareMode(int mode);
};

const int DriverTool::kFirmwareModeSta = 0;
const int DriverTool::kFirmwareModeAp = 1;
const int DriverTool::kFirmwareModeP2p = 2;

bool DriverTool::LoadDriver() {
    return wifi_load_driver() == 0;
}

bool DriverTool::UnloadDriver() {
    return wifi_unload_driver() == 0;
}

bool DriverTool::IsDriverLoaded() {
    return is_wifi_driver_loaded() != 0;
}

bool DriverTool::reinstallDriver() {
    return wifi_load_driver() == 0;
}

bool DriverTool::IsFirmwareModeChangeNeeded(int /*mode*/) {
    return false;
}

bool DriverTool::ChangeFirmwareMode(int /*mode*/) {
    return true;
}

}  // namespace wifi_hal
}  // namespace android
