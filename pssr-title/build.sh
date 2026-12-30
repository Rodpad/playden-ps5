#!/usr/bin/env bash
# The PSSR test title: DIST/FAKE78990. Needs the RADV archive and the module builder with --stub-library.
set -euo pipefail
export PATH=/usr/lib/llvm-18/bin:$PATH LC_ALL=C
here=$(cd "$(dirname "$0")" && pwd); W=~/w; root=$W/mpereiraesaa_PS5_Vulkan; pw=$W/pw-src; mesa=$W/PS5_Mesa
sdk=$root/.deps/native/ps5-payload-sdk; native=$root/tooling/native; tool=$W/prx-foundation/build/host/ps5-native-tool
archive=$root/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a
work=$here/build; mkdir -p "$work/stubs"
cc() { PS5_PAYLOAD_SDK="$sdk" sh "$root/tooling/prospero-clang18" "$@"; }
cc -std=gnu11 -O3 -ffast-math -fno-finite-math-only -mavx2 -mf16c -Wall -Wextra -I$root/.deps/native/radv-release/include -I$(dirname $(find $mesa/src/amd/vulkan -name radv_ps5_pssr.h)) -I$pw/native -c $here/pssr_test.c -o $work/pssr_test.o
cc -std=c11 -O2 -Wall -Wextra -c $pw/native/pw_psml_ps5.c -o $work/psml.o
for u in pw_data_mount pw_lapy_elevation ps5log/ps5log_ps5_net; do cc -std=c11 -O2 -Wall -Wextra -I$pw/native -I$pw/native/ps5log -c $pw/native/$u.c -o $work/$(basename $u).o; done
cc -std=c11 -O2 -c $pw/wine/ps5/pw_wine_prx.c -o $work/prx.o
cc -std=c++20 -O2 -fno-exceptions -fno-rtti -c $native/app_crt.cpp -o $work/crt.o
cc -std=c++20 -O2 -fno-exceptions -fno-rtti -c $native/app_cpp_runtime.cpp -o $work/cpp.o
for l in "libSceAgc agc_canary_link_stub.c" "libSceAgcDriver agc_driver_canary_link_stub.c"; do set -- $l
  cc -std=c11 -O2 -fPIC -c $root/vendor/ps5/sdk/stubs/$2 -o $work/$1.o
  $sdk/bin/prospero-lld --shared -soname $1.prx -o $work/stubs/$1.so $work/$1.o; done
source $root/tools/radv-link.sh; radv_link_recipe "$root" "$sdk" "$archive"
llvm-nm -g "$archive" 2>/dev/null | awk '$1 == "w" {print $2}' | sort -u | awk '{print "PROVIDE_HIDDEN(" $0 " = 0);"}' > $work/zero.ld
$sdk/bin/prospero-lld "${radv_linker_script[@]}" --eh-frame-hdr -T $work/zero.ld "${radv_link_flags[@]}" --version-script $native/app-symbols.map --exclude-libs=ALL -e _start -o $work/pie.elf \
  $work/{crt,cpp,pssr_test,psml,prx,pw_data_mount,pw_lapy_elevation,ps5log_ps5_net}.o $work/stubs/libSceAgc.so $work/stubs/libSceAgcDriver.so "${radv_link_inputs[@]}" --as-needed $sdk/target/lib/*.so
$tool link --in $work/pie.elf --out $work/eboot.elf --stub-dir $sdk/target/lib --stub $work/stubs/libSceAgc.so --stub $work/stubs/libSceAgcDriver.so --module-sdk 0x02000009 --companion-sdk 0x08050001 --file-name eboot.elf
app=$here/FAKE78990; rm -rf $app; mkdir -p $app/sce_sys $app/sce_module
$tool self --sign --in $work/eboot.elf --out $app/eboot.bin --magic 0x1D3D154F
cp $W/kit-out/playden-kit/titles/any-title-147b252/sce_module/libc.prx $W/prx/sce_module/pw_psml.prx $app/sce_module/
cp $W/kit-out/playden-kit/titles/any-title-147b252/lapy.elf $app/
cp $root/sce_sys/icon0.png $app/sce_sys/
python3 - "$root/sce_sys/param-radv.json" $app/sce_sys/param.json <<'P'
import json,sys
p=json.load(open(sys.argv[1]))
p.update(titleId="FAKE78990",conceptId="78990",contentId="UP9000-FAKE78990_00-PSSRTEST00000001",attribute3=0x40040|0x400000,psml={"mfsrVersion":"11.00"})
p["localizedParameters"]["en-US"]["titleName"]="PSSR test"
json.dump(p,open(sys.argv[2],"w"),indent=2)
P
echo 1 > $app/elevate.txt
chmod 755 $app/eboot.bin $app/lapy.elf $app/sce_module/*.prx; ls -laR $app
