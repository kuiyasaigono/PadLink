#include "../Plugin/src/pattern.hpp"
#include <cstdio>
int main(){
    static uint8_t raster[480*270*4];
    pattern(raster);
    fwrite(raster,1,sizeof raster,stdout);
}
