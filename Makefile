APP_VERSION ?= $(shell git describe --tags --abbrev=0 2>/dev/null || echo v0.0.0-dev)
BUILD_NUM   ?= 0
GIT_SHA     ?= $(shell git rev-parse --short HEAD 2>/dev/null || echo local)

VERSION_FLAGS := -DMYLIB_VERSION=\"$(APP_VERSION)\" -DMYLIB_BUILD_NUM=$(BUILD_NUM) -DMYLIB_GIT_SHA=\"$(GIT_SHA)\"

CC       = arm-linux-gnueabi-gcc
CXX      = arm-linux-gnueabi-g++
CFLAGS   ?= -O2 -Wall
CXXFLAGS ?= -O2 -Wall -Wno-psabi -std=c++17
CFLAGS   += $(VERSION_FLAGS)
CXXFLAGS += $(VERSION_FLAGS)

SDK_SYSROOT ?= /tmp/pb-sdk/sdk/SDK-B288/usr/arm-obreey-linux-gnueabi/sysroot
SDK_LOCAL   ?= $(SDK_SYSROOT)/usr/local
PB_LIBS     ?= /tmp/pb-libs
STB_DIR     ?= /tmp/stb

INCLUDES := -Isrc -I$(SDK_LOCAL)/include -I$(STB_DIR)
LDFLAGS  := -L$(SDK_LOCAL)/lib -L$(PB_LIBS) -linkview -lsqlite3 -lpthread -ldl -lm \
            -Wl,--allow-shlib-undefined -Wl,-rpath,/ebrmain/lib

OBJS := db_fixer_online.o mylib_tracker.o app_updater.o

.PHONY: all clean

all: MyLib.app

db_fixer_online.o: src/db_fixer_online.c src/db_fixer_online.h src/config.h
	$(CC) $(CFLAGS) -c $< $(INCLUDES) -o $@

mylib_tracker.o: src/mylib_tracker.c src/config.h
	$(CC) $(CFLAGS) -c $< $(INCLUDES) -o $@

app_updater.o: src/app_updater.c src/app_updater.h src/config.h
	$(CC) $(CFLAGS) -c $< $(INCLUDES) -o $@

MyLib.app: src/bookshelf_stats.cpp $(OBJS) src/config.h src/app_updater.h src/inkview_api.h src/app_utils.h src/ui_primitives.h src/cover_loader.h src/synopsis.h src/text_layout.h src/autostart.h src/db_library.h src/view_stats.h src/view_detail.h src/view_update.h src/view_home.h
	$(CXX) $(CXXFLAGS) src/bookshelf_stats.cpp $(OBJS) -o $@ $(INCLUDES) $(LDFLAGS)

clean:
	rm -f $(OBJS) MyLib.app
