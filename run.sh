#!/bin/bash
# Fireball OS - Build and Run
# Usage: ./run.sh           Launch with GUI window
#        ./run.sh --no-gui  Serial-only (no display)
#        ./run.sh -d        Wait for GDB on localhost:1234

QEMU=qemu-system-aarch64

if ! command -v $QEMU &>/dev/null; then
    echo "Error: qemu-system-aarch64 not found. Install with:"
    echo "  brew install qemu    (macOS)"
    echo "  apt install qemu-system-arm  (Linux)"
    exit 1
fi

# Build first
make -j$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4) || exit 1

DEBUG_FLAGS=""
NO_GUI=0
for arg in "$@"; do
    case "$arg" in
        -d)       DEBUG_FLAGS="-s -S"; echo "Waiting for GDB on localhost:1234..." ;;
        --no-gui) NO_GUI=1 ;;
    esac
done

if [ "$NO_GUI" -eq 1 ]; then
    exec $QEMU \
        -M virt,gic-version=3 \
        -cpu cortex-a72 \
        -smp 4 \
        -m 1G \
        -kernel fireball.bin \
        -nographic \
        -no-reboot \
        $DEBUG_FLAGS
else
    exec $QEMU \
        -M virt,gic-version=3 \
        -cpu cortex-a72 \
        -smp 4 \
        -m 1G \
        -kernel fireball.bin \
        -device virtio-gpu-device,xres=1024,yres=768 \
        -device virtio-keyboard-device \
        -device virtio-tablet-device \
        -serial stdio \
        -no-reboot \
        $DEBUG_FLAGS
fi
