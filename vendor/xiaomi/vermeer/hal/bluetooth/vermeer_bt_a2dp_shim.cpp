// SPDX-License-Identifier: Apache-2.0
/*
 * Vermeer Bluetooth A2DP Software Encoder Shim (LHDCv5 + LDAC enablement).
 *
 * Deployed as /apex/com.android.bt/lib64/vendor.qti.hardware.btconfigstore@1.0.so
 * (via APEX overlay) so it loads cleanly into com.android.bluetooth alongside
 * libbluetooth_jni.so without replacing the 16 MB stock JNI library.
 *
 * Background:
 *  - Stock Vermeer libbluetooth_jni.so ships with no-op stubs for
 *    a2dp_vendor_lhdcv5_encoder_* (it assumes Qualcomm ADSP hardware offload,
 *    which does not exist on mainline Linux 6.18 AudioReach/btlinux).
 *  - Stock A2dpCodecs::init() disables the real built-in Sony LDAC software
 *    encoder unless ControllerAddOnFeatures byte 1 bit 3 (0x08) is set, which
 *    QTI btconfigstore@2.0 cannot report under Linux HCI User Channel.
 *
 * At library load time this shim:
 *  1. Exports the single btconfigstore@1.0::IBTConfigStore::getService symbol
 *     imported by libbluetooth_jni.so (safe nullptr fallback; @2.0 is primary).
 *  2. Dynamically locates and verifies the LHDCv5 stub tA2DP_ENCODER_INTERFACE
 *     table in libbluetooth_jni.so and replaces its 8 callbacks with a real
 *     LHDCv5 software encoder backed by the Apache-2.0 C99 LHDCv5 core
 *     (44.1 / 48 / 96 / 192 kHz, 16-bit & 24-bit packed PCM).
 *  3. Dynamically locates and wraps controller->get_add_on_features in
 *     libbluetooth_jni.so to assert the LDAC capability bit (byte 1 bit 3) so
 *     the stock LDAC software encoder is also enabled.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lhdcv5_enc.h"

/* Minimal freestanding declarations matching Bionic ABI (no external NDK). */
extern "C" {

#define ANDROID_LOG_DEBUG 3
#define ANDROID_LOG_INFO 4
#define ANDROID_LOG_WARN 5
#define ANDROID_LOG_ERROR 6

int __android_log_print(int prio, const char *tag, const char *fmt, ...);

void *malloc(size_t size);
void free(void *ptr);
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
const char *strstr(const char *haystack, const char *needle);

#define PROT_READ 0x1
#define PROT_WRITE 0x2
int mprotect(void *addr, size_t len, int prot);

#define _SC_PAGESIZE 39
long sysconf(int name);

typedef struct {
  int32_t value;
  char pad[36];
} pthread_mutex_t;

int pthread_mutex_lock(pthread_mutex_t *mutex);
int pthread_mutex_unlock(pthread_mutex_t *mutex);

/* Elf64 program header & dl_iterate_phdr definitions (AArch64 Linux/Bionic). */
typedef uint16_t Elf64_Half;
typedef uint32_t Elf64_Word;
typedef uint64_t Elf64_Addr;
typedef uint64_t Elf64_Off;
typedef uint64_t Elf64_Xword;

typedef struct {
  Elf64_Word p_type;
  Elf64_Word p_flags;
  Elf64_Off p_offset;
  Elf64_Addr p_vaddr;
  Elf64_Addr p_paddr;
  Elf64_Xword p_filesz;
  Elf64_Xword p_memsz;
  Elf64_Xword p_align;
} Elf64_Phdr;

struct dl_phdr_info {
  Elf64_Addr dlpi_addr;
  const char *dlpi_name;
  const Elf64_Phdr *dlpi_phdr;
  Elf64_Half dlpi_phnum;
  unsigned long long dlpi_adds;
  unsigned long long dlpi_subs;
  size_t dlpi_tls_modid;
  void *dlpi_tls_data;
};

int dl_iterate_phdr(int (*callback)(struct dl_phdr_info *info, size_t size, void *data),
                    void *data);

#define PT_LOAD 1u
#define PF_X 0x1u
#define PF_W 0x2u
#define PF_R 0x4u

}  // extern "C"

/* -------------------------------------------------------------------------- */
/* Required btconfigstore@1.0 fallback symbol (returns null sp<IBTConfigStore>)*/
/* -------------------------------------------------------------------------- */
/*
 * Signature in libbluetooth_jni.so:
 *   android::sp<IBTConfigStore>
 *   vendor::qti::hardware::btconfigstore::V1_0::IBTConfigStore::getService(
 *       const std::string&, bool)
 * In AArch64 AAPCS64, non-trivial sp<> is returned via indirect register x8.
 */
__asm__(
    ".text\n"
    ".align 2\n"
    ".globl _ZN6vendor3qti8hardware13btconfigstore4V1_014IBTConfigStore10getServiceERKNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb\n"
    ".type _ZN6vendor3qti8hardware13btconfigstore4V1_014IBTConfigStore10getServiceERKNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb, %function\n"
    "_ZN6vendor3qti8hardware13btconfigstore4V1_014IBTConfigStore10getServiceERKNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb:\n"
    "  bti c\n"
    "  str xzr, [x8]\n"
    "  mov x0, x8\n"
    "  ret\n"
    ".size _ZN6vendor3qti8hardware13btconfigstore4V1_014IBTConfigStore10getServiceERKNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb, .-_ZN6vendor3qti8hardware13btconfigstore4V1_014IBTConfigStore10getServiceERKNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb\n");

namespace {

static const char *const kTag = "VermeerLHDCv5";

/* -------------------------------------------------------------------------- */
/* AOSP / Xiaomi libbluetooth_jni.so A2DP encoder ABI                         */
/* -------------------------------------------------------------------------- */

struct BT_HDR {
  uint16_t event;
  uint16_t len;
  uint16_t offset;
  uint16_t layer_specific;
  uint8_t data[];
};

struct tA2DP_ENCODER_INIT_PEER_PARAMS {
  uint8_t is_peer_edr;
  uint8_t peer_supports_3mbps;
  uint16_t peer_mtu;
};

/* Verified from libbluetooth_jni.so A2dpCodecConfig::getCodecConfig (0x8dbb40)
 * and A2dpCodecConfig::copyOutOtaCodecConfig (0x8db720). */
struct btav_a2dp_codec_config_t {
  int32_t codec_type;
  int32_t codec_priority;
  int32_t sample_rate;
  int32_t bits_per_sample;
  int32_t channel_mode;
  int32_t pad0;
  int64_t codec_specific_1;
  int64_t codec_specific_2;
  int64_t codec_specific_3;
  int64_t codec_specific_4;
};

static constexpr size_t kCodecConfigOffset = 0x60;
static constexpr size_t kOtaCodecConfigOffset = 0x178;

typedef uint32_t (*a2dp_source_read_callback_t)(uint8_t *p_buf, uint32_t len);
typedef bool (*a2dp_source_enqueue_callback_t)(BT_HDR *p_buf, size_t frames_n,
                                               uint32_t bytes_read);

struct tA2DP_ENCODER_INTERFACE {
  void (*encoder_init)(const tA2DP_ENCODER_INIT_PEER_PARAMS *p_peer_params,
                       void *a2dp_codec_config,
                       a2dp_source_read_callback_t read_callback,
                       a2dp_source_enqueue_callback_t enqueue_callback);
  void (*encoder_cleanup)(void);
  void (*feeding_reset)(void);
  void (*feeding_flush)(void);
  uint64_t (*get_encoder_interval_ms)(void);
  int (*get_effective_frame_size)(void);
  void (*send_frames)(uint64_t timestamp_us);
  void (*set_transmit_queue_length)(size_t transmit_queue_length);
};

/* LHDCv5 OTA constants (Savitech / AOSP a2dp_vendor_lhdcv5_constants.h) */
static constexpr uint32_t kLhdcVendorId = 0x0000053au;
static constexpr uint16_t kLhdcV5CodecId = 0x4c35u;
static constexpr uint8_t kLhdcV5CodecLen = 0x0du;

static constexpr uint8_t kLhdcSr44100 = 0x20u;
static constexpr uint8_t kLhdcSr48000 = 0x10u;
static constexpr uint8_t kLhdcSr96000 = 0x04u;
static constexpr uint8_t kLhdcSr192000 = 0x01u;

static constexpr uint8_t kLhdcBits16 = 0x04u;
static constexpr uint8_t kLhdcBits24 = 0x02u;
static constexpr uint8_t kLhdcBits32 = 0x01u;

static constexpr uint8_t kLhdcMaxBrMask = 0x30u;
static constexpr uint8_t kLhdcMaxBr1000k = 0x00u;
static constexpr uint8_t kLhdcMaxBr400k = 0x10u;
static constexpr uint8_t kLhdcMaxBr500k = 0x20u;
static constexpr uint8_t kLhdcMaxBr900k = 0x30u;

static constexpr uint8_t kLhdcMinBrMask = 0xc0u;
static constexpr uint8_t kLhdcMinBr64k = 0x00u;
static constexpr uint8_t kLhdcMinBr160k = 0x40u;
static constexpr uint8_t kLhdcMinBr256k = 0x80u;
static constexpr uint8_t kLhdcMinBr400k = 0xc0u;

static constexpr uint8_t kLhdcFeatureLL = 0x40u;

static constexpr uint8_t kLhdcHdrLatencyLow = 0x00u;
static constexpr uint8_t kLhdcHdrLatencyMid = 0x01u;

static constexpr uint16_t kAvdtMediaOffset = 24u; /* RTP(12)+L2CAP(4)+MPL(2)+pad */
static constexpr uint16_t kAvdtMediaHdrSize = 12u;
static constexpr uint16_t kLhdcMplHdrLen = 2u;
static constexpr uint64_t kEncoderIntervalMs = 20u;

/* Max input frame: 960 samples/ch * 2 ch * 4 bytes (32-bit worst-case) = 7680 B */
static constexpr size_t kMaxRawPcmFrameBytes = 960u * 2u * 4u;
static constexpr size_t kMaxPackedPcmFrameBytes = 960u * 2u * 3u;
static constexpr size_t kMaxEncodedPacketBytes = 2048u;

/* Static aligned context storage (~117 KiB for 192 kHz, zero heap churn). */
static constexpr size_t kEncMemCapacity = 160u * 1024u;
alignas(16) static uint8_t g_enc_mem[kEncMemCapacity];
alignas(16) static uint8_t g_raw_pcm_buf[kMaxRawPcmFrameBytes];
alignas(16) static uint8_t g_packed_pcm_buf[kMaxPackedPcmFrameBytes];
alignas(16) static uint8_t g_encoded_pkt_buf[kMaxEncodedPacketBytes];

static pthread_mutex_t g_enc_lock = {};

struct LhdcV5EncoderState {
  bool initialized;
  lhdcv5_enc_t *handle;
  a2dp_source_read_callback_t read_cb;
  a2dp_source_enqueue_callback_t enqueue_cb;

  uint32_t sample_rate;
  uint32_t input_bits;    /* 16, 24, or 32 from AudioFlinger/FMQ */
  uint32_t enc_bits;      /* 16 or 24 passed to lhdcv5_enc_encode */
  uint32_t samples_per_frame;
  uint32_t effective_mtu;

  uint32_t min_bitrate_inx;
  uint32_t max_bitrate_inx;
  uint32_t cur_bitrate_inx;
  bool abr_enabled;
  uint32_t abr_up_ticks;
  uint32_t abr_down_ticks;
  size_t tx_queue_len;

  uint8_t hdr_latency;
  uint8_t seq_num;
  uint32_t rtp_timestamp;

  uint64_t last_frame_us;
  double pending_samples;
  uint32_t pending_pcm_bytes;

  uint64_t total_frames_encoded;
  uint64_t total_packets_sent;
  uint64_t total_underruns;
};

static LhdcV5EncoderState g_state = {};

static uint32_t clamp_bitrate_for_mtu(uint32_t inx, uint32_t mtu,
                                      uint32_t sample_rate) {
  /*
   * Core encoder caps lossy target bitrate at 1000 kbps (LHDC_QUALITY_HIGH1=8).
   * At 44.1 kHz, one 240-sample frame spans 5.442 ms (~8.8% larger than 5.0 ms
   * at 48/96/192 kHz), so 1000 kbps produces 682 B frames vs 626 B at 48k+.
   * Clamp index so a single encoded frame always fits inside effective MTU.
   */
  static const uint32_t kKbps44k[9] = {64, 160, 192, 240, 320, 400, 480, 900, 1000};
  static const uint32_t kKbps48k[9] = {64, 160, 192, 256, 320, 400, 500, 900, 1000};
  const uint32_t *tbl = (sample_rate == LHDC_SR_44100HZ) ? kKbps44k : kKbps48k;
  uint32_t spf = (sample_rate == LHDC_SR_192000HZ)
                     ? 960u
                     : ((sample_rate == LHDC_SR_96000HZ) ? 480u : 240u);

  if (inx > LHDC_QUALITY_HIGH1) inx = LHDC_QUALITY_HIGH1;
  while (inx > LHDC_QUALITY_LOW0) {
    /* Worst-case single encoded frame bytes: bitrate/8 * (spf/sr) + 8 B margin. */
    uint64_t frame_bytes =
        (static_cast<uint64_t>(tbl[inx]) * 1000u * spf) / (8u * sample_rate) + 8u;
    if (frame_bytes <= mtu) break;
    inx--;
  }
  return inx;
}

static bool init_encoder_locked(void) {
  size_t need = lhdcv5_enc_context_size();
  if (need > sizeof(g_enc_mem)) {
    __android_log_print(ANDROID_LOG_ERROR, kTag,
                        "encoder context too large: need=%zu cap=%zu", need,
                        sizeof(g_enc_mem));
    return false;
  }

  lhdcv5_enc_t *h = lhdcv5_enc_setup_mem(g_enc_mem, LHDC_VERSION_1);
  if (!h) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "lhdcv5_enc_setup_mem failed");
    return false;
  }

  lhdcv5_enc_set_min_bitrate_index(h, g_state.min_bitrate_inx);
  lhdcv5_enc_set_max_bitrate_index(h, g_state.max_bitrate_inx);

  uint32_t init_inx = g_state.cur_bitrate_inx;
  if (init_inx < g_state.min_bitrate_inx) init_inx = g_state.min_bitrate_inx;
  if (init_inx > g_state.max_bitrate_inx) init_inx = g_state.max_bitrate_inx;
  g_state.cur_bitrate_inx = init_inx;

  int32_t rc = lhdcv5_enc_init_encoder(
      h, g_state.sample_rate, g_state.enc_bits, init_inx, g_state.effective_mtu,
      LHDC_ENC_INTERVAL_20MS);
  if (rc != LHDC_FRET_SUCCESS) {
    __android_log_print(ANDROID_LOG_ERROR, kTag,
                        "lhdcv5_enc_init_encoder failed rc=%d sr=%u bits=%u inx=%u mtu=%u",
                        rc, g_state.sample_rate, g_state.enc_bits, init_inx,
                        g_state.effective_mtu);
    return false;
  }

  uint32_t block = 0;
  rc = lhdcv5_enc_get_block_size(h, &block);
  if (rc != LHDC_FRET_SUCCESS || block == 0 || block > 960u) {
    __android_log_print(ANDROID_LOG_ERROR, kTag,
                        "lhdcv5_enc_get_block_size failed rc=%d block=%u", rc, block);
    return false;
  }

  g_state.handle = h;
  g_state.samples_per_frame = block;
  g_state.pending_pcm_bytes = 0;
  g_state.initialized = true;
  return true;
}

static void vermeer_lhdcv5_encoder_init(
    const tA2DP_ENCODER_INIT_PEER_PARAMS *p_peer_params, void *a2dp_codec_config,
    a2dp_source_read_callback_t read_callback,
    a2dp_source_enqueue_callback_t enqueue_callback) {
  if (!p_peer_params || !a2dp_codec_config || !read_callback || !enqueue_callback) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "encoder_init: null parameter");
    return;
  }

  pthread_mutex_lock(&g_enc_lock);

  memset(&g_state, 0, sizeof(g_state));
  g_state.read_cb = read_callback;
  g_state.enqueue_cb = enqueue_callback;

  /* Parse OTA codec config at A2dpCodecConfig + 0x178 if valid LHDCv5 header. */
  const uint8_t *ota =
      reinterpret_cast<const uint8_t *>(a2dp_codec_config) + kOtaCodecConfigOffset;
  uint32_t ota_vendor = 0;
  uint16_t ota_codec = 0;
  memcpy(&ota_vendor, ota + 3, sizeof(ota_vendor));
  memcpy(&ota_codec, ota + 7, sizeof(ota_codec));
  bool ota_valid =
      (ota[0] == kLhdcV5CodecLen && ota[2] == 0xffu && ota_vendor == kLhdcVendorId &&
       ota_codec == kLhdcV5CodecId);

  /* Also inspect btav_a2dp_codec_config_t at A2dpCodecConfig + 0x60. */
  btav_a2dp_codec_config_t cfg = {};
  memcpy(&cfg,
         reinterpret_cast<const uint8_t *>(a2dp_codec_config) + kCodecConfigOffset,
         sizeof(cfg));

  uint32_t sample_rate = 0;
  uint32_t input_bits = 0;
  uint32_t min_br_inx = LHDC_QUALITY_LOW0;
  uint32_t max_br_inx = LHDC_QUALITY_HIGH1;
  uint8_t features = 0;

  if (ota_valid) {
    switch (ota[9] & 0x35u) {
      case kLhdcSr44100: sample_rate = LHDC_SR_44100HZ; break;
      case kLhdcSr48000: sample_rate = LHDC_SR_48000HZ; break;
      case kLhdcSr96000: sample_rate = LHDC_SR_96000HZ; break;
      case kLhdcSr192000: sample_rate = LHDC_SR_192000HZ; break;
      default: break;
    }
    switch (ota[10] & 0x07u) {
      case kLhdcBits16: input_bits = 16u; break;
      case kLhdcBits24: input_bits = 24u; break;
      case kLhdcBits32: input_bits = 32u; break;
      default: break;
    }
    switch (ota[10] & kLhdcMaxBrMask) {
      case kLhdcMaxBr400k: max_br_inx = LHDC_QUALITY_LOW; break;
      case kLhdcMaxBr500k: max_br_inx = LHDC_QUALITY_MID; break;
      case kLhdcMaxBr900k: max_br_inx = LHDC_QUALITY_HIGH; break;
      case kLhdcMaxBr1000k:
      default: max_br_inx = LHDC_QUALITY_HIGH1; break;
    }
    switch (ota[10] & kLhdcMinBrMask) {
      case kLhdcMinBr160k: min_br_inx = LHDC_QUALITY_LOW1; break;
      case kLhdcMinBr256k: min_br_inx = LHDC_QUALITY_LOW3; break;
      case kLhdcMinBr400k: min_br_inx = LHDC_QUALITY_LOW; break;
      case kLhdcMinBr64k:
      default: min_br_inx = LHDC_QUALITY_LOW0; break;
    }
    features = ota[12];
  }

  /* Fallback to btav_a2dp_codec_config_t if OTA fields were unexpected. */
  if (sample_rate == 0) {
    switch (cfg.sample_rate) {
      case 0x01: sample_rate = LHDC_SR_44100HZ; break;
      case 0x02: sample_rate = LHDC_SR_48000HZ; break;
      case 0x08: sample_rate = LHDC_SR_96000HZ; break;
      case 0x20: sample_rate = LHDC_SR_192000HZ; break;
      default: sample_rate = LHDC_SR_48000HZ; break;
    }
  }
  if (input_bits == 0) {
    switch (cfg.bits_per_sample) {
      case 0x01: input_bits = 16u; break;
      case 0x02: input_bits = 24u; break;
      case 0x04: input_bits = 32u; break;
      default: input_bits = 24u; break;
    }
  }

  /* Compute effective AVDTP payload MTU matching link rate & peer MTU. */
  uint32_t max_link_mtu =
      p_peer_params->is_peer_edr
          ? (p_peer_params->peer_supports_3mbps ? LHDC_MTU_3MBPS : LHDC_MTU_2MBPS)
          : LHDC_MTU_MIN;
  uint32_t peer_mtu = p_peer_params->peer_mtu;
  if (peer_mtu > kAvdtMediaHdrSize + kLhdcMplHdrLen) {
    peer_mtu -= (kAvdtMediaHdrSize + kLhdcMplHdrLen);
  } else {
    peer_mtu = LHDC_MTU_2MBPS;
  }
  uint32_t eff_mtu = (peer_mtu < max_link_mtu) ? peer_mtu : max_link_mtu;
  if (eff_mtu < LHDC_MTU_MIN) eff_mtu = LHDC_MTU_MIN;
  if (eff_mtu > 1008u) eff_mtu = 1008u;

  max_br_inx = clamp_bitrate_for_mtu(max_br_inx, eff_mtu, sample_rate);
  if (min_br_inx > LHDC_QUALITY_LOW) min_br_inx = LHDC_QUALITY_LOW;
  if (min_br_inx > max_br_inx) min_br_inx = max_br_inx;

  /* Decode quality mode from codec_specific_1 (0x8000 | qm, 0..8 fixed, 9 ABR). */
  bool abr = true;
  uint32_t target_inx = (sample_rate >= LHDC_SR_96000HZ) ? LHDC_QUALITY_MID
                                                         : LHDC_QUALITY_LOW;
  if ((cfg.codec_specific_1 & 0xc000LL) == 0x8000LL) {
    uint32_t qm = static_cast<uint32_t>(cfg.codec_specific_1 & 0xffLL);
    if (qm <= LHDC_QUALITY_HIGH1) {
      abr = false;
      target_inx = qm;
    } else if (qm == 9u) {
      abr = true;
      target_inx = (sample_rate >= LHDC_SR_96000HZ) ? LHDC_QUALITY_MID
                                                    : LHDC_QUALITY_LOW;
    }
  }
  target_inx = clamp_bitrate_for_mtu(target_inx, eff_mtu, sample_rate);
  if (target_inx < min_br_inx) target_inx = min_br_inx;
  if (target_inx > max_br_inx) target_inx = max_br_inx;

  g_state.sample_rate = sample_rate;
  g_state.input_bits = input_bits;
  g_state.enc_bits = (input_bits == 16u) ? LHDCBT_SMPL_FMT_S16 : LHDCBT_SMPL_FMT_S24;
  g_state.effective_mtu = eff_mtu;
  g_state.min_bitrate_inx = min_br_inx;
  g_state.max_bitrate_inx = max_br_inx;
  g_state.cur_bitrate_inx = target_inx;
  g_state.abr_enabled = abr;
  g_state.hdr_latency =
      (features & kLhdcFeatureLL) ? kLhdcHdrLatencyLow : kLhdcHdrLatencyMid;

  bool ok = init_encoder_locked();
  __android_log_print(
      ANDROID_LOG_INFO, kTag,
      "encoder_init ok=%d ota=%d sr=%u in_bits=%u enc_bits=%u block=%u mtu=%u "
      "(peer_mtu=%u edr=%u 3mbps=%u) br_inx=%u [%u..%u] abr=%d cs1=0x%llx feat=0x%02x",
      ok ? 1 : 0, ota_valid ? 1 : 0, g_state.sample_rate, g_state.input_bits,
      g_state.enc_bits, g_state.samples_per_frame, g_state.effective_mtu,
      p_peer_params->peer_mtu, p_peer_params->is_peer_edr,
      p_peer_params->peer_supports_3mbps, g_state.cur_bitrate_inx,
      g_state.min_bitrate_inx, g_state.max_bitrate_inx, g_state.abr_enabled ? 1 : 0,
      static_cast<unsigned long long>(cfg.codec_specific_1), features);

  pthread_mutex_unlock(&g_enc_lock);
}

static void vermeer_lhdcv5_encoder_cleanup(void) {
  pthread_mutex_lock(&g_enc_lock);
  if (g_state.initialized) {
    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "encoder_cleanup sr=%u frames=%llu pkts=%llu underruns=%llu",
        g_state.sample_rate,
        static_cast<unsigned long long>(g_state.total_frames_encoded),
        static_cast<unsigned long long>(g_state.total_packets_sent),
        static_cast<unsigned long long>(g_state.total_underruns));
  }
  memset(&g_state, 0, sizeof(g_state));
  pthread_mutex_unlock(&g_enc_lock);
}

static void vermeer_lhdcv5_feeding_reset(void) {
  pthread_mutex_lock(&g_enc_lock);
  g_state.last_frame_us = 0;
  g_state.pending_samples = 0.0;
  g_state.pending_pcm_bytes = 0;
  g_state.abr_up_ticks = 0;
  g_state.abr_down_ticks = 0;
  if (g_state.initialized) {
    init_encoder_locked();
  }
  pthread_mutex_unlock(&g_enc_lock);
}

static void vermeer_lhdcv5_feeding_flush(void) {
  pthread_mutex_lock(&g_enc_lock);
  if (g_state.initialized && g_state.read_cb && g_state.samples_per_frame > 0) {
    uint32_t frame_bytes = g_state.samples_per_frame * 2u * (g_state.input_bits / 8u);
    if (frame_bytes > 0 && frame_bytes <= sizeof(g_raw_pcm_buf)) {
      /* Drain up to 8 frames (40 ms) of stale buffered PCM on stop/flush. */
      for (int i = 0; i < 8; i++) {
        uint32_t n = g_state.read_cb(g_raw_pcm_buf, frame_bytes);
        if (n < frame_bytes) break;
      }
    }
  }
  g_state.pending_samples = 0.0;
  g_state.pending_pcm_bytes = 0;
  pthread_mutex_unlock(&g_enc_lock);
}

static uint64_t vermeer_lhdcv5_get_encoder_interval_ms(void) {
  return kEncoderIntervalMs;
}

static int vermeer_lhdcv5_get_effective_frame_size(void) {
  pthread_mutex_lock(&g_enc_lock);
  int mtu = g_state.initialized ? static_cast<int>(g_state.effective_mtu)
                                : static_cast<int>(LHDC_MTU_2MBPS);
  pthread_mutex_unlock(&g_enc_lock);
  return mtu;
}

static void vermeer_lhdcv5_set_transmit_queue_length(size_t transmit_queue_length) {
  pthread_mutex_lock(&g_enc_lock);
  g_state.tx_queue_len = transmit_queue_length;
  pthread_mutex_unlock(&g_enc_lock);
}

static void maybe_update_abr_locked(void) {
  if (!g_state.abr_enabled || !g_state.handle) return;

  if (g_state.tx_queue_len >= 4u) {
    g_state.abr_up_ticks = 0;
    g_state.abr_down_ticks++;
    if (g_state.abr_down_ticks >= 4u &&
        g_state.cur_bitrate_inx > g_state.min_bitrate_inx) {
      g_state.abr_down_ticks = 0;
      g_state.cur_bitrate_inx--;
      lhdcv5_enc_set_bitrate_index(g_state.handle, g_state.cur_bitrate_inx, true);
    }
  } else if (g_state.tx_queue_len == 0u) {
    g_state.abr_down_ticks = 0;
    g_state.abr_up_ticks++;
    /* Step up cautiously every ~4 seconds (200 ticks * 20 ms) up to max. */
    uint32_t abr_ceiling = g_state.max_bitrate_inx;
    if (abr_ceiling > LHDC_QUALITY_HIGH) abr_ceiling = LHDC_QUALITY_HIGH;
    if (g_state.abr_up_ticks >= 200u && g_state.cur_bitrate_inx < abr_ceiling) {
      g_state.abr_up_ticks = 0;
      g_state.cur_bitrate_inx++;
      lhdcv5_enc_set_bitrate_index(g_state.handle, g_state.cur_bitrate_inx, true);
    }
  } else {
    g_state.abr_down_ticks = 0;
  }
}

static void pack_s32_to_s24(const uint8_t *src, uint8_t *dst, uint32_t num_samples) {
  for (uint32_t i = 0; i < num_samples; i++) {
    dst[i * 3 + 0] = src[i * 4 + 1];
    dst[i * 3 + 1] = src[i * 4 + 2];
    dst[i * 3 + 2] = src[i * 4 + 3];
  }
}

static void vermeer_lhdcv5_send_frames(uint64_t timestamp_us) {
  pthread_mutex_lock(&g_enc_lock);
  if (!g_state.initialized || !g_state.handle || !g_state.read_cb ||
      !g_state.enqueue_cb || g_state.samples_per_frame == 0) {
    pthread_mutex_unlock(&g_enc_lock);
    return;
  }

  uint64_t delta_us = kEncoderIntervalMs * 1000u;
  if (g_state.last_frame_us != 0 && timestamp_us >= g_state.last_frame_us) {
    delta_us = timestamp_us - g_state.last_frame_us;
    if (delta_us > 100000u) {
      /* Clamp after long pause/jitter so we do not burst stale frames. */
      delta_us = kEncoderIntervalMs * 1000u;
    }
  }
  g_state.last_frame_us = timestamp_us;

  g_state.pending_samples +=
      (static_cast<double>(delta_us) * static_cast<double>(g_state.sample_rate)) /
      1000000.0;

  uint32_t spf = g_state.samples_per_frame;
  uint32_t frames_to_send = static_cast<uint32_t>(g_state.pending_samples / spf);
  if (frames_to_send > 8u) {
    frames_to_send = 8u;
    g_state.pending_samples = static_cast<double>(frames_to_send * spf);
  }
  if (frames_to_send == 0u) {
    pthread_mutex_unlock(&g_enc_lock);
    return;
  }
  g_state.pending_samples -= static_cast<double>(frames_to_send * spf);

  maybe_update_abr_locked();

  uint32_t in_frame_bytes = spf * 2u * (g_state.input_bits / 8u);
  uint32_t enc_frame_bytes = spf * 2u * (g_state.enc_bits / 8u);
  if (in_frame_bytes > sizeof(g_raw_pcm_buf) ||
      enc_frame_bytes > sizeof(g_packed_pcm_buf)) {
    pthread_mutex_unlock(&g_enc_lock);
    return;
  }

  for (uint32_t f = 0; f < frames_to_send; f++) {
    uint32_t got = g_state.read_cb(g_raw_pcm_buf, in_frame_bytes);
    if (got == 0u) {
      /* Underrun: put remaining frames back (capped at 1 tick) and yield. */
      g_state.total_underruns++;
      double rem = static_cast<double>((frames_to_send - f) * spf);
      double max_carry =
          static_cast<double>(g_state.sample_rate) * (kEncoderIntervalMs / 1000.0);
      g_state.pending_samples += rem;
      if (g_state.pending_samples > max_carry) {
        g_state.pending_samples = max_carry;
      }
      break;
    }
    if (got < in_frame_bytes) {
      memset(g_raw_pcm_buf + got, 0, in_frame_bytes - got);
    }

    const uint8_t *enc_in = g_raw_pcm_buf;
    if (g_state.input_bits == 32u) {
      pack_s32_to_s24(g_raw_pcm_buf, g_packed_pcm_buf, spf * 2u);
      enc_in = g_packed_pcm_buf;
    }

    g_state.pending_pcm_bytes += got;

    uint32_t written_bytes = 0;
    uint32_t written_frames = 0;
    int32_t rc = lhdcv5_enc_encode(g_state.handle, enc_in, enc_frame_bytes,
                                   g_encoded_pkt_buf, sizeof(g_encoded_pkt_buf),
                                   &written_bytes, &written_frames);
    if (rc != LHDC_FRET_SUCCESS) {
      __android_log_print(ANDROID_LOG_ERROR, kTag,
                          "lhdcv5_enc_encode failed rc=%d sr=%u bits=%u", rc,
                          g_state.sample_rate, g_state.enc_bits);
      break;
    }
    g_state.total_frames_encoded++;

    if (written_bytes > 0u && written_frames > 0u &&
        written_bytes <= sizeof(g_encoded_pkt_buf)) {
      size_t alloc_size = sizeof(BT_HDR) + kAvdtMediaOffset + written_bytes;
      BT_HDR *p_buf = static_cast<BT_HDR *>(malloc(alloc_size));
      if (!p_buf) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "malloc(%zu) failed for BT_HDR", alloc_size);
        break;
      }
      p_buf->event = 0;
      p_buf->len = static_cast<uint16_t>(written_bytes);
      p_buf->offset = kAvdtMediaOffset;

      /*
       * A2DP_VendorBuildCodecHeaderLhdcV5 prepends 2 bytes from layer_specific:
       *   byte 0 = (written_frames << 2) | (latency & 0x03)
       *   byte 1 = sequence_number (uint8_t wrapping)
       * A2DP_VendorGetPacketTimestampLhdcV5 reads uint32_t from p_buf->data[0..3].
       */
      uint8_t hdr0 = static_cast<uint8_t>(((written_frames & 0x3fu) << 2) |
                                          (g_state.hdr_latency & 0x03u));
      uint8_t seqno = g_state.seq_num++;
      p_buf->layer_specific =
          static_cast<uint16_t>((static_cast<uint16_t>(seqno) << 8) | hdr0);

      uint32_t ts = g_state.rtp_timestamp;
      memcpy(p_buf->data, &ts, sizeof(ts));
      g_state.rtp_timestamp += written_frames * spf;

      memcpy(p_buf->data + p_buf->offset, g_encoded_pkt_buf, written_bytes);

      uint32_t consumed_pcm = g_state.pending_pcm_bytes;
      g_state.pending_pcm_bytes = 0;
      g_state.total_packets_sent++;

      if (g_state.total_packets_sent == 1u) {
        __android_log_print(
            ANDROID_LOG_INFO, kTag,
            "first LHDCv5 packet sent: sr=%u bits=%u bytes=%u frames=%u hdr=0x%04x",
            g_state.sample_rate, g_state.enc_bits, written_bytes, written_frames,
            p_buf->layer_specific);
      }

      /* Release lock while invoking Bluetooth stack enqueue callback? No,
       * enqueue_callback is non-reentrant with encoder calls on the media
       * worker thread and always takes ownership of p_buf. */
      bool cont = g_state.enqueue_cb(p_buf, written_frames, consumed_pcm);
      if (!cont) {
        break;
      }
    }
  }

  pthread_mutex_unlock(&g_enc_lock);
}

/* -------------------------------------------------------------------------- */
/* Dynamic libbluetooth_jni.so discovery & safe RELRO patching                */
/* -------------------------------------------------------------------------- */

struct LoadedModule {
  uintptr_t base;
  uintptr_t text_start;
  uintptr_t text_end;
  uintptr_t ro_start;
  uintptr_t ro_end;
  uintptr_t rw_start;
  uintptr_t rw_end;
  bool found;
};

static int find_bt_jni_cb(struct dl_phdr_info *info, size_t, void *data) {
  if (!info->dlpi_name || !strstr(info->dlpi_name, "libbluetooth_jni.so")) {
    return 0;
  }
  LoadedModule *m = static_cast<LoadedModule *>(data);
  m->base = static_cast<uintptr_t>(info->dlpi_addr);
  for (Elf64_Half i = 0; i < info->dlpi_phnum; i++) {
    const Elf64_Phdr &ph = info->dlpi_phdr[i];
    if (ph.p_type != PT_LOAD) continue;
    uintptr_t seg_start = m->base + static_cast<uintptr_t>(ph.p_vaddr);
    uintptr_t seg_end = seg_start + static_cast<uintptr_t>(ph.p_memsz);
    if ((ph.p_flags & PF_X) != 0) {
      if (m->text_start == 0 || (seg_end - seg_start) > (m->text_end - m->text_start)) {
        m->text_start = seg_start;
        m->text_end = seg_end;
      }
    } else if ((ph.p_flags & PF_W) != 0) {
      /* Writable PT_LOAD covers .data.rel.ro + .got + .data + .bss. */
      if (m->rw_start == 0 || seg_start < m->rw_start) m->rw_start = seg_start;
      if (seg_end > m->rw_end) m->rw_end = seg_end;
    } else if ((ph.p_flags & PF_R) != 0) {
      if (m->ro_start == 0 || seg_start < m->ro_start) m->ro_start = seg_start;
      if (seg_end > m->ro_end) m->ro_end = seg_end;
    }
  }
  m->found = (m->text_start < m->text_end && m->rw_start < m->rw_end);
  return m->found ? 1 : 0;
}

static bool decode_adrp_page(uintptr_t pc, uint32_t insn, uint32_t *out_rd,
                             uintptr_t *out_page) {
  if ((insn & 0x9f000000u) != 0x90000000u) return false;
  int64_t immhi = static_cast<int64_t>((insn >> 5) & 0x7ffffu);
  int64_t immlo = static_cast<int64_t>((insn >> 29) & 0x3u);
  int64_t imm = (immhi << 2) | immlo;
  if (imm & (1LL << 20)) imm -= (1LL << 21);
  *out_rd = insn & 0x1fu;
  *out_page = (pc & ~static_cast<uintptr_t>(0xfffu)) +
              static_cast<uintptr_t>(imm << 12);
  return true;
}

static bool decode_branch26(uintptr_t pc, uint32_t insn, bool want_link,
                            uintptr_t *out_target) {
  uint32_t expect = want_link ? 0x94000000u : 0x14000000u;
  if ((insn & 0xfc000000u) != expect) return false;
  int64_t imm = static_cast<int64_t>(insn & 0x03ffffffu);
  if (imm & 0x02000000LL) imm -= 0x04000000LL;
  *out_target = pc + static_cast<uintptr_t>(imm * 4);
  return true;
}

static bool is_bti_c_ret(const void *fn_ptr, const LoadedModule &m) {
  uintptr_t addr = reinterpret_cast<uintptr_t>(fn_ptr);
  if (addr < m.text_start || addr + 8 > m.text_end || (addr & 3u) != 0) {
    return false;
  }
  const uint32_t *code = reinterpret_cast<const uint32_t *>(addr);
  /* bti c (0xd503245f); ret (0xd65f03c0) OR plain ret */
  return (code[0] == 0xd503245fu && code[1] == 0xd65f03c0u) ||
         (code[0] == 0xd65f03c0u);
}

static bool is_stub_return_imm(const void *fn_ptr, uint32_t imm16,
                               const LoadedModule &m) {
  uintptr_t addr = reinterpret_cast<uintptr_t>(fn_ptr);
  if (addr < m.text_start || addr + 12 > m.text_end || (addr & 3u) != 0) {
    return false;
  }
  const uint32_t *code = reinterpret_cast<const uint32_t *>(addr);
  size_t idx = (code[0] == 0xd503245fu) ? 1u : 0u;
  uint32_t expected_mov =
      (imm16 == 0u) ? 0x2a1f03e0u : (0x52800000u | ((imm16 & 0xffffu) << 5));
  return code[idx] == expected_mov && code[idx + 1] == 0xd65f03c0u;
}

static bool write_relro_safe(void *dst, const void *src, size_t len) {
  long ps = sysconf(_SC_PAGESIZE);
  if (ps <= 0) ps = 4096;
  uintptr_t page_mask = ~static_cast<uintptr_t>(ps - 1);
  uintptr_t start = reinterpret_cast<uintptr_t>(dst) & page_mask;
  uintptr_t end =
      (reinterpret_cast<uintptr_t>(dst) + len + static_cast<uintptr_t>(ps) - 1) &
      page_mask;
  size_t region = static_cast<size_t>(end - start);

  if (mprotect(reinterpret_cast<void *>(start), region, PROT_READ | PROT_WRITE) != 0) {
    __android_log_print(ANDROID_LOG_ERROR, kTag,
                        "mprotect(RW) failed for %p len=%zu", dst, len);
    return false;
  }
  memcpy(dst, src, len);
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  /* Restore RO (harmless if region was originally RW .data). */
  (void)mprotect(reinterpret_cast<void *>(start), region, PROT_READ);
  return true;
}

static bool patch_lhdcv5_encoder_table(const LoadedModule &m) {
  /*
   * Locate A2DP_VendorGetEncoderInterface (checks vendor 0x53a, codec 0x4c35,
   * tail-branches to A2DP_VendorGetEncoderInterfaceLhdcV5) and follow the
   * adrp+add x0 returning a2dp_encoder_interface_lhdcv5 in .data.rel.ro.
   */
  const uint32_t *text = reinterpret_cast<const uint32_t *>(m.text_start);
  size_t count = (m.text_end - m.text_start) / 4u;

  for (size_t i = 0; i + 16 < count; i++) {
    /* cmp wN, #0x53a -> 0x7114e81f mask 0xfffffc1f */
    if ((text[i] & 0xfffffc1fu) != 0x7114e81fu) continue;

    /* Look within next 5 instructions for mov wM, #0x4c35 (0x528986a0..bf). */
    bool found_4c35 = false;
    for (size_t j = 1; j <= 5 && i + j < count; j++) {
      if ((text[i + j] & 0xffffffe0u) == 0x528986a0u) {
        found_4c35 = true;
        break;
      }
    }
    if (!found_4c35) continue;

    /* Look within next 16 instructions for tail-branch B <get_iface_lhdcv5>. */
    for (size_t j = 3; j <= 16 && i + j < count; j++) {
      uintptr_t pc = m.text_start + (i + j) * 4u;
      uintptr_t target = 0;
      if (!decode_branch26(pc, text[i + j], false, &target)) continue;
      if (target < m.text_start || target + 0x80 > m.text_end) continue;

      /* Scan A2DP_VendorGetEncoderInterfaceLhdcV5 for adrp x0 + add x0, x0, #imm. */
      const uint32_t *fn = reinterpret_cast<const uint32_t *>(target);
      for (size_t k = 0; k < 48 && target + (k + 2) * 4u <= m.text_end; k++) {
        uint32_t rd = 0;
        uintptr_t page = 0;
        if (!decode_adrp_page(target + k * 4u, fn[k], &rd, &page) || rd != 0u) {
          continue;
        }
        uint32_t ni = fn[k + 1];
        /* add x0, x0, #imm12 -> (ni & 0xffc003ff) == 0x91000000 */
        if ((ni & 0xffc003ffu) != 0x91000000u) continue;
        uintptr_t vtable_addr = page + ((ni >> 10) & 0xfffu);
        if (vtable_addr < m.rw_start ||
            vtable_addr + sizeof(tA2DP_ENCODER_INTERFACE) > m.rw_end) {
          continue;
        }

        const tA2DP_ENCODER_INTERFACE *iface =
            reinterpret_cast<const tA2DP_ENCODER_INTERFACE *>(vtable_addr);
        /* Strictly verify this is the no-op LHDCv5 stub table before patching! */
        if (is_bti_c_ret(reinterpret_cast<const void *>(iface->encoder_cleanup), m) &&
            is_bti_c_ret(reinterpret_cast<const void *>(iface->feeding_reset), m) &&
            is_bti_c_ret(reinterpret_cast<const void *>(iface->feeding_flush), m) &&
            is_bti_c_ret(reinterpret_cast<const void *>(iface->send_frames), m) &&
            is_stub_return_imm(
                reinterpret_cast<const void *>(iface->get_encoder_interval_ms), 20u,
                m) &&
            is_stub_return_imm(
                reinterpret_cast<const void *>(iface->get_effective_frame_size), 0u,
                m)) {
          tA2DP_ENCODER_INTERFACE patched = {
              .encoder_init = vermeer_lhdcv5_encoder_init,
              .encoder_cleanup = vermeer_lhdcv5_encoder_cleanup,
              .feeding_reset = vermeer_lhdcv5_feeding_reset,
              .feeding_flush = vermeer_lhdcv5_feeding_flush,
              .get_encoder_interval_ms = vermeer_lhdcv5_get_encoder_interval_ms,
              .get_effective_frame_size = vermeer_lhdcv5_get_effective_frame_size,
              .send_frames = vermeer_lhdcv5_send_frames,
              .set_transmit_queue_length = vermeer_lhdcv5_set_transmit_queue_length,
          };
          if (write_relro_safe(reinterpret_cast<void *>(vtable_addr), &patched,
                               sizeof(patched))) {
            __android_log_print(
                ANDROID_LOG_INFO, kTag,
                "installed LHDCv5 software encoder at offset +0x%lx",
                static_cast<unsigned long>(vtable_addr - m.base));
            return true;
          }
          return false;
        }
      }
    }
  }
  __android_log_print(ANDROID_LOG_WARN, kTag,
                      "LHDCv5 stub encoder table not found (already real or layout changed)");
  return false;
}

/* -------------------------------------------------------------------------- */
/* LDAC enablement: assert ControllerAddOnFeatures byte 1 bit 3 (0x08)        */
/* -------------------------------------------------------------------------- */

typedef uint8_t *(*get_addon_features_fn_t)(uint8_t *len_out);
static get_addon_features_fn_t g_orig_get_addon_features = nullptr;

static uint8_t *vermeer_get_addon_features_hook(uint8_t *len_out) {
  static uint8_t fallback[8] = {0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  uint8_t *buf = g_orig_get_addon_features ? g_orig_get_addon_features(len_out) : nullptr;
  if (!buf) {
    if (len_out) *len_out = 2u;
    return fallback;
  }
  /* Assert bit 3 of byte 1 (LDAC capability bit tested by A2dpCodecs::init). */
  buf[1] |= 0x08u;
  if (len_out && *len_out < 2u) {
    *len_out = 2u;
  }
  return buf;
}

static bool patch_ldac_addon_feature_hook(const LoadedModule &m) {
  /*
   * Locate A2dpCodecs::init()'s LDAC check:
   *   adrp x8, <page>
   *   ...
   *   ldr  x8, [x8, #<off>]      // controller_interface.get_add_on_features
   *   blr  x8
   *   ldrb w8, [x0, #1]
   *   ...
   *   ubfx w9, w8, #3, #1        // 0x53030d09 (or any dst reg)
   */
  const uint32_t *text = reinterpret_cast<const uint32_t *>(m.text_start);
  size_t count = (m.text_end - m.text_start) / 4u;

  for (size_t i = 0; i + 12 < count; i++) {
    /* blr x8 = 0xd63f0100 followed immediately by ldrb w8, [x0, #1] = 0x39400408 */
    if (text[i] != 0xd63f0100u || text[i + 1] != 0x39400408u) continue;

    /* Confirm ubfx w?, w8, #3, #1 (0x53030d00 mask 0xffffffe0) within 10 insns. */
    bool has_bit3_check = false;
    for (size_t k = 2; k <= 10 && i + k < count; k++) {
      if ((text[i + k] & 0xffffffe0u) == 0x53030d00u) {
        has_bit3_check = true;
        break;
      }
    }
    if (!has_bit3_check) continue;

    /* Walk back up to 6 instructions to find ldr x8, [x8, #imm] & adrp x8. */
    if (i < 6) continue;
    uint32_t ldr_insn = text[i - 1];
    if ((ldr_insn & 0xffc003ffu) != 0xf9400108u) continue;
    uintptr_t ldr_off = static_cast<uintptr_t>(((ldr_insn >> 10) & 0xfffu) * 8u);

    for (size_t back = 2; back <= 6; back++) {
      uint32_t rd = 0;
      uintptr_t page = 0;
      if (!decode_adrp_page(m.text_start + (i - back) * 4u, text[i - back], &rd, &page) ||
          rd != 8u) {
        continue;
      }
      uintptr_t slot_addr = page + ldr_off;
      if (slot_addr < m.rw_start || slot_addr + sizeof(void *) > m.rw_end) {
        continue;
      }
      get_addon_features_fn_t orig =
          *reinterpret_cast<get_addon_features_fn_t *>(slot_addr);
      uintptr_t orig_addr = reinterpret_cast<uintptr_t>(orig);
      if (orig_addr < m.text_start || orig_addr >= m.text_end) {
        continue;
      }

      g_orig_get_addon_features = orig;
      get_addon_features_fn_t hook = vermeer_get_addon_features_hook;
      /* Note: controller interface lives in writable .data (or .data.rel.ro).
       * Keep page RW after writing because neighboring slots in the same page
       * may be writable .data! Check if write works directly or via mprotect RW. */
      long ps = sysconf(_SC_PAGESIZE);
      if (ps <= 0) ps = 4096;
      uintptr_t page_start = slot_addr & ~static_cast<uintptr_t>(ps - 1);
      if (mprotect(reinterpret_cast<void *>(page_start), static_cast<size_t>(ps),
                   PROT_READ | PROT_WRITE) == 0) {
        *reinterpret_cast<get_addon_features_fn_t *>(slot_addr) = hook;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        __android_log_print(
            ANDROID_LOG_INFO, kTag,
            "installed LDAC add-on features hook at offset +0x%lx (orig=+0x%lx)",
            static_cast<unsigned long>(slot_addr - m.base),
            static_cast<unsigned long>(orig_addr - m.base));
        return true;
      }
      return false;
    }
  }
  __android_log_print(ANDROID_LOG_WARN, kTag,
                      "LDAC add-on features slot not found in libbluetooth_jni.so");
  return false;
}

__attribute__((constructor)) static void vermeer_bt_shim_init(void) {
  LoadedModule bt = {};
  dl_iterate_phdr(find_bt_jni_cb, &bt);
  if (!bt.found) {
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "libbluetooth_jni.so not loaded; skipping A2DP shim");
    return;
  }
  __android_log_print(
      ANDROID_LOG_INFO, kTag,
      "found libbluetooth_jni.so base=0x%lx text=[0x%lx..0x%lx] rw=[0x%lx..0x%lx]",
      static_cast<unsigned long>(bt.base),
      static_cast<unsigned long>(bt.text_start - bt.base),
      static_cast<unsigned long>(bt.text_end - bt.base),
      static_cast<unsigned long>(bt.rw_start - bt.base),
      static_cast<unsigned long>(bt.rw_end - bt.base));

  patch_lhdcv5_encoder_table(bt);
  patch_ldac_addon_feature_hook(bt);
}

}  // namespace
