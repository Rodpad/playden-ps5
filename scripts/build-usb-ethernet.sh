#!/usr/bin/env bash
# Build the USB Ethernet daemon (tools/usb-ethernet) that the PS5 package embeds and Playden sends to the payload loader
# while Settings › Downloads › USB ethernet adapter is on. It carries its own lwIP (third_party/lwip).
# Reproducible like the title remover: compiled by relative name from its own folder. Its SHA-256 is pinned in
# dependencies.lock.json (usb_ethernet).
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
out="$root/build/usb-ethernet"
mkdir -p "$out"
[[ -f "$root/third_party/lwip/src/core/tcp.c" ]] || { echo "lwIP is missing: run git submodule update --init third_party/lwip" >&2; exit 1; }
# lwIP is third-party code, so its warnings are off; the daemon's own files are held to -Werror.
(cd "$root/tools/usb-ethernet" && "$root/scripts/with-env.sh" bash -c '
    set -euo pipefail
    export LC_ALL=C
    root=$1 out=$2 lwip=../../third_party/lwip/src
    flags=(-O2 -ffunction-sections -fdata-sections -ffile-prefix-map="$root"=. -DUN_COND_REALTIME -I. -I"$lwip/include")
    rm -rf "$out/objects" && mkdir -p "$out/objects"
    objects=()
    compile() {
        local object="$out/objects/$2"
        "$PS5_PAYLOAD_SDK/bin/prospero-clang" "${@:3}" "${flags[@]}" -c -o "$object" "$1"
        objects+=("$object")
    }
    for source in *.c; do compile "$source" "${source%.c}.o" -Wall -Wextra -Werror; done
    for source in "$lwip"/core/*.c "$lwip"/core/ipv4/*.c "$lwip"/api/*.c "$lwip"/netif/ethernet.c; do
        name=${source#"$lwip"/}; name=${name//\//-}
        compile "$source" "lwip-${name%.c}.o" -w
    done
    "$PS5_PAYLOAD_SDK/bin/prospero-clang" -Wl,--gc-sections -o "$out/usb-ethernet.elf" "${objects[@]}" -lpthread
' bash "$root" "$out")
python3 "$root/tools/check_payload_startup.py" "$out/usb-ethernet.elf"
echo "USB Ethernet daemon: $out/usb-ethernet.elf ($(shasum -a 256 "$out/usb-ethernet.elf" | cut -c1-16)…)"
