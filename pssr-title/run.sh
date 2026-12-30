cd ~/w/pssr-title; sed 's#/app0/#/tmp/pt/#g' pssr_test.c > host/t.c
gcc -D_GNU_SOURCE -g -O2 -mavx2 -mf16c -Wall -Wno-missing-field-initializers -I. -I$HOME/w/PS5_Mesa/src/amd/vulkan -I ~/w/pw-src/native host/t.c host/shim.c ~/w/mesa-host-build/src/amd/vulkan/libvulkan_radeon.so -Wl,-rpath,$HOME/w/mesa-host-build/src/amd/vulkan -lm -lpthread -ldl -rdynamic -o host/t || exit 1
rm -rf /tmp/pt; mkdir /tmp/pt; cd /tmp/pt; RADV_FORCE_FAMILY=navi21 timeout 60 ~/w/pssr-title/host/t; cat pssr-test.txt
