#pragma once
#include <stdint.h>
void videoResetTitle();
bool videoSeen();
void videoResetSeen();
// Targets remain fixed until videoStop. Caller supplies width*height*4 bytes.
void videoStart(bool compat=false,unsigned width=480,unsigned height=270,unsigned fps=15);
void videoStop();
bool videoRead(uint8_t *rgbx, uint64_t *ms);
bool videoIsBlack();
bool videoMemoryShort();
bool videoCompat();
void videoSetCompat(bool useCompat);
void videoReport(char (&message)[65],unsigned sent,unsigned dropped,unsigned errors);
