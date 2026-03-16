# Fireball OS

A hobby operating system for AArch64 (ARM64) with a graphical desktop environment, built from scratch.

![Fireball OS Desktop](screenshot.png)

## Features

- **AArch64 kernel** running on QEMU virt machine (Cortex-A72)
- **SMP support** with 4 CPU cores
- **Preemptive multitasking** with priority-based round-robin scheduler
- **GICv3 interrupt controller** and ARM generic timer
- **Virtio GPU** with 1024x768 framebuffer
- **Virtio input** for keyboard and mouse
- **Windowed desktop environment** with taskbar, start menu, and mouse cursor
- **Built-in applications**:
  - Terminal emulator
  - Snake game
  - Minesweeper
  - Calculator
  - System Monitor (btop-like task/CPU/memory viewer)

## Building

Requires an `aarch64-elf` cross-compiler toolchain and QEMU.

```bash
# Install dependencies (macOS)
brew install aarch64-elf-gcc qemu

# Build and run
./run.sh
```

## Usage

```
./run.sh           # Launch with GUI window
./run.sh --no-gui  # Serial-only (no display)
./run.sh -d        # Wait for GDB on localhost:1234
```

Click the **Start** button in the taskbar to open the application menu.

## Architecture

- **Boot**: `src/boot.S` — EL2→EL1 drop, BSS clear, SMP secondary boot, exception vectors
- **Kernel**: `src/main.c` — subsystem initialization
- **Scheduler**: `src/sched.c` — preemptive round-robin with per-CPU run queues
- **Interrupts**: `src/exception.c`, `src/gic.c` — GICv3 IRQ handling
- **Timer**: `src/timer.c` — ARM generic timer (PPI 30)
- **Memory**: `src/pmm.c` — physical page allocator
- **Graphics**: `src/virtio_gpu.c`, `src/gui.c` — virtio-gpu framebuffer and drawing primitives
- **Input**: `src/virtio_input.c` — virtio keyboard/mouse
- **Desktop**: `src/desktop.c` — window manager, taskbar, start menu
- **Apps**: `src/apps.c` — terminal, snake, minesweeper, calculator, system monitor

## License

MIT
