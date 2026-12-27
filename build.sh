#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Build STROM in WSL / Linux.   sh build.sh [--host]
# Expects in $FM1_TOOLS (default ~/fm1-ebm-build):
#   base/   github.com/charlesvestal/fm1-base at c8e05997, with submodules
#   sdk/    the JieLi AC79 SDK's cpu/wl82/tools files (gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK, AC79NN_SDK_V1.2.1_2023-12-13)
#   bin/    python3 (with Pillow) and cc, if the system has none
# and JieLi's toolchain in ~/.jieli/toolchain (base/tools/get_toolchain.sh).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
T="${FM1_TOOLS:-$HOME/fm1-ebm-build}"
export PATH="$T/bin:$PATH" JIELI_TOOLCHAIN="${JIELI_TOOLCHAIN:-$HOME/.jieli/toolchain}" AC79_SDK="${AC79_SDK:-$T/sdk}"
[ -x "$T/bin/cc" ] && export CC="$T/bin/cc"
rm -rf "$T/strom"
cp -r "$HERE/app" "$T/strom"          # (built on the Linux side: much faster than through /mnt/c)
cd "$T"
python3 base/tools/build.py strom "$@"
if [ $# -eq 0 ]; then
    mkdir -p "$HERE/build"
    cp strom/build/strom.fwsc "$HERE/build/"
    echo "-> build/strom.fwsc"
fi
