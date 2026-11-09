# Building, inspecting and testing Super Kilix

Build instructions, campaign and profile inspection, the headless test modes and the source architecture, moved here from the README. Note: the submodule paragraph below predates publication of chip-sequencer; `.gitmodules` now points both submodules at their public `https` remotes, so `git clone --recurse-submodules` works and the `-c protocol.file.allow=always` flag is no longer needed.

## Build and run

Linux needs a C11 compiler, zlib, libm, pthreads, and a Kitty graphics-protocol
terminal such as Kitty, Ghostty, or WezTerm.

```sh
# The chiptune-synth library is vendored as a RELATIVE-path submodule from a
# sibling local checkout until it is published, so submodule commands need git's
# file-protocol opt-in during local development:
git -c protocol.file.allow=always submodule update --init --recursive
make
./super-kilix
```

Once the chiptune-synth library is published its `.gitmodules` URL becomes its
public `https` remote and the `-c protocol.file.allow=always` flag is no longer
needed; the shared game kit already uses its public remote today.

Start a particular vault for development or testing:

```sh
./super-kilix --level 17
```

The title screen continues from the deepest unlocked district; the selector can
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
| `--render-test [seed]` | writes 39 deterministic PPM scenes and checks renderer purity |
| `--sound-test` | validates and offline-renders every song and effect; never fatal without a sink |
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
| `src/render.c` | all code-native art, per-district motifs, the HUD, menus, and logical-to-terminal scaling |
| `src/term.c` | the shared Kitty session adapter — the only file that includes the session header |
| `src/sound.c` | procedural audio: original song and effect data, the synth-plus-mixer seam, and the offline determinism gate |

Shared libraries are pinned as Git submodules and compiled directly into the
binary — never linked as a system archive:

| Library | Use |
|---|---|
| `kilix-game-kit` | the shared kit: the Kitty terminal session (framebuffer + keyboard), the `soft-raster` primitive rasteriser and its public-domain console font, the `pcm-mixer` transport, the versioned state store, and the fixed-step clock |
| `chip-sequencer` | the deterministic chiptune synth: bakes compact in-source song data into PCM through a libm-free fixed-point chip voice set, and feeds one `pcm-mixer` generator slot |
