# Building, inspecting and testing Super Kilix

## Build and run

On Linux install a C11 compiler, GNU-compatible assembler, make and zlib development headers. Initialise both submodules before building.

```sh
git submodule update --init --recursive
make
./super-kilix
```

Start a particular vault for development or testing:

```sh
./super-kilix --level 17
```

The title screen continues from the deepest saved vault; the selector can
revisit any unlocked vault. `--level` starts a practice session and never
changes unlock progress or the campaign high score.

## Data inspection

The campaign is deterministic and can be inspected without a terminal. Dump the
complete 32-vault manifest, or one vault's annotated semantic grid:

```sh
./super-kilix --dump-campaign
./super-kilix --dump-level 17
```

Progress is a small, versioned, checksummed profile stored under:

```text
${XDG_DATA_HOME:-$HOME/.local/share}/super-kilix/profile.v1
```

`SUPER_KILIX_DATA_HOME` overrides the parent data directory for tests and
portable packaging. Profile writes use a mode-0600 temporary file, `fsync`,
atomic rename, and directory `fsync`. A corrupt or newer-format file is ignored
without partially applying it, and `SUPER_KILIX_NO_PROFILE=1` disables the
profile entirely (set automatically in every headless mode).

## Development and verification

```sh
make test        # clean-room check, CLI hygiene, and the full deterministic suite
make test-fast   # the shorter local loop
make sanitize    # rebuild under AddressSanitizer + UndefinedBehaviorSanitizer
```

Headless modes (no terminal required):

| Mode | Purpose |
|---|---|
| `--selftest [seed] [ticks]` | deterministic whole-campaign simulation; prints `PASS ...` |
| `--rules-test` | simulation, physics, collision, and campaign-validation fixtures |
| `--input-test` | held-key and press-only input-funnel fixtures |
| `--render-test [seed]` | writes 47 deterministic PPM scenes and checks renderer purity |
| `--sound-test` | validates and offline-renders every song and effect, prints their loudness and checks the mix; never fatal without a sink |
| `--dump-level N` | inspect one vault's annotated layout |
| `--dump-campaign` | print the complete generated manifest |
| `--version` / `--help` | version string / usage |

The render test checks that drawing a scene does not mutate `GameState`.
Simulation holds no atlas pointer and no graphics-derived value; changing a
sprite silhouette cannot change collision, AI, scoring, or the gameplay RNG.
Even a large screen-shake offset lives only in the renderer, so it passes the
same purity check. The self-test runs the whole campaign every tick under
`game_validate()` and reproduces byte-for-byte across two runs; the audio path
renders a fixed span of a district bed twice and asserts the two are identical.

## Architecture

| File | Responsibility |
|---|---|
| `src/main.c` | entry, signal handlers, the fixed-step loop, and every CLI and headless test mode |
| `src/game.c` | fixed-step physics, collision, camera, enemies, interactions, power ladder, scoring, and the atomic profile |
| `src/data.c` | the deterministic vault format and campaign generator, validators, and every original name table |
| `src/render.c` | embedded panoramas and tiles, character drawing, the HUD, menus, and logical-to-terminal scaling |
| `src/term.c` | the shared Kitty session adapter — the only file that includes the session header |
| `src/sound.c` | procedural audio: original song and effect data, the synth-plus-mixer seam, and the offline determinism gate |

Shared libraries are pinned as Git submodules and compiled directly into the
binary — never linked as a system archive:

| Library | Use |
|---|---|
| `kilix-game-kit` | the shared kit: the Kitty terminal session (framebuffer + keyboard), the `soft-raster` primitive rasteriser and its public-domain console font, the `pcm-mixer` transport, the versioned state store, and the fixed-step clock |
| `chip-sequencer` | the deterministic chiptune synth: bakes compact in-source song data into PCM through a libm-free fixed-point chip voice set, and feeds one `pcm-mixer` generator slot |
