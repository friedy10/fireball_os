# Fireball OS Makefile

# Try to find a cross-compiler
CROSS_COMPILE ?= $(shell \
	command -v aarch64-elf-gcc >/dev/null 2>&1 && echo "aarch64-elf-" || \
	(command -v aarch64-none-elf-gcc >/dev/null 2>&1 && echo "aarch64-none-elf-" || \
	(command -v aarch64-linux-gnu-gcc >/dev/null 2>&1 && echo "aarch64-linux-gnu-" || \
	echo "aarch64-elf-")))

CC      = $(CROSS_COMPILE)gcc
LD      = $(CROSS_COMPILE)ld
OBJCOPY = $(CROSS_COMPILE)objcopy
OBJDUMP = $(CROSS_COMPILE)objdump

CFLAGS  = -std=gnu11 -ffreestanding -nostdlib -nostdinc -mgeneral-regs-only \
          -march=armv8-a -mno-outline-atomics -mstrict-align -O2 -Wall -Wextra \
          -Wno-unused-parameter -Wno-format \
          -Isrc -fno-stack-protector -fno-builtin \
          -Wno-missing-field-initializers

ASFLAGS = -march=armv8-a

LDFLAGS = -nostdlib -T link.ld

# Source files
C_SRCS  = $(wildcard src/*.c)
S_SRCS  = $(wildcard src/*.S)

C_OBJS  = $(C_SRCS:.c=.o)
S_OBJS  = $(S_SRCS:.S=.o)
OBJS    = $(S_OBJS) $(C_OBJS)

TARGET  = fireball.elf
BINARY  = fireball.bin

.PHONY: all clean run debug

all: $(BINARY)

$(BINARY): $(TARGET)
	$(OBJCOPY) -O binary $< $@

$(TARGET): $(OBJS) link.ld
	$(LD) $(LDFLAGS) -o $@ $(OBJS)

src/%.o: src/%.c src/kernel.h
	$(CC) $(CFLAGS) -c $< -o $@

src/%.o: src/%.S
	$(CC) $(ASFLAGS) -c $< -o $@

clean:
	rm -f src/*.o $(TARGET) $(BINARY)

run: $(BINARY)
	./run.sh

debug: $(BINARY)
	./run.sh -d

disasm: $(TARGET)
	$(OBJDUMP) -d $< | less
