#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 pourover
# Build TOMBA-1 with fm1-base (base/, a git submodule).
#   ./build.sh [--release X.Y] [--host | --web]
#   JIELI_TOOLCHAIN  JieLi Linux toolchain (default: ~/.jieli/toolchain)
#   AC79_SDK         JieLi AC79 SDK files (default: ~/.jieli/ac79-sdk; app/tools/get_sdk_min.sh fetches the three it needs)
#   PYTHON           a Python with Pillow and fonttools
set -e
cd "$(dirname "$0")"
export JIELI_TOOLCHAIN="${JIELI_TOOLCHAIN:-$HOME/.jieli/toolchain}"
export AC79_SDK="${AC79_SDK:-$HOME/.jieli/ac79-sdk}"
PY="${PYTHON:-python3}"
[ -f base/tools/build.py ] || { echo "build.sh: no base/: run git submodule update --init --recursive" >&2; exit 1; }
exec "$PY" base/tools/build.py app "$@"
