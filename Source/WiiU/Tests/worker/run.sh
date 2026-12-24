#!/bin/sh
set -eu
cd "$(dirname "$0")"
python3 generate.py
g++ -std=c++20 -Wall -Wextra -O1 -g -I../../Plugin/src -pthread -fno-omit-frame-pointer -fsanitize=address,undefined -no-pie sim.cpp -o sim
ASAN_OPTIONS=detect_leaks=0 timeout 8s ./sim
