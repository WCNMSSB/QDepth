#!/bin/sh
# Install the Debian 12 x86-64 shader tools in a private directory on Ubuntu.
set -eu
dest=${1:?Pass a destination directory}
mkdir -p "$dest"
fetch_tool() {
    file="$dest/${1##*/}"
    curl --fail --silent --show-error --location --retry 3 --proto '=https' \
        --max-time 180 "https://deb.debian.org/debian/pool/main/$1" -o "$file"
    printf '%s  %s\n' "$2" "$file" | sha256sum -c -
    dpkg-deb -x "$file" "$dest"
}
fetch_tool g/glslang/glslang-tools_12.0.0-2_amd64.deb \
    28e8cd493ccc83a7e803c637b5d96536400583730f3a70e7cc1431fa1585f819
fetch_tool s/spirv-tools/spirv-tools_2023.1-2_amd64.deb \
    51b1e7352dc84471623d7be38547009bd7b71ffaa1900e512060f8a22503f2dd
fetch_tool s/spirv-cross/spirv-cross_2021.01.15+1.3.239.0-1_amd64.deb \
    918cc2acc7e6e12bc5c00b694accfcbfb2d369936567b188af067c7213725080
