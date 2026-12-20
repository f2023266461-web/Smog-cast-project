#!/usr/bin/env bash
# gprof profile of tier M (1 member). Needs gprof (part of binutils).
# Usage: bash scripts/profile.sh
set -euo pipefail
cd "$(dirname "$0")/.."
make -s profile
head -25 profile/gprof_M_1member.txt
