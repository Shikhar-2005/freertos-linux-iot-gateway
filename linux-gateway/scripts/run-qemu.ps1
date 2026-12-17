# run-qemu.ps1 - boot the freertos-linux-iot-gateway Linux image in QEMU on Windows.
#
#   D:\Projects\freertos-linux-iot-gateway\linux-gateway\scripts\run-qemu.ps1
#
# Needs QEMU for Windows:   winget install SoftwareFreedomConservancy.QEMU
# Needs the image built by scripts/build.sh (in WSL) in linux-gateway\images\.
#
# Forwarded ports (on every network interface of this PC):
#   1883 -> MQTT broker inside Linux   (the ESP32 bridge connects here)
#   8088 -> web dashboard              (open http://localhost:8088/index.html)
# The first time, Windows Firewall asks whether QEMU may accept connections:
# allow it on Private networks, or the ESP32 cannot reach the broker.
#
# Log in as "root" (no password). Quit: Ctrl+A then X.
$ErrorActionPreference = "Stop"
$img = Join-Path (Split-Path $PSScriptRoot -Parent) "images"
foreach ($f in "Image", "rootfs.ext4") {
    if (-not (Test-Path (Join-Path $img $f))) { throw "$img\$f missing - run scripts/build.sh in WSL first" }
}

$qemu = (Get-Command qemu-system-aarch64.exe -ErrorAction SilentlyContinue).Source
if (-not $qemu) {
    # default install folders: D:\Tools\qemu (installed with winget --location) or Program Files
    $qemu = @("D:\Tools\qemu\qemu-system-aarch64.exe", "$env:ProgramFiles\qemu\qemu-system-aarch64.exe") |
        Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not (Test-Path $qemu)) { throw "QEMU not found. Install it with: winget install SoftwareFreedomConservancy.QEMU" }

& $qemu -M virt -cpu cortex-a53 -smp 2 -m 512 -nographic `
    -kernel "$img\Image" -append "rootwait root=/dev/vda console=ttyAMA0" `
    -drive "file=$img\rootfs.ext4,if=none,format=raw,id=hd0" -device virtio-blk-device,drive=hd0 `
    -netdev "user,id=eth0,hostfwd=tcp::1883-:1883,hostfwd=tcp::8088-:80" -device virtio-net-device,netdev=eth0
