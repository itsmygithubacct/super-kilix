# Super Kilix · The Driftway

Run the terraces of eight derelict machine districts. Catch a flight pin on the way up, tap the air brake to land on a narrow ledge, and reach the rail to bank it. Every fourth vault ends at a sealed iris. You can slip past its guardian to trip the release or fight for the exposed core.

![The Driftway title screen](docs/title.png)

## Play

In [Kilix](https://github.com/itsmygithubacct/kilix), run `kilix games play super-kilix` to play the catalog's pinned release. To build this checkout on Linux, use a C11 compiler with GNU-compatible assembler, make, zlib development headers, libm and pthreads. Play in a terminal that supports the Kitty graphics protocol. Audio uses an available system playback sink.

```sh
git clone --recurse-submodules https://github.com/itsmygithubacct/super-kilix.git
cd super-kilix
make
./super-kilix
```

`make install PREFIX=...` installs the self-contained executable and manual page. The artwork travels inside the binary.

![Kilix braking beside a flight pin in the Rust Flats](docs/screenshot.png)

## Controls

| Input | Action |
|---|---|
| A / D or left / right | Move |
| Space, W, Z or up | Jump. Hold for height |
| K or Shift | Run |
| S or down | Fast-fall. Hold atop a marked conduit to uncover its gallery |
| C | Brake once in midair. Landing recharges the thruster |
| X, J or L | Fire while Charged |
| P or Esc | Pause or resume |
| R | Spend a unit to retry |
| H / M / O | Field manual / mute / settings (O from title or pause) |
| Arrows or WASD, Enter, Q | Navigate, select, go back |

Click menu rows and chart nodes. In a vault, hold the left mouse button to jump and steer toward the pointer. Middle-click brakes, right-click fires, and the pause bars are clickable. The first Linux joystick uses stick axes 0/1, button 0 for jump or select, 1 for fire or back, 2 for brake, 4 for run and 7 for pause. Button labels vary by device.

## The campaign

The 32 vaults have fixed layouts, so you can learn a faster route on each return. Every vault has a flight pin worth 500 points at the exit. Gold wings on the chart mark banked pins. Each district's second vault has a marked conduit that unfolds a high route to an Aegis pickup. Plating absorbs a hit, a second power cache charges the bolt, and a temporary Aegis lets you push through machines. Guardians pace faster on their last core segment.

**Survey** starts you with plating and lengthens ordinary machines' warning tells. **Standard** uses the original campaign timing. **Rush** shortens those tells and gives each vault three quarters of its normal charge budget. Settings also offer five volume levels and a classic starfield renderer. Leave the title idle for twelve seconds to watch a practice run.

![The Cinderworks and Null Tide districts](docs/districts.png)

The game saves your furthest vault, district unlocks, pins, best score and preferences in `${XDG_DATA_HOME:-$HOME/.local/share}/super-kilix/profile.v1`. Older district saves resume at that district's first vault. `SUPER_KILIX_DATA_HOME` overrides the parent directory. `SUPER_KILIX_NO_PROFILE=1` disables persistence. Start `./super-kilix --level 17` for practice.

## Build checks and inspection

```sh
make test
make sanitize
./super-kilix --dump-campaign
./super-kilix --dump-level 17
SUPER_KILIX_RENDER_DIR=frames ./super-kilix --render-test 7
```

The rules, input, simulation, render and sound checks run headlessly. The [development notes](docs/development.md) cover the CLI and architecture. The game uses the vendored Kilix game SDK and chip-sequencer. Its code and original content ship under the [MIT license](LICENSE). See the [art provenance](assets/PROVENANCE.md), [audio catalog](docs/DATA_AND_GRAPHICS.md) and [changelog](CHANGELOG.md).
