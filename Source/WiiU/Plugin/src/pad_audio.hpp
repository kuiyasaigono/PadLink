#pragma once
#include <stdint.h>
#include <netinet/in.h>

// Call both functions from one worker. The optional sink sees 48 kHz native
// stereo int16_t (2 samples/frame); copy the data before the sink returns.
using PadAudioSink = void (*)(const int16_t *samples, uint32_t frames);
void padAudioEnable(bool enabled);
void padAudioDrain(int fd, const sockaddr_in &dest, PadAudioSink sink = nullptr);
