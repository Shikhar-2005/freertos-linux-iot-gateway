#!/usr/bin/env bash
# Boot the gateway image in QEMU from Linux/WSL. Ctrl+A then X to quit.
# Ports: 1883 (MQTT) and 8088 -> 80 (web dashboard).
# Note: under WSL the ESP32 can only reach these ports if WSL uses mirrored
# networking; running QEMU on Windows (run-qemu.ps1) avoids that, so prefer it.
set -euo pipefail
IMG="$(cd "$(dirname "$0")/.." && pwd)/images"
exec qemu-system-aarch64 -M virt -cpu cortex-a53 -smp 2 -m 512 -nographic \
    -kernel "$IMG/Image" -append "rootwait root=/dev/vda console=ttyAMA0" \
    -drive file="$IMG/rootfs.ext4",if=none,format=raw,id=hd0 -device virtio-blk-device,drive=hd0 \
    -netdev user,id=eth0,hostfwd=tcp::1883-:1883,hostfwd=tcp::8088-:80 -device virtio-net-device,netdev=eth0
