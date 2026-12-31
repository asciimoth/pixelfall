# Build a native x86-64 Windows console application. Keep its objects and
# dependencies separate so a Linux checkout can build both targets.
WIN_PACKAGES := sdl3 libenet libzstd $(GAME_PACKAGES) zlib
WIN_CC ?= clang
WIN_FLAGS = -O2 -fno-fast-math -ffp-contract=off -D_WIN32_WINNT=0x0a00 -DWIN32_LEAN_AND_MEAN -DNOMINMAX
WIN_DEPS := build/win-deps
WIN_OBJ := build/win-obj
WIN_SOURCES := $(APP) $(CORE) src/encode.c
WIN_OBJECTS := $(patsubst src/%.c,$(WIN_OBJ)/%.o,$(WIN_SOURCES))

# MSYS2's SDL metadata adds -mwindows. Keep the terminal for list, lookup and logs.
ifneq ($(filter CLANG64 windows test-windows,$(MSYSTEM) $(MAKECMDGOALS)),)
WIN_INCLUDES := $(subst -I,-isystem ,$(shell pkg-config --cflags-only-I $(WIN_PACKAGES)))
WIN_LIBS := $(filter-out -mwindows,$(shell pkg-config --libs $(WIN_PACKAGES)))
endif
WIN_CPPFLAGS = -Isrc -I$(WIN_DEPS)/box2d/include $(WIN_INCLUDES)
WIN_LIBS += -lwinpthread -lws2_32 -lbcrypt -lntdll -liphlpapi
WIN_LINK = $(WIN_LDFLAGS) -Wl,--stack,8388608

$(WIN_DEPS)/ready: windows/deps.sh box2d-friction.patch
	bash windows/deps.sh
	touch $@

$(WIN_OBJ)/:
	mkdir -p $@

$(WIN_OBJ)/external.a: $(WIN_DEPS)/ready windows/build.mk | $(WIN_OBJ)/
	mkdir -p $(WIN_OBJ)/external
	cd $(WIN_OBJ)/external && $(WIN_CC) $(WIN_FLAGS) -DNDEBUG -DBOX2D_DISABLE_SIMD \
		-I../../win-deps/box2d/include $(WIN_INCLUDES) -Wno-macro-redefined -c \
		../../win-deps/box2d/src/*.c ../../win-deps/luautf8/lutf8lib.c ../../win-deps/lpeg/*.c
	$(AR) rcs $@ $(WIN_OBJ)/external/*.o

$(WIN_OBJ)/%.o: src/%.c $(HEADERS) $(WIN_DEPS)/ready Makefile windows/build.mk | $(WIN_OBJ)/
	$(WIN_CC) $(WIN_FLAGS) $(WARNINGS) $(WIN_CPPFLAGS) -c $< -o $@

$(WIN_OBJ)/launcher.o $(WIN_OBJ)/main.o: $(LAUNCHER_ASSETS)
$(WIN_OBJ)/game_menu.o: build/embedded/menu.lua.inc

$(WIN_OBJ)/pixelfall.exe: $(WIN_OBJECTS) $(WIN_OBJ)/external.a
	$(WIN_CC) $(WIN_LINK) $^ $(WIN_LIBS) -o $@

.PHONY: windows test-windows wine
windows: build/windows/pixelfall.exe ## Package the 64-bit Windows viewer, libraries and demos

wine: export WINEPREFIX ?= $(CURDIR)/build/wine-prefix
wine: | build/ ## Cross-compile and run the Windows package under Wine (ARGS for CLI arguments)
	nix run .#wine -- $(ARGS)

build/windows/pixelfall.exe: $(WIN_OBJ)/pixelfall.exe windows/package.sh windows/ENet.txt $(wildcard demos/*/* demos/*/*/*)
	bash windows/package.sh

WIN_TESTS := game_files discovery workers menu replay ui/text net/recovery
WIN_TEST_BINS := $(addprefix $(WIN_OBJ)/test-,$(addsuffix .exe,$(WIN_TESTS)))
$(WIN_OBJ)/test-%.o: tests/%.c $(HEADERS) $(WIN_DEPS)/ready windows/build.mk | $(WIN_OBJ)/
	mkdir -p $(@D)
	$(WIN_CC) $(WIN_FLAGS) $(WARNINGS) $(WIN_CPPFLAGS) -c $< -o $@

$(WIN_TEST_BINS): $(WIN_OBJ)/test-%.exe: $(WIN_OBJ)/test-%.o $(filter-out $(WIN_OBJ)/main.o,$(WIN_OBJECTS)) $(WIN_OBJ)/external.a
	$(WIN_CC) $(WIN_LINK) $^ $(WIN_LIBS) -o $@

test-windows: windows $(WIN_TEST_BINS) ## Run Windows unit, demo, replay and loopback tests
	bash tests/windows.sh $(WIN_TEST_BINS)
