#!/bin/bash
set -e
powerpc-eabi-g++ -std=c++20 -Wall -O2 -ffunction-sections -DESPRESSO -mcpu=750 -meabi -mhard-float -msdata=none -fno-tree-loop-distribute-patterns -fno-exceptions -fno-rtti -nostdlib -static -Wl,-m,elf32ppclinux,-e,_start -I../../Plugin/src oracle.cpp -o oracle.elf
file oracle.elf
powerpc-eabi-nm -u oracle.elf
sha256sum ../../Plugin/src/pixels.hpp
