CLANG    := clang
LLD      := ld.lld
OBJCOPY  := llvm-objcopy
OBJDUMP  := llvm-objdump
PYTHON   := python3

BUILD    := build

A64_COMMON_FLAGS := \
    --target=aarch64-none-elf \
    -ffreestanding -nostdlib -nostdinc -fno-builtin -fno-common \
    -mgeneral-regs-only -mstrict-align -mcmodel=small \
    -fno-pie -fno-pic -fno-stack-protector -fno-asynchronous-unwind-tables \
    -Os \
    -Iinclude -isystem include/libc \
    -Wno-unused-variable -Wno-unused-function -Wno-pointer-sign \
    -Wno-format -Wno-sign-compare -Wno-deprecated-non-prototype

A64_KERN_CFLAGS := $(A64_COMMON_FLAGS) -ffunction-sections -fdata-sections
HOST_COMMON_FLAGS := \
    -O2 -g -fno-common \
    -DLANTERN_HOST_TEST -DS5II_HOST_TEST \
    -D_DEFAULT_SOURCE \
    -Iinclude \
    -Wno-unused-variable -Wno-unused-function -Wno-pointer-sign \
    -Wno-format -Wno-sign-compare -Wno-deprecated-non-prototype

KERN_SRCS := \
    runtime/lantern_libc.c \
    kernel/kern_disp.c \
    kernel/kern_disp_own.c \
    kernel/kern_disp_plane.c \
    kernel/kern_live_hud.c \
    kernel/kern_hud_lbui.c \
    kernel/kern_page_fsm.c \
    kernel/kern_input.c \
    kernel/kern_osal.c \
    kernel/kern_instruments.c \
    kernel/kern_hud_provider.c \
    kernel/kern_main.c \
    shell/home_ui.c \
    modules/mod_settings.c \

A64_KERN_OBJS := \
    $(BUILD)/a64/crt0.o \
    $(BUILD)/a64/kern_down2x_asm.o \
    $(patsubst %.c,$(BUILD)/a64/%.o,$(notdir $(KERN_SRCS)))

HOST_KERN_OBJS := \
    $(patsubst %.c,$(BUILD)/host/%.o,$(notdir $(KERN_SRCS))) \
    $(BUILD)/host/lantern_host_test.o

.PHONY: all clean audit test hil prores-patch verify-patch b15-test lxdump-test memsnap-test sdd1-test

all: $(BUILD)/lantern_loader_payload.bin $(BUILD)/lantern_btn_boot_stub.bin $(BUILD)/lantern_warm_boot_stub.bin $(BUILD)/BULB.TXT $(BUILD)/lantern_host_test audit test hil

$(BUILD) $(BUILD)/a64 $(BUILD)/host:
	mkdir -p $@

# --- T1 volatile ProRes RAW table patch (<= 720 B cave) ---
$(BUILD)/prores_raw_patch.bin: patches/prores_raw_patch.S | $(BUILD)
	$(CLANG) --target=aarch64-none-elf -c $< -o $(BUILD)/prores_raw_patch.o
	$(OBJCOPY) -O binary $(BUILD)/prores_raw_patch.o $@
	@sz=$$(wc -c < $@); echo "prores_raw_patch: $$sz B (cave limit 720 B)"; test $$sz -le 720

prores-patch: $(BUILD)/prores_raw_patch.bin

verify-patch: prores-patch
	$(PYTHON) tools/verify_prores_raw_patch.py
	$(PYTHON) tools/verify_patch_payload.py

lxdump-test:
	$(PYTHON) tools/lxdump_check.py --selftest

memsnap-test:
	$(PYTHON) -I tools/memsnap_diff.py --selftest

b15-test:
	$(PYTHON) tools/test_b15_video_nr_diff.py

# --- Stage-1 Cave Loader (<= 512 B) ---
$(BUILD)/lantern_loader_payload.bin: loader/lantern_loader_payload.s | $(BUILD)
	$(CLANG) --target=aarch64-none-elf -c $< -o $(BUILD)/loader.o
	@! $(OBJDUMP) -r $(BUILD)/loader.o | grep -q R_AARCH64 || (echo "ERROR: unresolved relocations in loader.o"; exit 1)
	$(OBJCOPY) -O binary $(BUILD)/loader.o $@
	@sz=$$(wc -c < $@); echo "lightbulb_loader: $$sz B (limit 512 B)"; test $$sz -le 512

# --- Volatile On-Demand AF-ON+DISP SD Boot Stub (<= 512 B, cave 0x1_1FCF_0000) ---
$(BUILD)/lantern_btn_boot_stub.bin: loader/lantern_btn_boot_stub.s | $(BUILD)
	$(CLANG) --target=aarch64-none-elf -c $< -o $(BUILD)/btn_boot_stub.o
	@! $(OBJDUMP) -r $(BUILD)/btn_boot_stub.o | grep -q R_AARCH64 || (echo "ERROR: unresolved relocations in btn_boot_stub.o"; exit 1)
	$(OBJCOPY) -O binary $(BUILD)/btn_boot_stub.o $@
	@sz=$$(wc -c < $@); echo "lightbulb_btn_boot_stub: $$sz B (limit 512 B)"; test $$sz -le 512

$(BUILD)/lantern_btn_boot_stub.h: $(BUILD)/lantern_btn_boot_stub.bin
	$(PYTHON) -c "import pathlib; b=pathlib.Path('$<').read_bytes(); pathlib.Path('$@').write_text('static const uint8_t g_lantern_btn_boot_stub[] = {'+','.join(str(x) for x in b)+'};\n')"

# --- Volatile Warm-Resume Stage-1 Auto-Start Stub (<= 1488 B, cave 0x1_0F93_7600) ---
$(BUILD)/lantern_warm_boot_stub.bin: loader/lantern_warm_boot_stub.s | $(BUILD)
	$(CLANG) --target=aarch64-none-elf -c $< -o $(BUILD)/warm_boot_stub.o
	@! $(OBJDUMP) -r $(BUILD)/warm_boot_stub.o | grep -q R_AARCH64 || (echo "ERROR: unresolved relocations in warm_boot_stub.o"; exit 1)
	$(OBJCOPY) -O binary $(BUILD)/warm_boot_stub.o $@
	@sz=$$(wc -c < $@); echo "lightbulb_warm_boot_stub: $$sz B (limit 1488 B)"; test $$sz -le 1488

$(BUILD)/lantern_warm_boot_stub.h: $(BUILD)/lantern_warm_boot_stub.bin
	$(PYTHON) -c "import pathlib; b=pathlib.Path('$<').read_bytes(); pathlib.Path('$@').write_text('static const uint8_t g_lantern_warm_boot_stub[] = {'+','.join(str(x) for x in b)+'};\n')"

# --- AArch64 Kernel + Shell + Modules ---
$(BUILD)/a64/crt0.o: runtime/crt0.S | $(BUILD)/a64
	$(CLANG) --target=aarch64-none-elf -c $< -o $@

$(BUILD)/a64/kern_down2x_asm.o: kernel/kern_down2x_asm.S | $(BUILD)/a64
	$(CLANG) --target=aarch64-none-elf -c $< -o $@

$(BUILD)/a64/lantern_libc.o: runtime/lantern_libc.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_disp.o: kernel/kern_disp.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_disp_own.o: kernel/kern_disp_own.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_disp_plane.o: kernel/kern_disp_plane.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_live_hud.o: kernel/kern_live_hud.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_hud_lbui.o: kernel/kern_hud_lbui.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_page_fsm.o: kernel/kern_page_fsm.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_input.o: kernel/kern_input.c include/*.h $(BUILD)/lantern_btn_boot_stub.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -I$(BUILD) -c $< -o $@

$(BUILD)/a64/kern_osal.o: kernel/kern_osal.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_instruments.o: kernel/kern_instruments.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_hud_provider.o: kernel/kern_hud_provider.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/kern_main.o: kernel/kern_main.c include/*.h $(BUILD)/lantern_warm_boot_stub.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -I$(BUILD) -c $< -o $@

$(BUILD)/a64/home_ui.o: shell/home_ui.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/a64/mod_settings.o: modules/mod_settings.c include/*.h | $(BUILD)/a64
	$(CLANG) $(A64_KERN_CFLAGS) -c $< -o $@

$(BUILD)/BULB.elf: $(A64_KERN_OBJS) linker.ld
	$(LLD) -T linker.ld --gc-sections -Map=$(BUILD)/BULB.map -o $@ $(A64_KERN_OBJS)

$(BUILD)/BULB.TXT: $(BUILD)/BULB.elf
	$(OBJCOPY) -O binary $< $@
	@wc -c $@

# --- Host x86_64 Automated Release Test ---
$(BUILD)/host/lantern_libc.o: runtime/lantern_libc.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_disp.o: kernel/kern_disp.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_disp_own.o: kernel/kern_disp_own.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_disp_plane.o: kernel/kern_disp_plane.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_live_hud.o: kernel/kern_live_hud.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_hud_lbui.o: kernel/kern_hud_lbui.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_page_fsm.o: kernel/kern_page_fsm.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_input.o: kernel/kern_input.c include/*.h $(BUILD)/lantern_btn_boot_stub.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -I$(BUILD) -c $< -o $@

$(BUILD)/host/kern_osal.o: kernel/kern_osal.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_instruments.o: kernel/kern_instruments.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_hud_provider.o: kernel/kern_hud_provider.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/kern_main.o: kernel/kern_main.c include/*.h $(BUILD)/lantern_warm_boot_stub.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -I$(BUILD) -c $< -o $@

$(BUILD)/host/home_ui.o: shell/home_ui.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/mod_settings.o: modules/mod_settings.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/host/lantern_host_test.o: host_test/lantern_host_test.c include/*.h | $(BUILD)/host
	$(CLANG) $(HOST_COMMON_FLAGS) -c $< -o $@

$(BUILD)/lantern_host_test: $(HOST_KERN_OBJS)
	$(CLANG) -o $@ $(HOST_KERN_OBJS) -lm

audit: $(BUILD)/BULB.TXT $(BUILD)/lantern_loader_payload.bin
	$(PYTHON) tools/verify_layout.py

test: $(BUILD)/lantern_host_test
	./$(BUILD)/lantern_host_test

hil: $(BUILD)/BULB.TXT $(BUILD)/lantern_loader_payload.bin $(BUILD)/lantern_host_test
	$(PYTHON) tools/hil_test.py

clean:
	rm -rf $(BUILD)

sdd1-test: linux/lb_sdd1_test.c linux/lb_sdd1_bridge.c linux/lb_sdd_abi.h | $(BUILD)
	$(CLANG) -O2 -Wall -Wextra -Ilinux $< -o $(BUILD)/lb_sdd1_test
	./$(BUILD)/lb_sdd1_test $${LB_MOV_FIXTURE:+"$$LB_MOV_FIXTURE"}

# Use a configured kernel build tree matching the target. Keep the
# development module separate from the RTOS payload and source tree.
.PHONY: sdd1-module
sdd1-module: linux/slot2-session.sh | $(BUILD)
	@test -n "$(KDIR)" || { echo "Set KDIR to a configured Linux build tree"; exit 1; }
	mkdir -p $(BUILD)/sdd1
	sh -n linux/slot2-session.sh
	cp linux/slot2-session.sh $(BUILD)/sdd1/
	cp linux/Kbuild linux/lb_sdd1_bridge.c linux/lb_sdd_abi.h $(BUILD)/sdd1/
	$(MAKE) -C "$(KDIR)" M="$(abspath $(BUILD)/sdd1)" modules
