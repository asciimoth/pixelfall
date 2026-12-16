.DEFAULT_GOAL := build
.DELETE_ON_ERROR:

CFLAGS ?= -O2 -g
WARNINGS := -std=c17 -Wall -Wextra -Wpedantic -Werror
CPPFLAGS += -Isrc
CORE := $(filter-out src/main.c,$(wildcard src/*.c))
HEADERS := $(wildcard src/*.h tests/*.h)
TESTS := $(patsubst tests/%.c,build/test-%,$(wildcard tests/*.c))
SOURCES := $(wildcard src/*.c tests/*.c shaders/*.vert shaders/*.frag shaders/*.comp shaders/*.glsl) $(HEADERS)
NIX_SOURCES := flake.nix $(wildcard nix/*.nix)

.PHONY: help build run test test-unit test-window test-probe probe bench
.PHONY: check fmt fmt-check lint typos hooks commit clean

help: ## List available commands
	@grep -hE '^[[:alnum:]_-]+:[^#]*## ' $(MAKEFILE_LIST) | \
		awk -F ':[^#]*## ' '{ printf "  make %-13s %s\n", $$1, $$2 }'

build: build/pixelfall ## Build the C17 viewer

run: build/pixelfall ## Open the Vulkan window (Esc to quit)
	./$<

build/:
	mkdir -p $@

build/pixelfall: src/main.c $(CORE) $(HEADERS) Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $$(pkg-config --cflags sdl3 vulkan) \
		$(filter %.c,$^) $(LDFLAGS) $$(pkg-config --libs sdl3 vulkan) $(LDLIBS) -o $@

build/test-%: tests/%.c $(CORE) $(HEADERS) Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(filter %.c,$^) $(LDFLAGS) $(LDLIBS) -o $@

build/probe: docs/pixelfall-probe.c Makefile | build/
	$(CC) $(CPPFLAGS) $(CFLAGS) -O3 $(WARNINGS) $< $(LDFLAGS) -lzstd $(LDLIBS) -o $@

probe: build/probe ## Run the replication experiment from the architecture notes
	./$<

bench: build/probe ## Measure one and five rooms in the CPU probe
	./$< --cpu

test-unit: $(TESTS) ## Run C unit tests without a display
	@set -e; for test in $(TESTS); do ./$$test; done

test-window: build/pixelfall ## Test Vulkan presentation and shutdown under Xvfb
	timeout 30s xvfb-run -a -s "-screen 0 1280x800x24" bash tests/window.sh ./$<

test-probe: build/probe ## Compare all three replay digests with the documented values
	./$< > build/probe.log
	grep '^final digest ' build/probe.log | diff -u tests/probe.expected -

test: test-unit test-window test-probe ## Run all tests

fmt: ## Format C, shaders, Nix and the README
	clang-format -i $(SOURCES)
	nixfmt $(NIX_SOURCES)
	mdformat --wrap 80 README.md

fmt-check: ## Verify formatting without rewriting files
	clang-format --dry-run --Werror $(SOURCES)
	nixfmt --check $(NIX_SOURCES)
	mdformat --check --wrap 80 README.md

lint: ## Analyze C, shell, Nix and the README
	cppcheck --std=c17 --enable=warning,performance,portability --error-exitcode=1 -Isrc src tests
	shellcheck tests/*.sh
	deadnix --fail $(NIX_SOURCES)
	statix check .
	markdownlint README.md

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
