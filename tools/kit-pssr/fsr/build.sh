#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The runtime kit's FSR and XeSS libraries (upscaler.c, xess.c): one built-in Wine library for each name the
# FidelityFX API's upscaler ships under, and libxess.dll. Needs mingw-w64 and the Vulkan headers.
#
# Usage: tools/kit-pssr/fsr/build.sh OUTPUT_DIR [VULKAN_HEADERS]
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
out=$1
headers=${2:-/usr/include}
cc=${MINGW_CC:-x86_64-w64-mingw32-gcc}
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
mkdir -p "$out" "$work/include"
# Only Vulkan's own: the host's other headers are not for Windows.
cp -r "$headers/vulkan" "$headers/vk_video" "$work/include/"

for unit in upscaler xess dx12 original pssr_map pssr_scale xess_map; do
    "$cc" -std=gnu11 -O2 -Wall -Wextra -Werror -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0a00 -isystem "$work/include" \
        -c "$here/$unit.c" -o "$work/$unit.o"
done
for name in amd_fidelityfx_dx12 amd_fidelityfx_loader_dx12 amd_fidelityfx_upscaler_dx12 libxess; do
    exports=amd_fidelityfx units=(upscaler dx12 original pssr_map pssr_scale) needs=()
    if [[ $name == libxess ]]; then exports=libxess units=(xess dx12 original pssr_map pssr_scale xess_map) needs=(-lversion); fi
    objects=("${units[@]/#/$work/}")
    { echo "LIBRARY $name.dll"; cat "$here/$exports.def"; } > "$work/$name.def"
    # Sections as Wine's built-in libraries have them: mapped from the file as they are. No time and no
    # address taken from the build folder's name: the same sources give the same bytes.
    "$cc" -shared -s -static-libgcc -Wl,--file-alignment=4096,--section-alignment=4096,--no-insert-timestamp,--disable-auto-image-base \
        -o "$work/$name.dll" "${objects[@]/%/.o}" "$work/$name.def" "${needs[@]}"
    python3 - "$work/$name.dll" <<'PY'
import struct, sys

# What tells Wine a library of its own from a Windows one (winebuild --builtin), in the unused DOS stub.
path = sys.argv[1]
data = bytearray(open(path, "rb").read())
header = struct.unpack_from("<I", data, 0x3C)[0]
signature = b"Wine builtin DLL".ljust(32, b"\0")
if header < 0x40 + len(signature):
    raise SystemExit("no room for the built-in signature in " + path)
data[0x40 : 0x40 + len(signature)] = signature
open(path, "wb").write(data)
PY
    mv "$work/$name.dll" "$out/$name.dll"
done
