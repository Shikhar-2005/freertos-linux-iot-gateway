#!/usr/bin/env bash
# Build the freertos-linux-iot-gateway Linux image with Buildroot. Run inside WSL2 (Ubuntu):
#
#     bash /mnt/d/Projects/freertos-linux-iot-gateway/linux-gateway/scripts/build.sh
#
# First build downloads ~400 MB of sources and takes 30-60 minutes.
# Later builds only rebuild what changed (a few minutes).
#
# Output: linux-gateway/images/Image (kernel) + rootfs.ext4 (root filesystem)
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"         # linux-gateway/ (on the Windows drive)
WORK="${GATEWAY_BUILD_DIR:-$HOME/freertos-linux-iot-gateway-build}"               # build on the Linux filesystem: much faster
BR_BRANCH="${BR_BRANCH:-2025.02.x}"               # Buildroot long-term-support branch

# Buildroot refuses a PATH containing spaces, which WSL adds from Windows.
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin

need=(build-essential libncurses-dev bc cpio unzip rsync wget file git python3 perl patch)
missing=()
for p in "${need[@]}"; do dpkg -s "$p" >/dev/null 2>&1 || missing+=("$p"); done
mkdir -p "$WORK"
# Tools unpacked without root (see below) live here.
export PATH="$WORK/hosttools/usr/bin:$WORK/hosttools/bin:$PATH"
if [ ${#missing[@]} -gt 0 ]; then
    if sudo -n true 2>/dev/null || [ -t 0 ]; then
        echo ">>> installing build dependencies: ${missing[*]}"
        sudo apt-get update
        sudo apt-get install -y --no-install-recommends "${missing[@]}"
    else
        # No terminal to type a sudo password: download Ubuntu's own packages
        # and unpack them into $WORK/hosttools instead (works for simple tools like cpio).
        echo ">>> no sudo available - unpacking without root: ${missing[*]}"
        mkdir -p "$WORK/debs" "$WORK/hosttools"
        (cd "$WORK/debs" && apt-get download "${missing[@]}")
        for d in "$WORK"/debs/*.deb; do dpkg -x "$d" "$WORK/hosttools"; done
    fi
fi

if [ ! -d "$WORK/buildroot" ]; then
    echo ">>> cloning Buildroot $BR_BRANCH"
    git clone --depth 1 -b "$BR_BRANCH" https://gitlab.com/buildroot.org/buildroot.git "$WORK/buildroot"
fi

# Copy our external tree into the Linux filesystem (keeps permissions sane).
rsync -a --delete --exclude images "$HERE/" "$WORK/external/"

cd "$WORK/buildroot"
if [ ! -f "$WORK/output/.config" ] || [ "$HERE/configs/freertos-linux-iot-gateway.config" -nt "$WORK/output/.config" ]; then
    echo ">>> configuring: qemu_aarch64_virt_defconfig + configs/freertos-linux-iot-gateway.config"
    make O="$WORK/output" BR2_EXTERNAL="$WORK/external" qemu_aarch64_virt_defconfig
    support/kconfig/merge_config.sh -m -O "$WORK/output" "$WORK/output/.config" "$WORK/external/configs/freertos-linux-iot-gateway.config"
    make O="$WORK/output" olddefconfig
fi

# Always rebuild our own package so edits to telemetryd.c are picked up.
make O="$WORK/output" telemetryd-dirclean >/dev/null 2>&1 || true

echo ">>> building (this is the long part)"
make O="$WORK/output" -j"$(nproc)"

mkdir -p "$HERE/images"
cp "$WORK/output/images/Image" "$WORK/output/images/rootfs.ext4" "$HERE/images/"
echo
echo ">>> done: $HERE/images/{Image,rootfs.ext4}"
echo ">>> start it from Windows PowerShell:  D:\\Projects\\freertos-linux-iot-gateway\\linux-gateway\\scripts\\run-qemu.ps1"
