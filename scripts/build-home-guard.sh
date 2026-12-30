#!/usr/bin/env bash
# Build the Home guard payload (tools/home-guard) that the PS5 package embeds and Playden sends to the payload loader.
# Reproducible like the title remover: compiled by relative name from its own folder. Its SHA-256 is pinned in
# dependencies.lock.json (home_guard).
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
out="$root/build/home-guard"
mkdir -p "$out"
(cd "$root/tools/home-guard" && "$root/scripts/with-env.sh" bash -c \
    'exec "$PS5_PAYLOAD_SDK/bin/prospero-clang" -Wall -Wextra -Werror -O2 -ffile-prefix-map="$1"=. -o "$2" main.c \
         -lSceUserService -lSceSystemService' bash "$root" "$out/home-guard.elf")
python3 "$root/tools/check_payload_startup.py" "$out/home-guard.elf"
echo "Home guard: $out/home-guard.elf ($(shasum -a 256 "$out/home-guard.elf" | cut -c1-16)…)"
