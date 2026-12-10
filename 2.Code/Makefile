# SPDX-License-Identifier: GPL-2.0
#
# 在本目录执行 make / make app，生成 audio_terminal_device。
# make check-env 检查工具链、sysroot 及依赖；make clean 清理本应用产物。
# 这里只编译用户态应用，不调用内核模块构建规则。

SDK_DIR ?= /home/sk/rk3506_linux6.1_sdk20241216/rk3506_linux6.1_sdk
TOOLCHAIN_DIR ?= /home/sk/arm-buildroot-linux-gnueabihf_sdk-buildroot
CROSS_COMPILE ?= $(TOOLCHAIN_DIR)/bin/arm-buildroot-linux-gnueabihf-
APP_CC ?= $(CROSS_COMPILE)gcc

# 编译器来自 TOOLCHAIN_DIR；FFmpeg、ALSA、LVGL 等依赖来自 SDK 的 Buildroot sysroot。
# 参考 alsa_max98357out/Makefile；多个输出目录时优先选择已安装 FFmpeg 头文件的一份。
# 可手动指定：make SYSROOT=/path/to/sdk/buildroot/output/<config>/host/<target>/sysroot
SDK_SYSROOT_CANDIDATES := $(sort $(wildcard $(SDK_DIR)/buildroot/output/*/host/*/sysroot))
FFMPEG_SYSROOTS := $(foreach root,$(SDK_SYSROOT_CANDIDATES),\
	$(if $(wildcard $(root)/usr/include/libavformat/avformat.h),$(root)))
SYSROOT ?= $(firstword $(FFMPEG_SYSROOTS) $(SDK_SYSROOT_CANDIDATES))

APP ?= audio_terminal_device
BUILD_DIR ?= .build
LVGL_DEMO_DIR ?= $(SDK_DIR)/app/lvgl_demo
LV_PORT_DIR := $(LVGL_DEMO_DIR)/lvgl8

# 与 SDK 的 rockchip_rk3506_defconfig / app/lvgl_demo/CMakeLists.txt 对齐。
# 如板端使用 DRM 后端，执行 make LV_BACKEND=drm。
LV_BACKEND ?= rkadk
ifeq ($(LV_BACKEND),rkadk)
BACKEND_CPPFLAGS := -DUSE_RKADK=1 -DUSE_DRM=0 -DUSE_SDL_GPU=0
BACKEND_LIBS := -lrkadk -lrockit -lrga -ldrm
else ifeq ($(LV_BACKEND),drm)
BACKEND_CPPFLAGS := -DUSE_RKADK=0 -DUSE_DRM=1 -DUSE_SDL_GPU=0
BACKEND_LIBS := -ldrm
else
$(error LV_BACKEND 仅支持 rkadk 或 drm)
endif

APP_SRCS := main.c \
	Screen/MainScreen.c \
	Screen/EQ_Setup.c \
	Screen/LR4_Setup.c \
	Audio/Alsa_Player/Alsa_Player.c \
	Audio/Alsa_Player/Alsa_Error_Handle.c \
	Audio/USB/Usb_PCM.c
PORT_SRCS := lv_port_disp.c lv_port_indev.c evdev.c key.c

# evdev.c 包含 main.h，只需要 lv_demo 的公共声明，不编译 demo 的 main.c。
APP_CPPFLAGS := -I. \
	-I"$(LV_PORT_DIR)" \
	-I"$(LVGL_DEMO_DIR)/lv_demo" \
	-I"$(LVGL_DEMO_DIR)/common" \
	-I"$(LVGL_DEMO_DIR)/sys" \
	-I"$(SYSROOT)/usr/include" \
	-I"$(SYSROOT)/usr/include/lvgl" \
	-I"$(SYSROOT)/usr/include/lvgl/lv_drivers" \
	-I"$(SYSROOT)/usr/include/libdrm" \
	-I"$(SYSROOT)/usr/include/rkadk" \
	-I"$(SYSROOT)/usr/include/rockchip" \
	-I"$(SYSROOT)/usr/include/rga" \
	-DUSE_RK3506=1 -DUSE_EVDEV=1 -DUSE_SENSOR=0 $(BACKEND_CPPFLAGS)

# 不覆盖 LV_COLOR_DEPTH / LV_TICK_CUSTOM，使用 sysroot 中与 liblvgl 一致的 lv_conf.h。
APP_CFLAGS := --sysroot="$(SYSROOT)" -std=gnu11 -Wall -Wextra -O2 -g -pthread
APP_LDFLAGS := --sysroot="$(SYSROOT)" -pthread \
	-L"$(SYSROOT)/usr/lib" -L"$(SYSROOT)/lib" \
	-Wl,-rpath-link,"$(SYSROOT)/usr/lib" -Wl,-rpath-link,"$(SYSROOT)/lib"
APP_LDLIBS := -Wl,--start-group \
	-llv_drivers -llvgl -lfreetype -levdev \
	-lavformat -lavcodec -lswresample -lavutil -lasound \
	$(BACKEND_LIBS) -lm -ldl -Wl,--end-group

# 使用相对路径存放对象，兼容当前项目目录名中的空格；不同显示后端分开存放。
OBJ_DIR := $(BUILD_DIR)/$(LV_BACKEND)
OBJS := $(addprefix $(OBJ_DIR)/,$(APP_SRCS:.c=.o)) \
	$(addprefix $(OBJ_DIR)/sdk/lvgl8/,$(PORT_SRCS:.c=.o)) \
	$(OBJ_DIR)/sdk/common/kalman_filter.o
DEPS := $(OBJS:.o=.d)
CONFIG_STAMP := $(BUILD_DIR)/.config
shell_quote = '$(subst ','"'"',$(1))'
REQUIRED_HEADERS := alsa/asoundlib.h \
	libavformat/avformat.h libavcodec/avcodec.h \
	libavutil/channel_layout.h libswresample/swresample.h \
	lvgl/lvgl.h lvgl/lv_conf.h \
	lvgl/lv_drivers/display/drm.h lvgl/lv_drivers/rkadk/rkadk.h \
	lvgl/lv_drivers/sdl/sdl_gpu.h libevdev-1.0/libevdev/libevdev.h
REQUIRED_LIBS := $(patsubst -l%,%,$(filter -l%,$(APP_LDLIBS)))

.DEFAULT_GOAL := all
.PHONY: all app check-env clean FORCE

all: app

app: $(APP)

$(APP): $(OBJS) Makefile $(CONFIG_STAMP) | check-env
	"$(APP_CC)" $(OBJS) $(LDFLAGS) $(APP_LDFLAGS) -o "$@" $(APP_LDLIBS) $(LDLIBS)

$(OBJ_DIR)/%.o: %.c Makefile $(CONFIG_STAMP) | check-env
	@mkdir -p "$(@D)"
	"$(APP_CC)" $(CPPFLAGS) $(APP_CPPFLAGS) $(CFLAGS) $(APP_CFLAGS) -MMD -MP -c "$<" -o "$@"

$(OBJ_DIR)/sdk/lvgl8/%.o: $(LV_PORT_DIR)/%.c Makefile $(CONFIG_STAMP) | check-env
	@mkdir -p "$(@D)"
	"$(APP_CC)" $(CPPFLAGS) $(APP_CPPFLAGS) $(CFLAGS) $(APP_CFLAGS) -MMD -MP -c "$<" -o "$@"

$(OBJ_DIR)/sdk/common/kalman_filter.o: $(LVGL_DEMO_DIR)/common/kalman_filter.c Makefile $(CONFIG_STAMP) | check-env
	@mkdir -p "$(@D)"
	"$(APP_CC)" $(CPPFLAGS) $(APP_CPPFLAGS) $(CFLAGS) $(APP_CFLAGS) -MMD -MP -c "$<" -o "$@"

# 工具链、sysroot、后端或编译选项改变时自动重编；配置不变时保留时间戳。
$(CONFIG_STAMP): FORCE | check-env
	@mkdir -p "$(@D)"
	@printf '%s\n' $(call shell_quote,$(APP_CC)) $(call shell_quote,$(SYSROOT)) \
		$(call shell_quote,$(APP_CPPFLAGS) $(CPPFLAGS)) $(call shell_quote,$(APP_CFLAGS) $(CFLAGS)) \
		$(call shell_quote,$(APP_LDFLAGS) $(LDFLAGS) $(APP_LDLIBS) $(LDLIBS)) > "$@.tmp"
	@if ! cmp -s "$@.tmp" "$@"; then mv -f "$@.tmp" "$@"; fi
	@$(RM) "$@.tmp"

FORCE:

check-env:
	@printf '%s\n' "SDK_DIR: $(SDK_DIR)" "TOOLCHAIN_DIR: $(TOOLCHAIN_DIR)" "APP_CC: $(APP_CC)" "SYSROOT: $(SYSROOT)" "LV_BACKEND: $(LV_BACKEND)"
	@command -v "$(APP_CC)" >/dev/null 2>&1 || { echo "找不到应用交叉编译器，请检查 TOOLCHAIN_DIR / CROSS_COMPILE / APP_CC"; exit 1; }
	@test -n "$(SYSROOT)" && test -d "$(SYSROOT)" || { \
		echo "找不到 SDK Buildroot sysroot: $(SDK_DIR)/buildroot/output/*/host/*/sysroot"; \
		echo "请确认 SDK 中已编译依赖，或指定 make SYSROOT=/实际的SDK依赖sysroot"; exit 1; \
	}
	@for source in $(PORT_SRCS); do \
		test -f "$(LV_PORT_DIR)/$$source" || { echo "缺少 LVGL8 移植源码: $(LV_PORT_DIR)/$$source（检查 SDK_DIR / LVGL_DEMO_DIR）"; exit 1; }; \
	done
	@test -f "$(LVGL_DEMO_DIR)/common/kalman_filter.c" && test -f "$(LVGL_DEMO_DIR)/lv_demo/main.h" || { echo "缺少 lvgl_demo 的 common/kalman_filter.c 或 lv_demo/main.h"; exit 1; }
	@for header in $(REQUIRED_HEADERS); do \
		test -f "$(SYSROOT)/usr/include/$$header" || { echo "缺少头文件: $(SYSROOT)/usr/include/$$header"; exit 1; }; \
	done
	@for lib in $(REQUIRED_LIBS); do \
		found=; \
		for dir in "$(SYSROOT)/usr/lib" "$(SYSROOT)/lib"; do \
			if test -f "$$dir/lib$$lib.so" || test -f "$$dir/lib$$lib.a"; then found=yes; break; fi; \
		done; \
		test -n "$$found" || { echo "缺少链接库: lib$$lib.so / lib$$lib.a（检查 SDK Buildroot sysroot 是否包含开发文件）"; exit 1; }; \
	done

clean:
	$(RM) $(OBJS) $(DEPS) "$(CONFIG_STAMP)" "$(CONFIG_STAMP).tmp" "$(APP)"

-include $(DEPS)
