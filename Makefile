.DEFAULT_GOAL := build
.DELETE_ON_ERROR:

DEMO ?= default
GAME ?= $(DEMO)
ifeq ($(MSYSTEM),CLANG64)
VIEWER := build/windows/pixelfall.exe
else
VIEWER := build/pixelfall
ifneq ($(lastword $(subst ;, ,$(PIXELFALL_PATH))),$(CURDIR)/demos)
override export PIXELFALL_PATH := $(if $(PIXELFALL_PATH),$(PIXELFALL_PATH);)$(CURDIR)/demos
endif
endif
CFLAGS ?= -O2 -g
# Each executable uses a different subset of the shared simulation modules.
CFLAGS += -ffunction-sections -fdata-sections
LDFLAGS += -Wl,--gc-sections
WARNINGS := -std=c17 -Wall -Wextra -Wpedantic -Werror
CPPFLAGS += -Isrc
RIGID_FLAGS = -pthread -fno-fast-math -ffp-contract=off $(shell pkg-config --cflags box2d)
RIGID_LIBS = $(shell pkg-config --libs box2d) -lm
CORE := src/lobby.c src/forecast.c src/workers.c src/binary.c src/replica.c src/messages.c src/seed.c src/log.c src/frontier.c src/stream.c src/regions.c src/art.c src/skin.c src/texture.c src/rigid.c src/particle.c src/frame.c src/map.c src/map_loader.c src/terrain.c src/sim.c src/player.c src/session.c src/checkpoint.c
GAME_SOURCES := src/game_files.c src/game_menu.c src/game_material.c src/game_canvas.c src/game_canvas_fx.c src/console.c src/game_font.c src/game_text.c src/game_damage.c src/game_local.c src/game_input.c src/game_messages.c src/game_play.c src/game_queries.c src/timers.c src/game.c src/game_assets.c src/game_chunk.c src/game_data.c src/game_map.c src/game_helpers.c src/game_image.c
GAME_OBJECTS := $(patsubst src/%.c,build/coverage/%.o,$(GAME_SOURCES))
APP := src/discovery.c src/launcher.c src/catalogue.c src/view_image.c $(GAME_SOURCES) src/minimap.c src/main.c src/view_console.c src/view_debug.c src/view.c src/view_text.c src/motion.c src/net_enet.c
LAUNCHER_ASSETS := $(addprefix build/embedded/launcher/,$(addsuffix .inc,dusk.png pixelfall.png stone.png Jersey10-Regular.ttf OFL.txt))
HEADERS := $(wildcard src/*.h tests/*.h)
TESTS := $(patsubst tests/%.c,build/test-%,$(wildcard tests/*.c))
# The region, solver, simulation and travel suites run extended scenarios.
FAST_TESTS := $(filter-out $(addprefix build/test-,regions rigid sim travel),$(TESTS))
SOURCES := $(wildcard src/*.c tests/*.c tests/ui/*.c tests/net/*.c tests/net/*.h experiments/*.c) $(HEADERS)
NIX_SOURCES := flake.nix windows/cross.nix
MARKDOWN := README.md LUA.md

.PHONY: bench-replication-stress bench-replication bench-falling-props bench-queries bench-map bench-codec bench-topics bench-timers bench-assets bench-stream bench-regions test-regions test-replay test-network help build run test test-unit test-window test-probe probe bench bench-room bench-textures bench-canvas
.PHONY: bench-scenes bench-floodworks bench-sawmill-fire bench-survey-expedition
.PHONY: bench-quarry-blasts bench-freight-yard bench-castle-siege bench-foundry
.PHONY: bench-salvage-docks bench-timber-slide bench-storm-response
.PHONY: fuzz-codec list lookup test-fast test-catalogue test-demos check fmt fmt-check lint typos hooks commit clean coverage package

help: ## List available commands
	@grep -hE '^[[:alnum:]_-]+:[^#]*## ' $(MAKEFILE_LIST) | \
		awk -F ':[^#]*## ' '{ printf "  make %-13s %s\n", $$1, $$2 }'

build: $(VIEWER) ## Build the C17 viewer

package: ## Build portable Linux and Windows archives and test Linux in Docker
	bash scripts/package.sh

list: $(VIEWER) ## List available games
	@./$< list

lookup: $(VIEWER) ## Print the directory for GAME=name (default: default)
	@./$< lookup "$(GAME)"

run: $(VIEWER) ## Run GAME=name or a path with --debug (defaults to DEMO=default)
	./$< run "$(GAME)" --debug $(ARGS)

build/:
	mkdir -p $@

GAME_TESTS := game_files menu scenarios cut materials fire prop_def minimap canvas console codec demos game_damage game_local game_data messaging game_play map_loader seed barrel damage particle player travel session frontier beam gate regions vertical oil stream replay assets generator activity arrow bomb checkpoint game link map props regression rigid sim texture
LUA_TESTS := $(addprefix build/test-,$(GAME_TESTS))
LUA_COVER := $(addprefix build/coverage/test-,$(GAME_TESTS))
LUA_BENCHMARKS := build/textures build/room build/stream build/topics build/map build/codec build/scenes
LUA_TARGETS := build/pixelfall build/recovery build/replication-bench build/assets $(LUA_BENCHMARKS) $(LUA_TESTS) $(LUA_COVER)
LUA_MODULE_DIR ?= $(shell pkg-config --variable=libdir luajit)/lua/5.1
LUA_UTF8_LIB ?= $(LUA_MODULE_DIR)/lua-utf8.a
LUA_LPEG_LIB ?= $(LUA_MODULE_DIR)/lpeg.a
LUA_MODULES = $(LUA_UTF8_LIB) $(LUA_LPEG_LIB)
GAME_PACKAGES := luajit libpng yyjson pangocairo pangoft2 fontconfig
CORE_UNIT_OBJECTS := $(patsubst src/%.c,build/unit/%.o,$(CORE))
GAME_UNIT_OBJECTS := $(patsubst src/%.c,build/unit/%.o,$(GAME_SOURCES))
$(LUA_TARGETS) $(GAME_OBJECTS) $(GAME_UNIT_OBJECTS): private CPPFLAGS += $(shell pkg-config --cflags $(GAME_PACKAGES))
$(filter-out build/pixelfall,$(LUA_TARGETS)): LDLIBS += $(LUA_MODULES) $(shell pkg-config --libs $(GAME_PACKAGES))

build/embedded/%.inc: src/% Makefile | build/
	mkdir -p $(@D)
	od -An -v -tu1 $< | awk '{ for (i=1; i<=NF; i++) printf "%s,", $$i; print "" }' > $@

$(LUA_TARGETS) build/coverage/game_menu.o build/unit/game_menu.o: build/embedded/menu.lua.inc

VIEWER_PACKAGES := sdl3 box2d libenet libzstd $(GAME_PACKAGES) zlib
VIEWER_STATIC ?= 1
ifeq ($(VIEWER_STATIC),0)
VIEWER_LIBS = $(shell pkg-config --libs $(VIEWER_PACKAGES)) -lm
else
# Select archives explicitly. Keep the system libraries that support runtime loading shared.
VIEWER_SHARED_LIBS := -lc -lm -ldl -lpthread -lrt
VIEWER_LIBS = $(foreach flag,$(shell pkg-config --static --libs $(VIEWER_PACKAGES)),\
	$(if $(filter $(VIEWER_SHARED_LIBS),$(flag)),$(flag),$(patsubst -l%,-l:lib%.a,$(flag)))) \
	-l:libstdc++.a -static-libgcc
endif

.SECONDEXPANSION:
build/pixelfall: $(APP) $(CORE) $(HEADERS) $(LAUNCHER_ASSETS) $$(LUA_MODULES) Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(RIGID_FLAGS) $$(pkg-config --cflags sdl3 vulkan libenet zlib libzstd) \
		$(filter %.c,$^) $(LDFLAGS) -Wl,--as-needed,--exclude-libs,ALL $(LUA_MODULES) $(VIEWER_LIBS) \
		$(LDLIBS) -o $@

build/test-catalogue build/unit/catalogue.o build/coverage/test-catalogue build/coverage/catalogue.o: private CPPFLAGS += $(shell pkg-config --cflags yyjson glib-2.0)
build/test-catalogue build/coverage/test-catalogue: LDLIBS += $(shell pkg-config --libs yyjson glib-2.0)
build/test-catalogue: build/unit/catalogue.o
build/coverage/test-catalogue: build/coverage/catalogue.o
build/test-discovery: build/unit/discovery.o
build/coverage/test-discovery: build/coverage/discovery.o
build/test-timers: build/unit/timers.o
build/coverage/test-timers: build/coverage/timers.o
build/test-motion: build/unit/motion.o
build/test-minimap: build/unit/minimap.o
build/recovery build/replication-bench build/assets $(LUA_BENCHMARKS): $(GAME_SOURCES)
$(LUA_TESTS): $(GAME_UNIT_OBJECTS)
$(LUA_COVER): $(GAME_OBJECTS)

build/test-link build/coverage/test-link: tests/net/link.c tests/net/link.h

build/relay: tests/net/relay.c tests/net/link.c tests/net/link.h Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(filter %.c,$^) $(LDFLAGS) $(LDLIBS) -o $@

build/replication-bench: experiments/replication.c
build/assets: experiments/assets.c
build/pixelfall build/replication-bench build/assets build/recovery build/scenes build/stream: src/encode.c
build/recovery: tests/net/recovery.c

build/replication-bench build/assets build/recovery: src/net_enet.c $(CORE) $(HEADERS) Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(RIGID_FLAGS) $$(pkg-config --cflags libenet zlib libzstd) \
		$(filter %.c,$^) $(LDFLAGS) $$(pkg-config --libs libenet zlib libzstd) $(RIGID_LIBS) $(LDLIBS) -o $@

build/unit/:
	mkdir -p $@

build/unit/%.o: src/%.c $(HEADERS) Makefile | build/unit/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(RIGID_FLAGS) -c $< -o $@

$(TESTS): build/test-%: tests/%.c $(CORE_UNIT_OBJECTS) $(HEADERS) Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(RIGID_FLAGS) $(filter %.c %.o,$^) $(LDFLAGS) $(RIGID_LIBS) $(LDLIBS) -o $@

$(LUA_BENCHMARKS): build/%: experiments/%.c $(CORE) $(HEADERS) Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(RIGID_FLAGS) $(filter %.c,$^) $(LDFLAGS) -lzstd $(RIGID_LIBS) $(LDLIBS) -o $@

bench-codec: build/codec ## Measure Lua binary encoding, validation, decoding and delivery
	./$<

bench-topics: build/topics ## Measure Lua topic reads, writes and per-view delta encoding
	./$<

bench-timers: build/timers ## Compare timer scheduling costs without Lua
	./$<

build/timers: experiments/timers.c src/timers.c src/timers.h Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(filter %.c,$^) $(LDFLAGS) -o $@

bench-replication: build/replication-bench build/relay ## Compare direct and impaired co-op physics on loopback
	bash tests/replication.sh ./build/replication-bench ./build/relay

bench-replication-stress: build/replication-bench build/relay ## Exercise grabs and physics through burst loss and an outage
	bash tests/replication.sh ./build/replication-bench ./build/relay --stress

bench-stream: build/stream ## Compare per-client traffic near and far from a breaking beam
	./$<

bench-queries: build/pixelfall ## Measure Lua terrain and prop queries and input assignments
	./$< run ./experiments/queries --headless --ticks 2 --seed 42

bench-map: build/map ## Time cold terrain batches for the default and Depths demos
	./$<

bench-room: build/room ## Compare tile and full scans and measure full-map compression
	./$<

bench-scenes: build/scenes ## Run all scripted game scene benchmarks
	./$<

bench-falling-props: build/scenes ## Measure circular cuts and falling props in a generated cave
	./$< experiments/falling_props

bench-floodworks: build/scenes ## Measure staged reservoir releases through a harbor
	./$< experiments/floodworks

bench-sawmill-fire: build/scenes ## Measure fire, timber collapse and firefighting in connected mills
	./$< experiments/sawmill_fire

bench-survey-expedition: build/scenes ## Measure terrain streaming and peer views during a three-player expedition
	./$< experiments/survey_expedition

bench-quarry-blasts: build/scenes ## Measure simultaneous blasts, fracturing and debris in a terraced quarry
	./$< experiments/quarry_blasts

bench-freight-yard: build/scenes ## Measure hauling, brittle cargo and slippery contacts in a five-player yard
	./$< experiments/freight_yard

bench-castle-siege: build/scenes ## Measure volleys, damage, respawns and peer views in a five-player siege
	./$< experiments/castle_siege

bench-foundry: build/scenes ## Measure conduction, melting steel molds and quenching in a working foundry
	./$< experiments/foundry

bench-salvage-docks: build/scenes ## Measure submerged cargo, buoyancy and swimming in three working docks
	./$< experiments/salvage_docks

bench-timber-slide: build/scenes ## Measure scree flowing through rooted trees and colliding with cut timber
	./$< experiments/timber_slide

bench-storm-response: build/scenes ## Measure five busy outposts splitting, freezing and resuming
	./$< experiments/storm_response

bench-assets: build/assets ## Measure ENet texture delivery to four loopback viewers
	./$<

bench-canvas: build/pixelfall ## Time native Lua canvas operations on 256 × 256 textures
	./$< run ./experiments/canvas --headless --ticks 1

bench-textures: build/textures ## Measure drawing, prop storage and late joins
	./$<

build/probe: docs/pixelfall-probe.c Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) -O3 $(WARNINGS) $< $(LDFLAGS) -lzstd $(LDLIBS) -o $@

probe: build/probe ## Run the replication experiment from the architecture notes
	./$<

bench: build/probe ## Measure one and five rooms in the CPU probe
	./$< --cpu

FUZZ_SEED ?= 1
FUZZ_CASES ?= 50000

fuzz-codec: build/fuzz-codec ## Exercise randomized Lua binary round trips with ASan and UBSan
	./$< "$(FUZZ_SEED)" "$(FUZZ_CASES)"

build/fuzz-codec: tests/codec.c src/game_data.c src/binary.c src/messages.c src/frame.c src/replica.c $(HEADERS) Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -O1 -fno-omit-frame-pointer -fno-fast-math \
		-fsanitize=address,undefined -fno-sanitize-recover=all $$(pkg-config --cflags luajit yyjson) \
		$(filter %.c,$^) $(LDFLAGS) $$(pkg-config --libs luajit yyjson) -lm -o $@

test-unit: $(TESTS) ## Run C unit tests without a display
	@set -e; for test in $(TESTS); do ./$$test; done

test-fast: $(FAST_TESTS) test-catalogue test-demos ## Run quick headless functional tests
	@set -e; unset PIXELFALL_LONG_TEST; for test in $(FAST_TESTS); do echo "Running $$test"; ./$$test; done

test-catalogue: build/pixelfall ## Check game discovery and launching by name and path
	bash tests/catalogue.sh ./$<

test-demos: build/pixelfall ## Launch each demo from an isolated copy
	@set -e; dir=$$(mktemp -d build/demos.XXXXXX); trap 'rm -rf "$$dir"' EXIT; \
	for demo in demos/*/; do \
		echo "Testing $$demo"; \
		cp -R "$$demo" "$$dir/game"; \
		./$< run "./$$dir/game" --headless --ticks 10; \
		rm -r "$$dir/game"; \
	done

# Share instrumented objects so gcov combines counts from all test programs.
COVER_OBJECTS := $(patsubst src/%.c,build/coverage/%.o,$(CORE) src/motion.c src/minimap.c src/catalogue.c)
COVER_TESTS := $(patsubst build/%,build/coverage/%,$(TESTS))

build/coverage/:
	mkdir -p $@

$(COVER_OBJECTS) $(GAME_OBJECTS) build/coverage/discovery.o: build/coverage/%.o: src/%.c $(HEADERS) Makefile | build/coverage/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(RIGID_FLAGS) -O1 --coverage -fprofile-abs-path -c $< -o $@

$(COVER_TESTS): build/coverage/test-%: tests/%.c $(COVER_OBJECTS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(RIGID_FLAGS) $(filter %.c %.o,$^) $(LDFLAGS) -lgcov $(RIGID_LIBS) $(LDLIBS) -o $@

coverage: $(COVER_TESTS) ## Run CPU tests with GCC and report line and branch coverage
	rm -f build/coverage/*.gcda build/coverage/*.gcov
	@set -e; for test in $^; do ./$$test; done
	cd build/coverage && gcov -b -r -s "$(CURDIR)" $(notdir $(COVER_OBJECTS) $(GAME_OBJECTS))

test-replay: build/test-replay ## Verify 10,000 ticks twice at different draw rates
	PIXELFALL_LONG_TEST=1 ./$<

test-network: build/pixelfall build/relay build/test-replay build/recovery ## Test ENet loss recovery, simulated Wi-Fi and replay
	timeout 15s ./build/recovery
	timeout 40s bash tests/network.sh ./$< ./build/relay ./build/test-replay

bench-regions: build/pixelfall ## Compare five players together and apart, then run five ENet processes
	./$< run default --direct --seed 57017 --regions shared --headless --ticks 840
	./$< run default --direct --seed 57017 --regions split --headless --ticks 840
	timeout 45s bash tests/regions.sh ./$< split 840

test-regions: build/pixelfall ## Split and reunite five players over streaming ENet with a delayed cold load
	timeout 45s bash tests/regions.sh ./$< travel 1092

build/test-view_text: tests/ui/text.c src/view_text.c $(HEADERS) Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $$(pkg-config --cflags sdl3 luajit pangocairo) \
		$(filter %.c,$^) $(LDFLAGS) $$(pkg-config --libs sdl3 pangocairo) -o $@

test-window: build/pixelfall build/test-view_text ## Test Vulkan presentation and shutdown under Xvfb
	timeout 25s xvfb-run -a -s "-screen 0 1280x880x24" bash tests/launcher.sh ./$<
	./build/test-view_text
	timeout 30s xvfb-run -a -s "-screen 0 1400x900x24" bash tests/menu.sh ./$<
	timeout 80s xvfb-run -a -s "-screen 0 1280x880x24" bash tests/window.sh ./$<

test-probe: build/probe ## Compare all three replay digests with the documented values
	./$< > build/probe.log
	grep '^final digest ' build/probe.log | diff -u tests/probe.expected -

test: test-unit test-catalogue test-demos test-network test-regions test-window test-probe ## Run all tests

fmt: ## Format C, Nix, the README and the Lua API reference
	clang-format -i $(SOURCES)
	nixfmt $(NIX_SOURCES)
	mdformat --wrap 80 $(MARKDOWN)

fmt-check: ## Verify formatting without rewriting files
	clang-format --dry-run --Werror $(SOURCES)
	nixfmt --check $(NIX_SOURCES)
	mdformat --check --wrap 80 $(MARKDOWN)

lint: ## Analyze C, shell, Nix, the README and the Lua API reference
	cppcheck --std=c17 --enable=warning,performance,portability --error-exitcode=1 -Isrc src tests experiments
	shellcheck scripts/*.sh tests/*.sh windows/*.sh
	deadnix --fail $(NIX_SOURCES)
	statix check .
	markdownlint $(MARKDOWN)

typos: ## Check spelling across the repository
	typos

hooks: | build/ ## Run pre-commit and check the Commitizen example
	pre-commit run --all-files
	cz example > build/commit-example
	pre-commit run --all-files --hook-stage commit-msg --commit-msg-filename build/commit-example

check: fmt-check lint typos build test hooks ## Run all checks and tests

commit: ## Write a commit with Commitizen
	cz commit

clean: ## Remove generated binaries, logs and screenshots
	rm -rf build

include windows/build.mk
