#!/bin/sh
# Linux: C++20, ImageMagick 7 and FFmpeg. Fixtures are temporary, PCM is silent.
set -eu
cd "$(dirname "$0")"
dir="$(mktemp -d)"
trap 'rm -rf "$dir"' EXIT
g++ -std=c++20 -O2 -Wall -Wextra -Werror clip_test.cpp -o "$dir/test"
"$dir/test" "$dir/test.avi"
for size in 480x270 640x360 854x480; do
    magick -size "$size" gradient:black-white -quality 65 "$dir/grey.jpg"
    for rate in 15 30; do
        "$dir/test" "$dir/test.avi" "$dir/grey.jpg" "${size%x*}" "${size#*x}" "$rate"
        result="$(ffprobe -v error -select_streams v:0 -count_frames -show_entries stream=width,height,r_frame_rate,nb_read_frames,duration -of csv=p=0 "$dir/test.avi")"
        echo "$result"
        test "$result" = "${size%x*},${size#*x},$rate/1,2.000000,$((rate*2))"
        ffmpeg -nostdin -v error -xerror -i "$dir/test.avi" -f null -
    done
done
