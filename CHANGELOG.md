# Changelog

## Unreleased

### Fixed

- saves work when ~/.local/share is a symlink.
- The volume setting now holds across track changes. Starting a song reset the
  music to full volume, so after the first district, boss or sting change the
  music ignored the setting, 0% included.
- The clean-room check no longer fails when the checkout path contains one of its
  banned words: it skips the generated `*.d` and `*.o` files.
- `make sanitize` builds the kit into its own archive (`build/kit-sanitize`).
  Before, it either reused an uninstrumented kit or, from a clean checkout, left
  an instrumented one behind that broke the plain rebuild at its end.
- Starting in a terminal that is still opening its tab no longer fails:
  the graphics probe waits three seconds and runs once more when the
  reply comes late, so `kilix games play` reaches the title screen.

### Changed

- Even loudness: per-song trims bring the songs to -19 LUFS (boss theme and
  clear sting to -18), down from a -14.5 to -20.2 spread. The land and shell-kick
  effects were reworked to read over the music, and the thruster loop is louder.
- The five volume levels are now silent, -16, -10, -5 and 0 dB, replacing a
  linear ramp whose top two steps sounded almost the same.
- `--sound-test` prints song and effect loudness and fails when the mix drifts.
- Added a CI workflow: `make test` and `make sanitize` with a recursive checkout.
- Moved to kilix-game-sdk d86342a (v0.7.0 with the clean-quit terminal session),
  the SDK commit kilix-games uses. All 47 render fixtures and the selftest
  state are byte-identical to the previous pin.

## 0.2.4 · The Driftway

- Added a rechargeable aerial brake and a collectible flight pin to each of the 32 vaults. Vault clears bank a chart emblem and resume point.
- Activated the second vault's concealed salvage gallery in every district. Damaged guardians accelerate on their last core segment.
- Illustrated eight scrolling districts, the cover, hull plating and flight insignia. Reworked the title, vault chart and route display. The idle title plays the simulation.
- Added mouse and Linux joystick controls, Survey and Rush difficulties, volume adjustment and selectable scenery. Existing district profiles migrate on save.
- Expanded headless input, rules, save and render coverage.
