#!/bin/bash
# Compila todo desde fuentes y deja los archivos de la microSD en boot/ y u-boot/.
#
#   ./build.sh            (todo)
#   ./build.sh kernel     (solo una etapa: kernel uboot libs apps rootfs)
#
# Requiere (Debian/Ubuntu):
#   sudo apt install gcc-arm-linux-gnueabihf make bc bison flex libssl-dev \
#        cmake ninja-build nasm swig python3-dev python3-setuptools u-boot-tools \
#        device-tree-compiler cpio curl git
set -euo pipefail

TOP="$(dirname "$(readlink -f "$0")")"
B="$TOP/build"            # descargas y compilación (ignorado por git)
OUT="$TOP/boot"
CROSS=arm-linux-gnueabihf-
J=$(nproc)
mkdir -p "$B" "$OUT"

LINUX_VER=6.12.117
UBOOT_VER=2025.01
LJT_VER=3.2.1
BUSYBOX_VER=1.37.0
WPA_VER=2.11
QUIRC_COMMIT=f2e4271ae43a15d9263704e07bc86cba5697d74d
CFLAGS_A8="-O3 -mcpu=cortex-a8 -mfpu=neon -mfloat-abi=hard -ftree-vectorize"

fetch() { [ -s "$B/$2" ] || curl -fL -o "$B/$2" "$1"; }

kernel() {
	fetch https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$LINUX_VER.tar.xz linux.tar.xz
	if [ ! -d "$B/linux-$LINUX_VER" ]; then
		tar -C "$B" -xf "$B/linux.tar.xz"
		for p in "$TOP"/kernel/patches/*.patch; do patch -d "$B/linux-$LINUX_VER" -p1 < "$p"; done
	fi
	cd "$B/linux-$LINUX_VER"
	cp "$TOP/kernel/config-$LINUX_VER-hd2" .config
	make ARCH=arm CROSS_COMPILE=$CROSS olddefconfig
	make ARCH=arm CROSS_COMPILE=$CROSS -j$J zImage dtbs modules
	cp arch/arm/boot/zImage "$OUT/zImage-hd2"
	cp arch/arm/boot/dts/allwinner/sun4i-a10-jesurun-hd2.dtb "$OUT/hd2.dtb"
}

uboot() {
	fetch https://ftp.denx.de/pub/u-boot/u-boot-$UBOOT_VER.tar.bz2 u-boot.tar.bz2
	if [ ! -d "$B/u-boot-$UBOOT_VER" ]; then
		tar -C "$B" -xf "$B/u-boot.tar.bz2"
		patch -d "$B/u-boot-$UBOOT_VER" -p1 < "$TOP/u-boot/0001-sunxi-axp209-force-vbus-path-no-vhold.patch"
	fi
	cd "$B/u-boot-$UBOOT_VER"
	make CROSS_COMPILE=$CROSS Mini-X_defconfig
	make CROSS_COMPILE=$CROSS -j$J
	cp u-boot-sunxi-with-spl.bin "$TOP/u-boot/u-boot-hd2-vbus.bin"
}

libs() {
	# libjpeg-turbo (estático, NEON)
	fetch https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/$LJT_VER/libjpeg-turbo-$LJT_VER.tar.gz ljt.tar.gz
	[ -d "$B/libjpeg-turbo-$LJT_VER" ] || tar -C "$B" -xzf "$B/ljt.tar.gz"
	mkdir -p "$B/ljt-build" && cd "$B/ljt-build"
	cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TOP/third_party/toolchain-arm.cmake" \
		-DENABLE_SHARED=OFF -DENABLE_STATIC=ON -DWITH_SIMD=ON -DWITH_TURBOJPEG=ON \
		-DCMAKE_INSTALL_PREFIX="$B/ljt" "../libjpeg-turbo-$LJT_VER"
	ninja install
	# stb_image (dominio público) y quirc (ISC)
	mkdir -p "$B/stb"; [ -s "$B/stb/stb_image.h" ] || curl -fL -o "$B/stb/stb_image.h" \
		https://raw.githubusercontent.com/nothings/stb/master/stb_image.h
	[ -d "$B/quirc" ] || git clone https://github.com/dlbeer/quirc "$B/quirc"
	git -C "$B/quirc" checkout -q $QUIRC_COMMIT
	# BusyBox estático
	fetch https://busybox.net/downloads/busybox-$BUSYBOX_VER.tar.bz2 busybox.tar.bz2
	[ -d "$B/busybox-$BUSYBOX_VER" ] || tar -C "$B" -xf "$B/busybox.tar.bz2"
	cd "$B/busybox-$BUSYBOX_VER"
	make CROSS_COMPILE=$CROSS defconfig
	sed -i -e 's/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/' -e 's/^CONFIG_TC=y/# CONFIG_TC is not set/' .config
	make CROSS_COMPILE=$CROSS -j$J busybox
	# wpa_supplicant estático (WEXT, cripto interna)
	fetch https://w1.fi/releases/wpa_supplicant-$WPA_VER.tar.gz wpa.tar.gz
	[ -d "$B/wpa_supplicant-$WPA_VER" ] || tar -C "$B" -xzf "$B/wpa.tar.gz"
	cd "$B/wpa_supplicant-$WPA_VER/wpa_supplicant"
	cp "$TOP/third_party/wpa_supplicant.config" .config
	make CC=${CROSS}gcc LDFLAGS=-static -j$J wpa_supplicant wpa_cli
	# tinyalsa (micrófono opcional)
	fetch https://github.com/tinyalsa/tinyalsa/archive/refs/tags/v2.0.0.tar.gz tinyalsa.tar.gz
	[ -d "$B/tinyalsa-2.0.0" ] || tar -C "$B" -xzf "$B/tinyalsa.tar.gz"
	mkdir -p "$B/tinyalsa-2.0.0/build" && cd "$B/tinyalsa-2.0.0/build"
	cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TOP/third_party/toolchain-arm.cmake" \
		-DBUILD_SHARED_LIBS=OFF -DCMAKE_EXE_LINKER_FLAGS=-static ..
	ninja
	# firmware del WiFi RTL8188EUS (linux-firmware)
	mkdir -p "$B/fw"; [ -s "$B/fw/rtl8188eufw.bin" ] || curl -fL -o "$B/fw/rtl8188eufw.bin" \
		"https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/rtlwifi/rtl8188eufw.bin"
}

apps() {
	cd "$TOP/uvc-bridge"
	local Q="$B/quirc/lib"
	${CROSS}gcc -static $CFLAGS_A8 -Wall -Wno-format-truncation \
		-I"$B/ljt/include" -I"$B/stb" -I"$Q" -o "$B/uvc-bridge" uvc-bridge.c \
		$Q/quirc.c $Q/decode.c $Q/identify.c $Q/version_db.c "$B/ljt/lib/libturbojpeg.a" -lm
	local T="$B/tinyalsa-2.0.0"
	${CROSS}gcc -static -O2 -Wall -I"$T/include" -o "$B/mic-bridge" mic-bridge.c "$T/build/libtinyalsa.a" -ldl
	${CROSS}gcc -static -O2 -Wall -o "$B/capt" capt.c
}

rootfs() {
	local K="$B/linux-$LINUX_VER" R="$B/rootfs"
	rm -rf "$R"; cp -a "$TOP/rootfs" "$R"
	mkdir -p "$R"/{dev,proc,sys,tmp,mnt,config,etc,sbin,lib/modules,lib/firmware/rtlwifi}
	cp "$B/busybox-$BUSYBOX_VER/busybox" "$R/bin/"
	cp "$B/uvc-bridge" "$B/mic-bridge" "$B/capt" "$R/bin/"
	cp "$B/tinyalsa-2.0.0/build/"{tinymix,tinycap,tinypcminfo} "$R/bin/"
	cp "$B/wpa_supplicant-$WPA_VER/wpa_supplicant/"{wpa_supplicant,wpa_cli} "$R/bin/"
	cp "$K/drivers/media/i2c/s5k4ec.ko" "$K/drivers/net/wireless/realtek/rtl8xxxu/rtl8xxxu.ko" "$R/lib/modules/"
	${CROSS}strip --strip-debug "$R"/lib/modules/*.ko
	cp "$B/fw/rtl8188eufw.bin" "$R/lib/firmware/rtlwifi/"
	(cd "$R" && find . | cpio -o -H newc --quiet | gzip -9) > "$B/initrd-hd2.gz"
	mkimage -A arm -O linux -T ramdisk -C none -d "$B/initrd-hd2.gz" "$OUT/uInitrd-hd2" >/dev/null
	mkimage -A arm -O linux -T script -C none -d "$TOP/boot/hd2boot.cmd" "$OUT/hd2boot.scr" >/dev/null
}

if [ $# -eq 0 ]; then set -- kernel uboot libs apps rootfs; fi
for step in "$@"; do echo "=== $step ==="; ( $step ); done
echo "Listo. Archivos en boot/ y u-boot/. Graba la microSD con: sudo ./crear-microsd.sh /dev/sdX"
