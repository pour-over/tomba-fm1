#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 pourover
# Fetch only the three JieLi AC79 SDK files a build without Bluetooth or Wi-Fi reads (fm1pkg_make.py: the boot
# loader, the config tool, the EQ table), at the revision fm1-base pins, from JieLi's Gitee mirror (the GitHub
# repository is gone), and check them against fm1-base's get_sdk.sh hashes. Gitee drops long transfers, so the full
# sparse checkout get_sdk.sh asks for tends to fail partway; this one is five small files.
#   app/tools/get_sdk_min.sh [DEST]      (default: ~/.jieli/ac79-sdk)     then: AC79_SDK=DEST
# A Bluetooth build (ble = true) needs more: widen it with
#   git -C DEST sparse-checkout set --no-cone /LICENSE /README.md /cpu/wl82/ /include_lib/ /apps/include_lib/
set -e
DEST="${1:-$HOME/.jieli/ac79-sdk}"
URL="${SDK_URL:-https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK}"
REV=d179b4484759423312073f5fbb232501aa491047      # AC79NN_SDK_V1.2.1_2023-12-13
mkdir -p "$DEST"
cd "$DEST"
[ -d .git ] || git init -q .
git fetch -q --depth 1 --filter=blob:none "$URL" "$REV"
git sparse-checkout set --no-cone /LICENSE /README.md /cpu/wl82/tools/uboot.boot /cpu/wl82/tools/cfg_tool.bin \
    /cpu/wl82/tools/cfg/eq_cfg_hw.bin
git checkout -q "$REV"
shasum -a 256 -c - <<'EOF'
4e3b4c220dc96641cb5a723f41e68ce41d5261ae9434bb33fbd7f2c59976ded4  cpu/wl82/tools/uboot.boot
276579954f076886a6a7694f65dc71c034a63a2c204b76749065c0ac7b010d1b  cpu/wl82/tools/cfg_tool.bin
41167491bffed4651750719c973d2758adeb9021a5670d02d6a53c85ed80ea7d  cpu/wl82/tools/cfg/eq_cfg_hw.bin
EOF
echo "AC79_SDK=$DEST ($(git rev-parse --short HEAD), the three files a build without Bluetooth reads; Apache-2.0: see $DEST/LICENSE)"
