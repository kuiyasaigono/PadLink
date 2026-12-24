// PadLink 0.6, GPL-3.0. The DRC-only AI2InitDMA ABI is also used in
// wiiu-env/SwipSwapMe (src/function_patcher.cpp). No TV or mic access.
#include "pad_audio.hpp"
#include <string.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#ifndef PAD_AUDIO_HOST_TEST
#include <wups.h>
#endif

namespace {
constexpr uint32_t kFrames = 144; // 3 ms at 48 kHz
constexpr uint32_t kBytes = kFrames * 4;
constexpr uint32_t kQueue = 64;   // 192 ms maximum backlog
struct Block {
    int16_t stereo[2 * kFrames];
    uint32_t generation;
};
static_assert(__atomic_always_lock_free(sizeof(uint32_t), nullptr));
alignas(32) Block queue[kQueue];
alignas(32) uint32_t producer, busy;
alignas(32) uint32_t consumer, generation; // odd means enabled
uint32_t sequence;

// Never touch the source buffer after the original DMA function is called.
// No network, allocation, waiting, logging, or calls to game audio callbacks.
void tap(const int16_t *data, uint32_t size) {
    const uint32_t epoch = __atomic_load_n(&generation, __ATOMIC_ACQUIRE);
    if (!(epoch & 1) || !data || size < kBytes || size % kBytes ||
        size > 4 * kBytes || (uintptr_t(data) & 1)) return;
    if (__atomic_exchange_n(&busy, 1u, __ATOMIC_ACQUIRE)) return;
    const uint32_t w = __atomic_load_n(&producer, __ATOMIC_RELAXED);
    const uint32_t r = __atomic_load_n(&consumer, __ATOMIC_ACQUIRE);
    if (w - r < kQueue) {
        Block &dst = queue[w % kQueue];
        // A first stereo pair only, even when additional pads are present.
        memcpy(dst.stereo, data, kBytes);
        dst.generation = epoch;
        __atomic_store_n(&producer, w + 1, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&busy, 0u, __ATOMIC_RELEASE);
}

struct Packet {
    uint32_t magic, id, hz;
    uint8_t pcm[2 * kBytes];
};
static_assert(sizeof(Packet) == 12 + 2 * kBytes);
}

#ifndef PAD_AUDIO_HOST_TEST
DECL_FUNCTION(void, PadOldDRC, int16_t *data, uint32_t size) {
    tap(data, size);
    real_PadOldDRC(data, size);
}
DECL_FUNCTION(void, PadNewDRC, int16_t *data, uint32_t size) {
    tap(data, size);
    real_PadNewDRC(data, size);
}
WUPS_MUST_REPLACE_FOR_PROCESS(PadOldDRC, WUPS_LOADER_LIBRARY_SND_CORE, AI2InitDMA, WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);
WUPS_MUST_REPLACE_FOR_PROCESS(PadNewDRC, WUPS_LOADER_LIBRARY_SNDCORE2, AI2InitDMA, WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);
#endif

void padAudioEnable(bool enabled) {
    uint32_t epoch = __atomic_load_n(&generation, __ATOMIC_RELAXED);
    if (!enabled && !(epoch & 1)) return;
    // Every enable starts a fresh epoch, including a repeated enable after
    // a fast foreground switch. A late producer carries its old epoch and
    // is discarded by padAudioDrain. Keep packet IDs increasing across titles.
    __atomic_store_n(&consumer, __atomic_load_n(&producer, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
    __atomic_store_n(&generation, enabled ? ((epoch + 1u) | 1u) : epoch + 1u, __ATOMIC_RELEASE);
}

void padAudioDrain(int fd, const sockaddr_in &dest, PadAudioSink sink) {
    const uint32_t epoch = __atomic_load_n(&generation, __ATOMIC_ACQUIRE);
    if (!(epoch & 1)) return;
    uint32_t r = __atomic_load_n(&consumer, __ATOMIC_RELAXED);
    const uint32_t end = __atomic_load_n(&producer, __ATOMIC_ACQUIRE);
    Packet p;
    p.magic = htonl(0x41554431u); // AUD1
    p.hz = htonl(48000);
    uint32_t length = 0;
    while (r != end) {
        const Block &src = queue[r % kQueue];
        if (src.generation == epoch) {
            if (sink) sink(src.stereo, kFrames);
            if (fd >= 0) {
                for (const int16_t s : src.stereo) {
                    p.pcm[length++] = uint8_t(s);
                    p.pcm[length++] = uint8_t(uint16_t(s) >> 8);
                }
            }
        }
        __atomic_store_n(&consumer, ++r, __ATOMIC_RELEASE);
        if (length && (length == sizeof(p.pcm) || r == end)) {
            p.id = htonl(++sequence);
            sendto(fd, &p, 12 + length, MSG_DONTWAIT, (const sockaddr *)&dest, sizeof(dest));
            length = 0;
        }
    }
}
