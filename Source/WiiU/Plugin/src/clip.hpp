#pragma once
#include <stdint.h>

// Single worker only. The JPEG dimensions and AVI rate stay fixed until
// clipFree(), including across clipSave(). The video ring is bounded to
// 5 MiB and up to 15 seconds, with optional 48 kHz stereo signed PCM.
bool clipInit(unsigned width=480, unsigned height=270, unsigned fps=15);
void clipFree();
void clipAudio(const int16_t *samples, uint32_t frames);
// ms is the monotonic OSGetTime() capture timestamp in milliseconds.
// JPEGs larger than 153600 bytes are skipped, never truncated.
void clipVideo(const uint8_t *jpeg, uint32_t bytes, uint64_t ms);
bool clipSave(const char *path); // supply a new name in an existing directory
