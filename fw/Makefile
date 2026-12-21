# SPDX-License-Identifier: MIT AND Apache-2.0
# The compiler flags, defines and include paths are adapted from the demo Makefiles in JieLi's AC79 AIoT SDK,
# Copyright (c) 2024-2026 Zhuhai Jieli Technology Co., Ltd., under the Apache License 2.0, and changed for this
# firmware in 2026. See THIRD_PARTY_NOTICES.md.
#
# Builds the SMK-37 MIDI 2.0 firmware (sdk.elf) with JieLi's pi32v2 toolchain and the AC79 SDK.
# The SDK's own make.exe works: put <sdk>/tools/utils on PATH, or pass it as MAKE.
#
#   make -C fw TOOL_DIR=<this repository>/toolchain/jl-extract/C/JL/pi32/bin -j4
#
# Everything this makes goes under fw/build-scan (the keyboard firmware), fw/build-scan-raw (DEBUG_RAW=1: the same,
# plus the wheels' raw readings as controllers, for tuning) or fw/build-selftest (SELFTEST=1: the traffic generator,
# for a first check that the board enumerates). BLE=1 adds Bluetooth LE MIDI to any of them, in a directory with
# "-ble" on the end (fw/build-scan-ble). ELITE=1 names the device "SMK-37 Elite MIDI 2.0" instead of "SMK-37 Pro MIDI
# 2.0" and builds in a directory with "-elite" on the end; nothing else changes. Nothing is written into the SDK
# folder. The USB-only variants share the SDK objects in fw/build/obj/sdk, which do not depend on the variant. The BLE
# variants share fw/build/obj/sdk-ble.

TOOL_DIR ?= C:/JL/pi32/bin
SDK      ?= ../third_party/fw-AC79_AIoT_SDK
CORE     ?= ../src/core
SELFTEST ?= 0
DEBUG_RAW ?= 0
BLE      ?= 0
ELITE    ?= 0
ifeq ($(SELFTEST), 1)
VARIANT  := selftest
else
ifeq ($(DEBUG_RAW), 1)
VARIANT  := scan-raw
else
VARIANT  := scan
endif
endif
# The Bluetooth defines change how the SDK sources compile, so a BLE build has its own SDK objects.
ifeq ($(BLE), 1)
VARIANT  := $(VARIANT)-ble
SDK_OBJ  ?= build/obj/sdk-ble
endif
# The model only changes our own objects (the device names), so the SDK objects are shared.
ifeq ($(ELITE), 1)
VARIANT  := $(VARIANT)-elite
endif
BUILD    ?= build-$(VARIANT)
SDK_OBJ  ?= build/obj/sdk

CC    := $(TOOL_DIR)/clang.exe
CXX   := $(TOOL_DIR)/clang.exe
LD    := $(TOOL_DIR)/pi32v2-lto-wrapper.exe
MKDIR := mkdir_win -p
RM    := rm -rf
export PATH := $(TOOL_DIR);$(SDK)/tools/utils;$(PATH)

OUT_ELF  := $(BUILD)/sdk.elf
OBJ_FILE := $(BUILD)/sdk.elf.objs.txt
OBJ      := $(BUILD)/obj

CFLAGS_COMMON := \
	-target pi32v2 \
	-integrated-as \
	-mcpu=r3 \
	-mfprev1 \
	-Wuninitialized \
	-Wno-invalid-noreturn \
	-fno-common \
	-Oz \
	-g \
	-flto \
	-fallow-pointer-null \
	-fprefer-gnu-section \
	-femulated-tls \
	-Wno-shift-negative-value \
	-Wframe-larger-than=2560 \
	-mllvm -pi32v2-large-program=true \
	-fms-extensions \
	-fno-unwind-tables \
	-ffunction-sections \
	-fdata-sections \
	-fmessage-length=0 \

# SDK code is compiled as JieLi ships it, with warnings off. Our code gets warnings.
CFLAGS_SDK := $(CFLAGS_COMMON) -w
CFLAGS_APP := $(CFLAGS_COMMON) -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -DSMK37_SELFTEST=$(SELFTEST) -DSMK37_DEBUG_RAW=$(DEBUG_RAW) -DSMK37_BLE=$(BLE) -DSMK37_ELITE=$(ELITE)

CXXFLAGS := \
	-std=gnu++14 \
	-fno-exceptions \
	-fno-rtti \

DEFINES := \
	-DSUPPORT_MS_EXTENSIONS \
	-DCONFIG_RELEASE_ENABLE \
	-DCONFIG_CPU_WL82 \
	-DCONFIG_FREE_RTOS_ENABLE \
	-DCONFIG_THREAD_ENABLE \
	-DCONFIG_AUDIO_ONCHIP \
	-D__GCC_PI32V2__ \
	-DCONFIG_NEW_ECC_ENABLE \
	-DCONFIG_EQ_SUPPORT_ASYNC \
	-DEQ_CORE_V1 \
	-DCONFIG_SFC_ENABLE \
	-DCONFIG_NO_SDRAM_ENABLE \
	-DEVENT_HANDLER_NUM_CONFIG=2 \
	-DEVENT_TOUCH_ENABLE_CONFIG=0 \
	-DEVENT_POOL_SIZE_CONFIG=256 \
	-DCONFIG_EVENT_KEY_MAP_ENABLE=0 \
	-DTIMER_POOL_NUM_CONFIG=15 \
	-DAPP_ASYNC_POOL_NUM_CONFIG=0 \
	-DVFS_ENABLE=1 \
	-DUSE_SDFILE_NEW=1 \
	-DSDFILE_STORAGE=1 \
	-DVFS_FILE_POOL_NUM_CONFIG=8 \
	-DVM_MAX_PAGE_ALIGN_SIZE_CONFIG=64*1024 \
	-DVM_MAX_SECTOR_ALIGN_SIZE_CONFIG=64*1024 \
	-DVM_ITEM_MAX_NUM=256 \
	-DCONFIG_UPDATA_ENABLE \
	-DCONFIG_OTA_UPDATA_ENABLE \
	-DCONFIG_ITEM_FORMAT_VM \
	-D_XOPEN_SOURCE=700 \
	-D_GNU_SOURCE \
	-D__ELF__ \

# The Bluetooth defines of JieLi's demo_ble. The prebuilt Bluetooth libraries expect them.
ifeq ($(BLE), 1)
DEFINES += \
	-DCONFIG_BT_ENABLE=1 \
	-DCONFIG_TWS_ENABLE \
	-DCONFIG_BTCTRLER_TASK_DEL_ENABLE \
	-DCONFIG_LMP_CONN_SUSPEND_ENABLE \
	-DCONFIG_LMP_REFRESH_ENCRYPTION_KEY_ENABLE
endif
# Our headers come first, so our app_config.h wins over the SDK demos'.
INCLUDES := \
	-Iinclude \
	-Isrc \
	-Isrc/usb \
	-I../src \
	-I$(SDK)/include_lib/c++ \
	-I$(SDK)/include_lib/c++/include \
	-I$(SDK)/include_lib/newlib/include \
	-I$(SDK)/include_lib/c++/simple_pthread \
	-I$(SDK)/include_lib \
	-I$(SDK)/include_lib/driver \
	-I$(SDK)/include_lib/driver/device \
	-I$(SDK)/include_lib/driver/cpu/wl82 \
	-I$(SDK)/include_lib/system \
	-I$(SDK)/include_lib/system/generic \
	-I$(SDK)/include_lib/btctrler \
	-I$(SDK)/include_lib/btctrler/port/wl82 \
	-I$(SDK)/include_lib/update \
	-I$(SDK)/include_lib/btstack/third_party/common \
	-I$(SDK)/include_lib/btstack/third_party/rcsp \
	-I$(SDK)/include_lib/utils \
	-I$(SDK)/include_lib/utils/syscfg \
	-I$(SDK)/include_lib/utils/event \
	-I$(SDK)/include_lib/media \
	-I$(SDK)/include_lib/media/cpu/wl82 \
	-I$(SDK)/apps \
	-I$(SDK)/include_lib/system/os \
	-I$(SDK)/apps/common/usb \
	-I$(SDK)/apps/common/usb/device \
	-I$(SDK)/apps/common/usb/host \
	-I$(SDK)/apps/common/usb/include/host \
	-I$(SDK)/apps/common/usb/include \
	-I$(SDK)/include_lib/driver/device/usb \
	-I$(SDK)/include_lib/driver/device/usb/device \
	-I$(SDK)/include_lib/driver/device/usb/host \

# Paths below are relative to the SDK folder.
SDK_C := \
	apps/common/c++/cpp_run_init.c \
	apps/common/config/log_config/lib_driver_config.c \
	apps/common/config/log_config/lib_system_config.c \
	apps/common/config/log_config/lib_update_config.c \
	apps/common/config/user_cfg.c \
	apps/common/debug/debug.c \
	apps/common/debug/debug_user.c \
	apps/common/system/init.c \
	apps/common/system/system_reset_reason.c \
	apps/common/system/version.c \
	apps/common/update/update.c \
	apps/common/usb/usb_config.c \
	apps/common/usb/usb_epbuf_manager.c \
	cpu/wl82/debug.c \
	cpu/wl82/iic.c \
	cpu/wl82/key/adc_api.c \
	cpu/wl82/key/ctmu.c \
	cpu/wl82/key/irflt.c \
	cpu/wl82/key/plcnt.c \
	cpu/wl82/key/rdec.c \
	cpu/wl82/port_waked_up.c \
	cpu/wl82/setup.c \

SDK_S := \
	include_lib/btctrler/version.z.S \
	include_lib/btstack/version.z.S \
	include_lib/driver/version.z.S \
	include_lib/media/version.z.S \
	include_lib/net/version.z.S \
	include_lib/server/version.z.S \
	include_lib/system/version.z.S \
	include_lib/update/version.z.S \
	include_lib/utils/version.z.S \
	lib/net/version.z.S \
	lib/server/version.z.S \
	lib/utils/version.z.S \

SDK_CPP := \
	apps/common/c++/cxx_runtime.cpp \

# Our own sources: paths relative to fw/.
APP_C := \
	src/app_main.c \
	src/board.c \
	src/control.c \
	src/diag.c \
	src/display.c \
	src/perf.c \
	src/scan_hw.c \
	src/selftest.c \
	src/midi2_identity.c \
	src/usb/midi2_usb.c \
	src/usb/usb_core.c \

# The portable core, shared with the host tests: paths relative to src/core.
CORE_C := \
	ci_browser.c \
	diag_report.c \
	keyboard_map.c \
	load_report.c \
	note_guard.c \
	pad_lights.c \
	smk37_map.c \
	smk37_scan.c \
	ump_endpoint.c \
	ump_message.c \
	ump_queue.c \
	ump_sysex7.c \
	usb_midi1_events.c \
	usb_midi2_descriptors.c \
	value_scale.c \
	wheel_noise.c \

# Bluetooth Low Energy: the controller and stack libraries, their configuration sources, and our GATT server.
BLE_LIBS :=
ifeq ($(BLE), 1)
SDK_C += \
	apps/common/config/bt_profile_config.c \
	apps/common/config/log_config/lib_btctrler_config.c \
	apps/common/config/log_config/lib_btstack_config.c \
	apps/common/net/wifi_conf.c
APP_C += \
	src/ble/ble_midi_server.c
CORE_C += \
	ble_gatt.c \
	ble_jr.c \
	ble_midi.c \
	ble_peripheral.c
INCLUDES += \
	-I$(SDK)/apps/common \
	-I$(SDK)/apps/common/include \
	-I$(SDK)/apps/common/config/include \
	-I$(SDK)/apps/common/ble/include \
	-I$(SDK)/include_lib/btstack \
	-I$(SDK)/include_lib/net \
	-I$(SDK)/include_lib/net/lwip_2_2_0/lwip/src/include \
	-I$(SDK)/include_lib/net/lwip_2_2_0/lwip/src/include/lwip \
	-I$(SDK)/include_lib/net/lwip_2_2_0/lwip/port \
	-I$(SDK)/include_lib/net/lwip_2_2_0/lwip/app
BLE_LIBS := \
	wl_rf_common.a \
	btctrler.a \
	btstack.a \
	crypto_toolbox_Osize.a \
	lib_ccm_aes.a
endif

OBJS := \
	$(SDK_C:%=$(SDK_OBJ)/%.o) \
	$(SDK_S:%=$(SDK_OBJ)/%.o) \
	$(SDK_CPP:%=$(SDK_OBJ)/%.o) \
	$(APP_C:%=$(OBJ)/app/%.o) \
	$(CORE_C:%=$(OBJ)/core/%.o) \

DEP_FILES := $(OBJS:%.o=%.d)

LFLAGS := \
	--plugin-opt=-pi32v2-always-use-itblock=false \
	--plugin-opt=-enable-ipra=true \
	--plugin-opt=-pi32v2-merge-max-offset=4096 \
	--plugin-opt=-pi32v2-enable-simd=true \
	--plugin-opt=mcpu=r3 \
	--plugin-opt=-global-merge-on-const \
	--plugin-opt=-inline-threshold=5 \
	--plugin-opt=-inline-max-allocated-size=32 \
	--plugin-opt=-inline-normal-into-special-section=true \
	--plugin-opt=-dont-used-symbol-list=malloc,free,sprintf,printf,puts,putchar \
	--plugin-opt=save-temps \
	--plugin-opt=-pi32v2-enable-rep-memop \
	--plugin-opt=-emulated-tls \
	--sort-common \
	--plugin-opt=-used-symbol-file=$(BUILD)/sdk_used_list.used \
	--plugin-opt=-enable-movable-region=true \
	--plugin-opt=-movable-region-section-prefix=.movable.slot. \
	--plugin-opt=-movable-region-stub-section-prefix=.movable.stub. \
	--plugin-opt=-movable-region-prefix=.movable.region. \
	--plugin-opt=-movable-region-stub-prefix=__movable_stub_ \
	--plugin-opt=-movable-region-stub-swi-number=-2 \
	--plugin-opt=-movable-region-map-file-list=$(SDK)/apps/common/movable/funcname.txt \
	--plugin-opt=-movable-region-section-map-file-list=$(BUILD)/section.txt \
	--plugin-opt=-movable-region-exclude-func-file-list=$(SDK)/apps/common/movable/exclude.txt \
	--plugin-opt=-pi32v2-large-program=true \
	--start-group \
	$(SDK)/include_lib/newlib/pi32v2-lib/libm.a \
	$(SDK)/include_lib/newlib/pi32v2-lib/libc.a \
	$(SDK)/include_lib/newlib/pi32v2-lib/libcompiler_rt.a \
	--start-group  \
	$(SDK)/cpu/wl82/liba/cpu.a \
	$(SDK)/cpu/wl82/liba/event.a \
	$(SDK)/cpu/wl82/liba/system.a \
	$(SDK)/cpu/wl82/liba/cfg_tool.a \
	$(SDK)/cpu/wl82/liba/fs.a \
	$(SDK)/cpu/wl82/liba/common_lib.a \
	$(SDK)/cpu/wl82/liba/update.a \
	$(BLE_LIBS:%=$(SDK)/cpu/wl82/liba/%) \
	--end-group \
	$(SDK)/include_lib/c++/libstdc++/libemutls.a \
	$(SDK)/include_lib/c++/libstdc++/libc++.a \
	$(SDK)/include_lib/c++/libstdc++/libc++abi.a \
	-T$(BUILD)/sdk.ld \
	-M=$(BUILD)/sdk.map \
	--end-group  \
	--plugin-opt=mcpu=r3 \
	--plugin-opt=-mattr=+fprev1 \

VERBOSE ?= 0
ifeq ($(VERBOSE), 1)
QUIET :=
else
QUIET := @
endif

.PHONY: all clean
.SUFFIXES:

all: $(OUT_ELF)

clean:
	$(QUIET) $(RM) $(BUILD)

# Generated linker inputs. These are the SDK's own preprocessor steps, written under fw/build.
$(BUILD)/sdk_used_list.used: $(SDK)/cpu/wl82/sdk_used_list.c include/app_config.h
	$(info +GEN $@)
	$(QUIET) $(MKDIR) $(@D)
	$(QUIET) $(CC) $(CFLAGS_SDK) $(DEFINES) $(INCLUDES) -D__LD__ -E -P $< -o $@

$(BUILD)/section.txt: $(SDK)/apps/common/movable/section.c include/app_config.h
	$(info +GEN $@)
	$(QUIET) $(MKDIR) $(@D)
	$(QUIET) $(CC) $(CFLAGS_SDK) $(DEFINES) $(INCLUDES) -D__LD__ -E -P $< -o $@

$(BUILD)/sdk.ld: $(SDK)/cpu/wl82/sdk_ld.c include/app_config.h
	$(info +GEN $@)
	$(QUIET) $(MKDIR) $(@D)
	$(QUIET) $(CC) $(CFLAGS_SDK) $(DEFINES) $(INCLUDES) -D__LD__ -E -P $< -o $@

$(OUT_ELF): $(OBJS) $(BUILD)/sdk.ld $(BUILD)/sdk_used_list.used $(BUILD)/section.txt
	$(info +LINK $@)
	$(file >$(OBJ_FILE), $(OBJS))
	$(QUIET) $(LD) -o $(OUT_ELF) @$(OBJ_FILE) $(LFLAGS)

$(SDK_OBJ)/%.c.o: $(SDK)/%.c
	$(info +CC $<)
	$(QUIET) $(MKDIR) $(@D)
	$(QUIET) $(CC) $(CFLAGS_SDK) $(DEFINES) $(INCLUDES) -MMD -MF $(@:.o=.d) -c $< -o $@

$(SDK_OBJ)/%.S.o: $(SDK)/%.S
	$(info +AS $<)
	$(QUIET) $(MKDIR) $(@D)
	$(QUIET) $(CC) $(CFLAGS_SDK) $(DEFINES) $(INCLUDES) -MMD -MF $(@:.o=.d) -c $< -o $@

$(SDK_OBJ)/%.cpp.o: $(SDK)/%.cpp
	$(info +CXX $<)
	$(QUIET) $(MKDIR) $(@D)
	$(QUIET) $(CXX) $(CXXFLAGS) $(CFLAGS_SDK) $(DEFINES) $(INCLUDES) -MMD -MF $(@:.o=.d) -c $< -o $@

$(OBJ)/app/%.c.o: %.c
	$(info +CC $<)
	$(QUIET) $(MKDIR) $(@D)
	$(QUIET) $(CC) $(CFLAGS_APP) $(DEFINES) $(INCLUDES) -MMD -MF $(@:.o=.d) -c $< -o $@

$(OBJ)/core/%.c.o: $(CORE)/%.c
	$(info +CC $<)
	$(QUIET) $(MKDIR) $(@D)
	$(QUIET) $(CC) $(CFLAGS_APP) $(DEFINES) $(INCLUDES) -MMD -MF $(@:.o=.d) -c $< -o $@

-include $(DEP_FILES)
