# V3s 时钟主程序 v1.5 -- LVGL 8.3, ARM 静态版 (模块化: src/*.c)
#   make                    # cross build, needs arm-linux-gnueabihf-gcc
#                             (or CROSS_COMPILE=arm-none-linux-gnueabihf- with
#                              Arm GNU Toolchain 13.3.rel1 on PATH, see build.sh)
#   make HOST=1             # host build (x86_64 gcc), syntax / link check only
CROSS_COMPILE ?= arm-linux-gnueabihf-
ifeq ($(HOST),1)
CC := gcc
else
CC := $(CROSS_COMPILE)gcc
endif

CFLAGS ?= -O2 -Wall -I. -Isrc -Ilvgl -Ilv_drivers
LDFLAGS ?= -static -ldl -lpthread -lm

# v2.7: AI 对话 (SiliconFlow via libcurl, src/chat.c + src/ui_chat.c).
# ARM: 8.3-built static stack in $(CHAT_PREFIX) -- NEVER the 13.3 libs in
# ~/workspace/build/v3s_curl (libcares.a there references __isoc23_*,
# un-linkable by gcc 8.3, and the 13.3 glibc would reintroduce clone3).
# HOST: system libcurl.so.4 + the same curl headers (no libcurl-dev).
CHAT_PREFIX ?= $(HOME)/workspace/build/v2_7_curl
ifeq ($(HOST),1)
CHAT_CFLAGS := -I$(HOME)/workspace/build/v3s_curl/src/curl-8.11.1/include
CHAT_LIBS := /usr/lib/x86_64-linux-gnu/libcurl.so.4
else
CHAT_CFLAGS := -DCURL_STATICLIB -I$(CHAT_PREFIX)/include
CHAT_LIBS := $(CHAT_PREFIX)/lib/libcurl.a $(CHAT_PREFIX)/lib/libssl.a $(CHAT_PREFIX)/lib/libcrypto.a $(CHAT_PREFIX)/lib/libcares.a
endif
# v2.11.1: weather gunzip (src/weather.c, wx_http_get). zlib 1.3.1
# static in $(ZLIB_PREFIX), built with the 8.3 toolchain (see
# ~/workspace/build/v2_11_1_zlib_build.sh). ARM links the prefix
# libz.a; HOST uses the system zlib (-lz, /usr/include/zlib.h).
ZLIB_PREFIX ?= $(HOME)/workspace/build/v2_11_1_zlib
ifeq ($(HOST),1)
ZLIB_CFLAGS :=
ZLIB_LIBS := -lz
else
ZLIB_CFLAGS := -I$(ZLIB_PREFIX)/include
ZLIB_LIBS := $(ZLIB_PREFIX)/lib/libz.a
endif
CFLAGS += $(CHAT_CFLAGS) $(ZLIB_CFLAGS)

LVGL_SRCS := $(shell find lvgl/src -name "*.c")
DRV_SRCS  := lv_drivers/display/fbdev.c lv_drivers/indev/evdev.c
SRCS := $(wildcard src/*.c) $(LVGL_SRCS) $(DRV_SRCS) lv_font_gb2312_16.c lv_font_gb2312_28.c
OBJS := $(SRCS:.c=.o)
TARGET := v3s_clock_ui

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(CHAT_LIBS) $(ZLIB_LIBS) $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all clean
