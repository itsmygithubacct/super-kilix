# Super Kilix: The Driftway

Super Kilix is an original side-scrolling platformer for Kitty-graphics
terminals, written in C11, in which every sprite is drawn from code and every
sound is synthesised at runtime.

Installable on demand from the Kilix content catalog as `super-kilix`
(`kilix games play super-kilix`, or `kilix install super-kilix`). The catalog
pins commit `e47f6687`; since then the `main` branch has changed only its two
submodule pins and its documentation.

![Kilix facing a Vault Guardian in a code-drawn star-vault](docs/screenshot.png)

## What it does

- A 32-vault campaign across eight districts, generated deterministically from
  the vault index; every vault has a reachable route, and each district ends
  in a Gate boss vault.
- Walk, run and micro-thruster boost, variable-height jumps, stomps and
  kickable shell hulls, and a three-tier phase-shell power ladder (Bare,
  Plated, Charged).
- Original guardian machines that stay dormant until near and show a safe
  warning tell before they move.
- A synthesised soundtrack (title, eight district beds, boss theme, stings) and
  a thirteen-role effect set, played through the vendored chiptune synth.
- A HUD, title screen that continues from the deepest unlocked district, vault
  selector, pause and a three-page field manual.
- A checksummed, atomically written progress profile.
- Headless rules, input, render-purity, audio-determinism and campaign
  inspection modes that need no terminal.

## Quick start

Linux needs a C11 compiler, make, zlib, libm, pthreads, and a Kitty
graphics-protocol terminal such as Kilix, kitty, Ghostty or WezTerm.

```sh
git clone --recurse-submodules https://github.com/itsmygithubacct/super-kilix.git
cd super-kilix
make
./super-kilix
```

Inside Kilix, `kilix games play super-kilix` downloads, builds and starts the
pinned version; `kilix games play super-kilix --setup-only` only installs it.

## Usage

| Key | Action |
|---|---|
| Left / A, Right / D | move |
| Up / W / Space / Z | spring jump (variable height while held) |
| Shift / K | boost from a walk into a run |
| X / J / L | fire a phase-bolt (as Charged Kilix) |
| P / Esc | pause or resume |
| R | spend one unit and restart the vault |
| M | toggle sound |
| H | field manual |
| Q | leave a menu, or return to the title from pause |

| Command | What it does |
|---|---|
| `./super-kilix --level 17` | practice one vault without changing progress |
| `./super-kilix --dump-campaign`, `--dump-level N` | print the generated campaign or one vault's grid |
| `./super-kilix --selftest`, `--rules-test`, `--input-test`, `--render-test`, `--sound-test` | headless checks |
| `make test`, `make test-fast`, `make sanitize` | full suite, quick loop, ASan/UBSan build |
| `make install PREFIX=...` | installs the binary and the `super-kilix(6)` manual page |

Progress lives in `${XDG_DATA_HOME:-$HOME/.local/share}/super-kilix/profile.v1`;
`SUPER_KILIX_DATA_HOME` moves it and `SUPER_KILIX_NO_PROFILE=1` disables it.

## How it works

```
 main.c  fixed-step loop, CLI and headless modes
   ├─ game.c    physics, collision, camera, enemies, power ladder, scoring, profile
   ├─ data.c    deterministic vault generator and validators
   ├─ render.c  code-drawn art and HUD ──▶ soft-raster ──▶ term.c ──▶ kitty-terminal-session
   └─ sound.c   song and effect data ──▶ chip-sequencer ──▶ pcm-mixer ──▶ pacat / pw-play / aplay
```

The simulation advances in fixed steps and never reads anything from the
renderer, so changing a sprite cannot change collision, AI, scoring or the
random sequence; a render test checks that drawing leaves `GameState`
untouched, and the self-test replays the whole campaign byte for byte. The
shared libraries come from two submodules, `third_party/kilix-game-sdk` and
`third_party/chip-sequencer`, and are compiled into the binary rather than
linked as system libraries.

The source architecture and the headless test modes are described in
[docs/development.md](docs/development.md).

## Documentation

- [docs/gameplay.md](docs/gameplay.md): the full feature list, all controls,
  and the objective and rules.
- [docs/development.md](docs/development.md): building, campaign and profile
  inspection, the headless test modes and the source architecture.
- [docs/originality.md](docs/originality.md): the clean-room boundary and how it
  is enforced.
- [docs/DATA_AND_GRAPHICS.md](docs/DATA_AND_GRAPHICS.md): where every byte of
  graphics, audio and data comes from.
- [docs/super-kilix.6](docs/super-kilix.6): the manual page.

## Related repositories

- [kilix-game-sdk](https://github.com/itsmygithubacct/kilix-game-sdk#readme),
  pinned at `third_party/kilix-game-sdk`, supplies `kilix-game-kit` and through
  it [kitty-terminal-session](https://github.com/itsmygithubacct/kitty-terminal-session#readme),
  [kitty-framebuffer](https://github.com/itsmygithubacct/kitty-framebuffer#readme),
  [kitty-input](https://github.com/itsmygithubacct/kitty-input#readme),
  [soft-raster](https://github.com/itsmygithubacct/soft-raster#readme),
  [pcm-mixer](https://github.com/itsmygithubacct/pcm-mixer#readme) and
  [kilix-state](https://github.com/itsmygithubacct/kilix-state#readme).
- [chip-sequencer](https://github.com/itsmygithubacct/chip-sequencer#readme),
  pinned at `third_party/chip-sequencer`, synthesises the music and effects.
- [kilix-content](https://github.com/itsmygithubacct/kilix-content#readme)
  holds the catalog entry that installs it, and
  [kilix-games](https://github.com/itsmygithubacct/kilix-games#readme) holds the
  sibling games, including [Kilix JPAK](https://github.com/itsmygithubacct/kilix-games/tree/main/kilix-jpak),
  which shares the star-vault setting.

## Part of Plebian-OS

Super Kilix is one of the repositories behind
[Plebian-OS](https://github.com/itsmygithubacct/plebian-os#readme), a Debian
install whose desktop is [Kilix](https://github.com/itsmygithubacct/kilix#readme)
running the [Kilix 95](https://github.com/itsmygithubacct/kilix-95#readme)
desktop through [Pleb](https://github.com/itsmygithubacct/pleb#readme).
It reaches a user as the `super-kilix` entry of the Kilix content catalog,
installed and built on first launch. The map of every repository and how it
ships is on the
[components page](https://github.com/itsmygithubacct/plebian-os/blob/main/docs/components.md).

## License and provenance

Super Kilix's game code, generated graphics, generated sound definitions, vault
grammar, names, and prose are MIT licensed. See [LICENSE](LICENSE).

No external bitmap, recording, screenshot, traced silhouette, generative-image
model output, or prior-game binary asset is used. The embedded console font comes
from `soft-raster` and carries its own public-domain provenance in that
submodule. The vendored libraries retain their respective notices and licences
and are never edited in place. The clean-room boundary and the exact enforcement
patterns are documented in [docs/originality.md](docs/originality.md) and
[docs/DATA_AND_GRAPHICS.md](docs/DATA_AND_GRAPHICS.md).
