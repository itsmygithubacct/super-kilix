CC      ?= cc
KILIX_GAME_KIT_DIR ?= third_party/kilix-game-kit
# chip-sequencer is the deterministic chiptune synth (the audio *source*); it is a
# SECOND submodule, vendored as an object compiled into the binary (never a .a/.so),
# exactly like the kit's transport libs.  It stays a RELATIVE-path submodule
# (url = ../../chip-sequencer in .gitmodules) until it is published; local dev needs
# `git -c protocol.file.allow=always submodule update --init --recursive` to fetch it.
CHIP_SEQUENCER_DIR ?= third_party/chip-sequencer
include $(KILIX_GAME_KIT_DIR)/mk/game-kit.mk
override CPPFLAGS += -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L \
	-I$(CHIP_SEQUENCER_DIR)/include \
	$(KILIX_GAME_KIT_CPPFLAGS)
CFLAGS  ?= -O2 -Wall -Wextra -Wpedantic -std=c11
# Byte-reproducibility: forbid fused multiply-add so float results are identical
# across builds and machines (--selftest must reproduce exactly).
override CFLAGS += -ffp-contract=off
# Strict "warpath" warnings applied ONLY to the game's own six translation units
# (see build-plan §0.1). The vendored chip-sequencer object and the kilix-game-kit
# archive are third_party and are never edited, so they must NOT get these flags:
# a latent narrowing we cannot fix there must never be able to fail the build.
GAME_CFLAGS = -Wshadow -Wconversion
LDFLAGS ?=
LDLIBS  ?= $(KILIX_GAME_KIT_LDLIBS)
PREFIX  ?= /usr/local
DESTDIR ?=

SRC = src/main.c src/game.c src/data.c src/render.c src/term.c src/sound.c
OBJ = $(SRC:.c=.o)
# The vendored chip-sequencer core translation unit, built with the GAME's flags
# (which carry -ffp-contract=off) so its deterministic render path is byte-identical
# to the rest of the binary.  sound.c is the only game module that includes its header.
VENDOR_OBJ = src/vendor_chip_sequencer.o
BIN = super-kilix

# The included game-kit.mk defines the library archive rule first, which would
# otherwise capture the default goal; keep the game binary as the default.
.DEFAULT_GOAL := all

all: $(BIN)

src/art.o: src/art.S $(wildcard assets/*.ppm)
	$(CC) -c -o $@ $<

$(BIN): $(OBJ) src/art.o $(VENDOR_OBJ) $(KILIX_GAME_KIT_LIB)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) src/art.o $(VENDOR_OBJ) $(KILIX_GAME_KIT_LIB) $(LDLIBS)

# Game modules build with the strict warpath set ($(GAME_CFLAGS)); the explicit
# vendor-object rule below (base set only) takes precedence for VENDOR_OBJ.
src/%.o: src/%.c src/super_kilix.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GAME_CFLAGS) -MMD -MP -c -o $@ $<

# Explicit vendor-object rule (its source is under third_party/, so the src/%.o
# pattern above never matches it).  Base $(CFLAGS) only, NO $(GAME_CFLAGS):
# third_party is never edited, so its narrowings must not be able to fail the
# build.  Mirrors jpak's vendor-object shape.
$(VENDOR_OBJ): $(CHIP_SEQUENCER_DIR)/src/chip_sequencer.c \
               $(CHIP_SEQUENCER_DIR)/include/chip_sequencer.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

test: $(BIN) clean-room-selftest clean-room-check test-cli
	./$(BIN) --rules-test
	./$(BIN) --input-test
	./$(BIN) --sound-test
	./$(BIN) --selftest 1337 12000
	./$(BIN) --selftest 42 6000
	@a=$$(mktemp); b=$$(mktemp); \
	trap 'rm -f "$$a" "$$b"' EXIT HUP INT TERM; \
	./$(BIN) --selftest 1337 6000 >"$$a"; \
	./$(BIN) --selftest 1337 6000 >"$$b"; \
	cmp -s "$$a" "$$b" || { echo "selftest is not byte-deterministic" >&2; exit 1; }
	@set -eu; \
	render_dir=$$(mktemp -d); \
	trap 'rm -f "$$render_dir"/render_*.ppm; rmdir "$$render_dir"' EXIT HUP INT TERM; \
	SUPER_KILIX_RENDER_DIR="$$render_dir" ./$(BIN) --render-test 7; \
	set -- "$$render_dir"/render_*.ppm; \
	[ "$$#" -eq 47 ] || { echo "expected 47 render fixtures, found $$#" >&2; exit 1; }; \
	for image do \
		[ -s "$$image" ] || { echo "empty render fixture: $$image" >&2; exit 1; }; \
		header=$$(head -n 3 "$$image"); set -- $$header; \
		[ "$$#" -eq 4 ] && [ "$$1" = P6 ] && [ "$$4" = 255 ] || \
			{ echo "invalid PPM header: $$image" >&2; exit 1; }; \
		width=$$2; height=$$3; \
		header_bytes=$$(printf 'P6\n%s %s\n255\n' "$$width" "$$height" | wc -c); \
		expected=$$((header_bytes + width * height * 3)); \
		actual=$$(wc -c < "$$image"); \
		[ "$$actual" -eq "$$expected" ] || \
			{ echo "invalid PPM payload: $$image ($$actual, expected $$expected)" >&2; exit 1; }; \
		tail -c +$$((header_bytes + 1)) "$$image" | od -An -tu1 | \
			awk '{ for (i=1; i<=NF; i++) if (!seen[$$i]++) colors++ } \
			     END { exit colors < 16 }' || \
			{ echo "render fixture is effectively blank: $$image" >&2; exit 1; }; \
	done; \
	! cmp -s "$$render_dir/render_walk_stride_a.ppm" \
	          "$$render_dir/render_walk_stride_b.ppm" || \
		{ echo "walk strides render identically" >&2; exit 1; }; \
	! cmp -s "$$render_dir/render_powerup_bare.ppm" \
	          "$$render_dir/render_powerup_plated.ppm" || \
		{ echo "Bare and Plated Kilix render identically" >&2; exit 1; }; \
	! cmp -s "$$render_dir/render_powerup_plated.ppm" \
	          "$$render_dir/render_powerup_charged.ppm" || \
		{ echo "Plated and Charged Kilix render identically" >&2; exit 1; }

test-fast: $(BIN) test-cli
	./$(BIN) --rules-test
	./$(BIN) --input-test
	./$(BIN) --selftest 1337 1800

test-cli: $(BIN)
	@./$(BIN) --version >/dev/null
	@./$(BIN) --dump-level 1 >/dev/null
	@# --dump-campaign and --dump-level N exit 0 with non-empty output for every N
	@[ -n "$$(./$(BIN) --dump-campaign)" ] || \
		{ echo "--dump-campaign produced no output" >&2; exit 1; }
	@n=1; while [ $$n -le 32 ]; do \
		[ -n "$$(./$(BIN) --dump-level $$n)" ] || \
			{ echo "--dump-level $$n empty or failed" >&2; exit 1; }; \
		n=$$((n + 1)); \
	done
	@status=0; ./$(BIN) --dump-campaign extra >/dev/null 2>&1 || status=$$?; \
		[ "$$status" -eq 2 ]
	@status=0; ./$(BIN) --dump-level 0 >/dev/null 2>&1 || status=$$?; \
		[ "$$status" -eq 2 ]
	@status=0; ./$(BIN) --dump-level 33 >/dev/null 2>&1 || status=$$?; \
		[ "$$status" -eq 2 ]
	@status=0; ./$(BIN) --dump-level 1junk >/dev/null 2>&1 || status=$$?; \
		[ "$$status" -eq 2 ]
	@status=0; ./$(BIN) --level +1 >/dev/null 2>&1 || status=$$?; \
		[ "$$status" -eq 2 ]
	@status=0; ./$(BIN) --selftest 1 2 extra >/dev/null 2>&1 || status=$$?; \
		[ "$$status" -eq 2 ]

# Clean-room guard: an original platformer that leaks no reference-game asset
# files and names nothing forbidden anywhere in the shipped tree.  Build outputs
# (dependency files and objects) record the absolute build path, so they are
# excluded: the check must not depend on where the checkout lives.
CLEAN_ROOM_GREP = grep -R -i -E --exclude='*.d' --exclude='*.o'
clean-room-check:
	@bad=$$(find . \( -path './.git' -o -path './third_party' \) -prune -o \
		-type f \( -iname '*.nes' -o -iname '*.nsf' -o -iname '*.chr' \
		-o -iname '*.prg' -o -iname '*.fm2' -o -iname '*.bk2' \
		-o -iname '*.pal' \) -print); \
		[ -z "$$bad" ] || { echo "reference-format files found:" >&2; \
		echo "$$bad" >&2; exit 1; }
	@! $(CLEAN_ROOM_GREP) \
		'mario|luigi|goomba|koopa|bowser|nintendo|toad|peach|piranha|lakitu|buzzy|hammer *bro|super *mario|smb1?' \
		src docs README.md
	@! $(CLEAN_ROOM_GREP) '[c]laude|[a]nthropic' src docs README.md

# Proves the guard ignores build outputs yet still catches a source file:
# a dependency file and an object naming a banned word pass, a .c file fails.
clean-room-selftest:
	@set -eu; dir=$$(mktemp -d); \
	trap 'rm -f "$$dir"/x.d "$$dir"/x.o "$$dir"/x.c; rmdir "$$dir"' EXIT HUP INT TERM; \
	echo 'x.o: /build/goomba/x.h' >"$$dir/x.d"; \
	echo 'goomba' >"$$dir/x.o"; \
	! $(CLEAN_ROOM_GREP) 'goomba' "$$dir" >/dev/null || \
		{ echo "clean-room-check scans build outputs" >&2; exit 1; }; \
	echo '/* goomba */' >"$$dir/x.c"; \
	$(CLEAN_ROOM_GREP) 'goomba' "$$dir" >/dev/null || \
		{ echo "clean-room-check misses a source file" >&2; exit 1; }

# The sanitizer build gets its own kit archive (build/kit-sanitize): the kit's
# make only checks sources, so sharing the normal archive either skipped the
# kit's instrumentation or left an instrumented archive behind for the plain
# rebuild below, which then failed to link.
SANITIZE_KIT_BUILD_DIR = $(CURDIR)/build/kit-sanitize

sanitize:
	$(MAKE) clean
	$(MAKE) KILIX_GAME_KIT_BUILD_DIR='$(SANITIZE_KIT_BUILD_DIR)' \
		CFLAGS='-O1 -g -Wall -Wextra -Wpedantic -std=c11 -ffp-contract=off -fsanitize=address,undefined -fno-omit-frame-pointer' \
		LDFLAGS='-fsanitize=address,undefined'
	./$(BIN) --rules-test
	./$(BIN) --input-test
	./$(BIN) --selftest 9 2400
	# Force the no-sink path (empty PATH => no audio sink is spawned) so the
	# chip-sequencer validate + offline-render determinism gate runs under
	# ASan/UBSan without the slow, sink-dependent live playback.
	PATH= ./$(BIN) --sound-test
	@render_dir=$$(mktemp -d); \
	trap 'rm -f "$$render_dir"/render_*.ppm; rmdir "$$render_dir"' EXIT HUP INT TERM; \
	SUPER_KILIX_RENDER_DIR="$$render_dir" ./$(BIN) --render-test 9
	$(MAKE) clean
	$(MAKE)

install: $(BIN)
	install -Dm755 $(BIN) "$(DESTDIR)$(PREFIX)/bin/$(BIN)"
	install -Dm644 docs/super-kilix.6 "$(DESTDIR)$(PREFIX)/share/man/man6/super-kilix.6"

uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/bin/$(BIN)"
	rm -f "$(DESTDIR)$(PREFIX)/share/man/man6/super-kilix.6"

clean:
	rm -f $(OBJ) src/art.o $(VENDOR_OBJ) $(OBJ:.o=.d) $(BIN) render_*.ppm render_*.png

-include $(OBJ:.o=.d)

.PHONY: all test test-fast test-cli clean-room-check clean-room-selftest sanitize install uninstall clean
