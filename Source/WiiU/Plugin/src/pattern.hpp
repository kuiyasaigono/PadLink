// Diagnostic only. No game data, SD writes, GPU calls or audio.
#pragma once
#include <cstdint>
inline void pattern(uint8_t *rgb) {
    const uint8_t bars[8][3]={{224,224,224},{242,210,42},{47,220,224},{32,198,120},
                            {194,58,181},{236,71,71},{46,92,222},{35,39,48}};
    const uint8_t word[4][7]={{31,4,4,4,4,4,4},{31,16,16,30,16,16,31},
                              {15,16,16,14,1,1,30},{31,4,4,4,4,4,4}};
    for(unsigned y=0;y<270;y++)for(unsigned x=0;x<480;x++,rgb+=4){
        bool letter=false;
        if(y>=159 && y<229 && x>=125 && x<355){
            const auto xi=(x-125)/10;
            letter=xi%6<5 && (word[xi/6][(y-159)/10]&(16u>>(xi%6)));
        }
        for(unsigned i=0;i<3;i++)rgb[i]=y<120?bars[x/60][i]:(letter?248:18);
        rgb[3]=255;
    }
}
