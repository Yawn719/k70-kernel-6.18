// SPDX-License-Identifier: GPL-2.0-only
/*
 * Vermeer Primary Audio HAL Wrapper + Bluetooth Audio HAL Hi-Res PCM & FMQ Fix.
 *
 * Deployed as /vendor/lib64/hw/audio.primary.kalama.so (wrapping the original
 * Vermeer ALSA primary HAL renamed to audio.primary.kalama.core.so).
 *
 * Because vendor.audio-hal (/vendor/bin/hw/android.hardware.audio.service_64)
 * runs with AT_SECURE=1 (SELinux domain transition without noatsecure), Bionic
 * ignores LD_PRELOAD. Loading through audio.primary.kalama.so runs cleanly
 * inside vendor.audio-hal at boot after android.hardware.bluetooth.audio-impl-qti.so
 * and libbluetooth_audio_session_aidl_qti.so are already loaded.
 *
 * Fixes:
 *  1. Extends libbluetooth_audio_session_aidl_qti.so's writable .bss
 *     kDefaultSoftwarePcmCapabilities.sampleRateHz to include 176400 and
 *     192000 Hz so 192 kHz LHDCv5 streams are accepted instead of falling back
 *     to the phone speaker ("Unsupported PCM Configuration").
 *  2. Redirects android.hardware.bluetooth.audio-impl-qti.so's PLT/GOT slot
 *     for A2dpSoftwareAudioProvider::A2dpSoftwareAudioProvider() (called by
 *     A2dpSoftwareEncodingAudioProviderC2Ev) to upgrade mDataMQ from 7680 B
 *     (0x1e00) to 65536 B (64 KiB) using the binary's own AidlMessageQueue
 *     constructor and unique_ptr::reset() (100% CFI-safe and fdsan-safe).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern "C" {

#define ANDROID_LOG_INFO 4
#define ANDROID_LOG_WARN 5
#define ANDROID_LOG_ERROR 6

int __android_log_print(int prio, const char *tag, const char *fmt, ...);

#define RTLD_LOCAL 0x0
#define RTLD_NOW 0x2
#define RTLD_NOLOAD 0x4
void *dlopen(const char *filename, int flags);
void *dlsym(void *handle, const char *symbol);
const char *dlerror(void);

void *memcpy(void *dst, const void *src, size_t n);

#define PROT_READ 0x1
#define PROT_WRITE 0x2
int mprotect(void *addr, size_t len, int prot);

#define _SC_PAGESIZE 39
long sysconf(int name);

void *_Znwm(size_t n);
void _ZdlPv(void *p);

/* Exported HAL_MODULE_INFO_SYM matching audio.primary.kalama.so (248 bytes). */
alignas(8) uint8_t HMI[248] = {};

}  // extern "C"

namespace {

static const char *const kTag = "VermeerBTAudio";

static constexpr char kCorePrimaryHalPath[] =
    "/vendor/lib64/hw/audio.primary.kalama.core.so";
static constexpr char kBtSessionLibPath[] =
    "/vendor/lib64/libbluetooth_audio_session_aidl_qti.so";
static constexpr char kBtImplLibPath[] =
    "/vendor/lib64/hw/android.hardware.bluetooth.audio-impl-qti.so";

static constexpr char kSymIsSwPcmValid[] =
    "_ZN4aidl7android8hardware9bluetooth5audio20BluetoothAudioCodecs31IsSoftwarePcmConfigurationValidERKNS3_16PcmConfigurationE";
static constexpr char kSymA2dpSwProviderCtor[] =
    "_ZN4aidl7android8hardware9bluetooth5audio25A2dpSoftwareAudioProviderC2Ev";
static constexpr char kSymA2dpSwEncProviderCtor[] =
    "_ZN4aidl7android8hardware9bluetooth5audio33A2dpSoftwareEncodingAudioProviderC2Ev";

static constexpr size_t kTargetFmqBytes = 65536u;

struct StdVecI32 {
  int32_t *begin;
  int32_t *end;
  int32_t *cap;
};

typedef void (*provider_ctor_t)(void *);
static provider_ctor_t g_real_a2dp_sw_ctor = nullptr;
static uintptr_t g_mq_ctor_addr = 0;
static uintptr_t g_uptr_reset_addr = 0;

static uintptr_t follow_direct_branch(uintptr_t addr) {
  const uint32_t *p = reinterpret_cast<const uint32_t *>(addr);
  size_t idx = (p[0] == 0xd503245fu) ? 1u : 0u; /* skip optional bti c */
  uint32_t insn = p[idx];
  if ((insn & 0xfc000000u) == 0x14000000u) {
    int64_t imm = static_cast<int64_t>(insn & 0x03ffffffu);
    if (imm & 0x02000000LL) imm -= 0x04000000LL;
    return addr + idx * 4u + static_cast<uintptr_t>(imm * 4);
  }
  return addr;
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

static bool decode_bl_target(uintptr_t pc, uint32_t insn, uintptr_t *out_target) {
  if ((insn & 0xfc000000u) != 0x94000000u) return false;
  int64_t imm = static_cast<int64_t>(insn & 0x03ffffffu);
  if (imm & 0x02000000LL) imm -= 0x04000000LL;
  *out_target = pc + static_cast<uintptr_t>(imm * 4);
  return true;
}

static bool try_extend_sample_rate_vec(StdVecI32 *vec) {
  if (!vec || !vec->begin || !vec->end || vec->end < vec->begin) return false;
  ptrdiff_t count = vec->end - vec->begin;
  if (count < 4 || count > 16) return false;

  bool has_48k = false;
  bool has_96k = false;
  bool has_176k = false;
  bool has_192k = false;
  for (ptrdiff_t i = 0; i < count; i++) {
    int32_t r = vec->begin[i];
    if (r == 48000) has_48k = true;
    if (r == 96000) has_96k = true;
    if (r == 176400) has_176k = true;
    if (r == 192000) has_192k = true;
    if (r < 8000 || r > 384000) return false;
  }
  if (!has_48k || !has_96k) return false;
  if (has_176k && has_192k) return true;

  size_t extra = (has_176k ? 0u : 1u) + (has_192k ? 0u : 1u);
  size_t new_count = static_cast<size_t>(count) + extra;
  int32_t *new_buf = static_cast<int32_t *>(_Znwm(new_count * sizeof(int32_t)));
  if (!new_buf) return false;

  for (ptrdiff_t i = 0; i < count; i++) {
    new_buf[i] = vec->begin[i];
  }
  size_t pos = static_cast<size_t>(count);
  if (!has_176k) new_buf[pos++] = 176400;
  if (!has_192k) new_buf[pos++] = 192000;

  int32_t *old_buf = vec->begin;
  vec->begin = new_buf;
  vec->end = new_buf + new_count;
  vec->cap = new_buf + new_count;
  __atomic_thread_fence(__ATOMIC_RELEASE);
  _ZdlPv(old_buf);

  __android_log_print(
      ANDROID_LOG_INFO, kTag,
      "extended kDefaultSoftwarePcmCapabilities.sampleRateHz from %td to %zu rates "
      "(added 176400/192000 Hz)",
      count, new_count);
  return true;
}

static void patch_software_pcm_caps(void) {
  void *h = dlopen(kBtSessionLibPath, RTLD_NOW | RTLD_NOLOAD);
  if (!h) h = dlopen("libbluetooth_audio_session_aidl_qti.so", RTLD_NOW | RTLD_NOLOAD);
  if (!h) {
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "libbluetooth_audio_session_aidl_qti.so not loaded yet");
    return;
  }

  void *fn = dlsym(h, kSymIsSwPcmValid);
  if (!fn) {
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "IsSoftwarePcmConfigurationValid symbol not found");
    return;
  }

  uintptr_t fn_addr = follow_direct_branch(reinterpret_cast<uintptr_t>(fn));
  const uint32_t *code = reinterpret_cast<const uint32_t *>(fn_addr);

  for (size_t i = 0; i < 32; i++) {
    uint32_t rd = 0;
    uintptr_t page = 0;
    if (!decode_adrp_page(fn_addr + i * 4u, code[i], &rd, &page)) continue;
    for (size_t j = 1; j <= 6 && i + j < 36; j++) {
      uint32_t ni = code[i + j];
      if ((ni & 0xffc00000u) == 0x91000000u && ((ni >> 5) & 0x1fu) == rd) {
        uintptr_t cand = page + ((ni >> 10) & 0xfffu);
        if (try_extend_sample_rate_vec(reinterpret_cast<StdVecI32 *>(cand))) {
          return;
        }
      }
    }
  }
  __android_log_print(ANDROID_LOG_WARN, kTag,
                      "could not locate kDefaultSoftwarePcmCapabilities vector");
}

static void vermeer_a2dp_sw_provider_ctor(void *this_ptr) {
  if (!g_real_a2dp_sw_ctor) return;
  g_real_a2dp_sw_ctor(this_ptr);

  if (!g_mq_ctor_addr || !g_uptr_reset_addr) return;
  void **mq_slot =
      reinterpret_cast<void **>(static_cast<uint8_t *>(this_ptr) + 0x98u);
  if (!*mq_slot) return;

  typedef void (*mq_ctor_t)(void *mq, size_t num_elements);
  typedef void (*uptr_reset_t)(void **slot, void *new_ptr);
  mq_ctor_t mq_ctor = reinterpret_cast<mq_ctor_t>(g_mq_ctor_addr);
  uptr_reset_t uptr_reset = reinterpret_cast<uptr_reset_t>(g_uptr_reset_addr);

  void *new_mq = _Znwm(0x30u);
  if (!new_mq) return;

  mq_ctor(new_mq, kTargetFmqBytes);
  void **fields = static_cast<void **>(new_mq);
  if (fields[1] && fields[2] && fields[3]) {
    uptr_reset(mq_slot, new_mq);
    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "upgraded A2DP software FMQ from 7680 to %zu bytes",
                        kTargetFmqBytes);
  } else {
    void *tmp = new_mq;
    uptr_reset(&tmp, nullptr);
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "failed to allocate %zu B FMQ; keeping stock 7680 B FMQ",
                        kTargetFmqBytes);
  }
}

static void patch_a2dp_sw_fmq_got(void) {
  void *h = dlopen(kBtImplLibPath, RTLD_NOW | RTLD_NOLOAD);
  if (!h) h = dlopen("android.hardware.bluetooth.audio-impl-qti.so", RTLD_NOW | RTLD_NOLOAD);
  if (!h) {
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "android.hardware.bluetooth.audio-impl-qti.so not loaded yet");
    return;
  }

  void *enc_ctor = dlsym(h, kSymA2dpSwEncProviderCtor);
  void *base_ctor = dlsym(h, kSymA2dpSwProviderCtor);
  if (!enc_ctor || !base_ctor) {
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "A2dpSoftwareAudioProvider ctor symbols not found");
    return;
  }

  /* Verify AidlMessageQueue(this, size_t) & unique_ptr::reset() inside base_ctor. */
  uintptr_t ctor_addr = follow_direct_branch(reinterpret_cast<uintptr_t>(base_ctor));
  const uint32_t *code = reinterpret_cast<const uint32_t *>(ctor_addr);
  bool verified_offset = false;
  uintptr_t mq_ctor = 0;
  uintptr_t uptr_reset = 0;

  for (size_t i = 0; i < 64; i++) {
    if ((code[i] & 0xfffffc1fu) == 0xf8098c1fu) {
      verified_offset = true;
    }
    if (code[i] == 0x5283c001u && i >= 2 && code[i - 2] == 0x52800600u) {
      for (size_t j = 1; j <= 3 && i + j < 70; j++) {
        if (decode_bl_target(ctor_addr + (i + j) * 4u, code[i + j], &mq_ctor)) {
          for (size_t k = j + 1; k <= j + 18 && i + k < 80; k++) {
            if (decode_bl_target(ctor_addr + (i + k) * 4u, code[i + k], &uptr_reset)) {
              break;
            }
          }
          break;
        }
      }
      break;
    }
  }
  if (!verified_offset || !mq_ctor || !uptr_reset) {
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "A2dpSoftwareAudioProvider FMQ pattern not matched");
    return;
  }

  /*
   * Find the PLT call in A2dpSoftwareEncodingAudioProviderC2Ev -> A2dpSoftwareAudioProviderC2Ev@plt:
   *   adrp x16, <got_page>
   *   ldr  x17, [x16, #<got_off>]
   */
  uintptr_t enc_addr = follow_direct_branch(reinterpret_cast<uintptr_t>(enc_ctor));
  const uint32_t *enc_code = reinterpret_cast<const uint32_t *>(enc_addr);
  for (size_t i = 0; i < 16; i++) {
    uintptr_t plt_addr = 0;
    if (!decode_bl_target(enc_addr + i * 4u, enc_code[i], &plt_addr)) continue;
    const uint32_t *plt = reinterpret_cast<const uint32_t *>(plt_addr);
    uint32_t rd = 0;
    uintptr_t got_page = 0;
    if (!decode_adrp_page(plt_addr, plt[0], &rd, &got_page) || rd != 16u) continue;
    /* ldr x17, [x16, #imm] -> (plt[1] & 0xffc003ff) == 0xf9400211 */
    if ((plt[1] & 0xffc003ffu) != 0xf9400211u) continue;
    uintptr_t got_off = static_cast<uintptr_t>(((plt[1] >> 10) & 0xfffu) * 8u);
    void **got_slot = reinterpret_cast<void **>(got_page + got_off);
    if (*got_slot != base_ctor) continue;

    g_real_a2dp_sw_ctor = reinterpret_cast<provider_ctor_t>(base_ctor);
    g_mq_ctor_addr = mq_ctor;
    g_uptr_reset_addr = uptr_reset;

    long ps = sysconf(_SC_PAGESIZE);
    if (ps <= 0) ps = 4096;
    uintptr_t page_start =
        reinterpret_cast<uintptr_t>(got_slot) & ~static_cast<uintptr_t>(ps - 1);
    if (mprotect(reinterpret_cast<void *>(page_start), static_cast<size_t>(ps),
                 PROT_READ | PROT_WRITE) != 0) {
      __android_log_print(ANDROID_LOG_ERROR, kTag,
                          "mprotect(RW) failed for GOT slot %p", got_slot);
      return;
    }
    *got_slot = reinterpret_cast<void *>(vermeer_a2dp_sw_provider_ctor);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    (void)mprotect(reinterpret_cast<void *>(page_start), static_cast<size_t>(ps),
                   PROT_READ);
    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "installed A2dpSoftwareAudioProvider 64 KiB FMQ hook at GOT %p",
                        got_slot);
    return;
  }
  __android_log_print(ANDROID_LOG_WARN, kTag,
                      "A2dpSoftwareAudioProviderC2Ev PLT/GOT slot not found");
}

static void load_core_primary_hal(void) {
  void *core = dlopen(kCorePrimaryHalPath, RTLD_NOW | RTLD_LOCAL);
  if (!core) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "failed to dlopen %s: %s",
                        kCorePrimaryHalPath, dlerror());
    return;
  }
  void *real_hmi = dlsym(core, "HMI");
  if (!real_hmi) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "HMI not found in %s",
                        kCorePrimaryHalPath);
    return;
  }
  memcpy(HMI, real_hmi, sizeof(HMI));
  __android_log_print(ANDROID_LOG_INFO, kTag,
                      "forwarded primary audio HAL HMI from %s", kCorePrimaryHalPath);
}

__attribute__((constructor)) static void vermeer_btaudio_fix_init(void) {
  load_core_primary_hal();
  patch_software_pcm_caps();
  patch_a2dp_sw_fmq_got();
}

}  // namespace
