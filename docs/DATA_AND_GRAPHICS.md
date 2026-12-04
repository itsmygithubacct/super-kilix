# Data, graphics, and audio provenance

The release combines original embedded raster artwork with runtime character animation, particles, lettering and menus on a 256 × 240 logical canvas. Soft-raster scales the scene to the terminal framebuffer. The asset inventory, dimensions and prompt record are in [art provenance](../assets/PROVENANCE.md).

## Data

Level content is generated deterministically. `level_build(index, &out)` is a
pure function of the vault index: no external files, no random assets, no globals
beyond the index. It rebuilds byte-for-byte identically across runs, which
`--rules-test` verifies. The vault format is an original compact encoding — a
two-byte-per-object stream layered over a default terrain pattern, with a
parallel camera-relative spawn stream — structurally inspired by the genre's
diff-against-a-floor idea but carrying zero copied bytes or layouts.

The campaign is eight districts of four vaults each (32 total). Each vault has a
unique FNV-1a topology signature and a validated, reachable entry-to-exit route;
`level_validate_campaign()` enforces distinctness, reachability, floor
continuity, and per-vault budgets. Inspect any of it headlessly with
`--dump-campaign` and `--dump-level N`.

Player progress is the only thing the game writes to disk: a small, versioned,
checksummed, fixed-size binary profile at
`${XDG_DATA_HOME:-$HOME/.local/share}/super-kilix/profile.v1`, written mode-0600
via a temporary file, `fsync`, atomic rename, and directory `fsync`. It holds a
magic number, schema version, high score, deepest unlocked district, a sound
flag, a vault checkpoint, flight pins, difficulty, volume, scenery, reserved bytes, and a checksum; a corrupt or newer file is ignored without
partial application.

## Audio

Super Kilix ships **no audio assets** — no samples, no recordings, no imported
tracker modules. Every note is an **original composition**, and every sound is
synthesised in memory at runtime from original data tables. Nothing is
transcribed, quoted, or lightly altered from any other work; only the synthesis
*technique* (duty-pulse leads, an octave-down triangle bass, gapped-noise
percussion, table-stepped pitch sweeps) is reused, which is non-copyrightable.

### Synthesis path

`src/sound.c` is the only module that includes the audio headers. It pairs two
vendored libraries:

- **chip-sequencer** — the deterministic *source*: it bakes compact in-source
  song data (patterns of note cells + table-driven instruments) into PCM with a
  libm-free fixed-point chip synth (pulse / triangle / noise / wavetable). Its
  render path contains no transcendentals, so a given `(song, options, rate)` is
  byte-identical forever. Vendored as `third_party/chip-sequencer` and compiled
  into the binary by `src/vendor_chip_sequencer.o` with the game's own flags
  (which carry `-ffp-contract=off`), never as a shared or static archive.
- **pcm-mixer** (from `kilix-game-kit`) — the *transport*: device, mixer thread,
  and voice model. The whole seam is one function pointer,
  `pcmmix_set_generator(&mixer, chipseq_generator, &seq)`.

Audio is optional and never fatal: if no sink is found, the game runs silently
and `--sound-test` still returns `0`.

### Track catalog

Twelve original songs — a title theme, one bed per district, a boss theme, and
two stings:

| Track | Role |
|---|---|
| "Vault Reveille" | title theme |
| "Sunward Run" | RUST FLATS bed |
| "Underhum" | COIL WARRENS bed |
| "Driftsong" | NULL TIDE bed |
| "Skyrail Sprint" | RAIL SPIRES bed |
| "Forgelight" | THE CINDERWORKS bed |
| "Undertow" | DROWNED CELLS bed |
| "Slagworks" | EMBER CONDUITS bed |
| "Ironworks" | THE WARDEN VAULT bed |
| "The Warden Machine" | Vault Guardian / Overseer boss theme |
| "Vault Sealed" | vault-clear sting |
| "Salvage Lost" | game-over sting |

District beds run **live** through the sequencer so the global effect duck lowers
the music while an effect sounds.

### Effect catalog

Thirteen effect roles, each a one- or two-channel song synthesised by technique
and indexed by the `SFX_*` enum: jump, land, stomp, shell-kick, phase-bolt,
power-up, hurt, pickup, extra-life, exit-open, boss-hit, low-charge, and the held
thruster drone (loop-controlled live). They are wired to the gameplay events
(jump and land in the physics; stomp, kick, hurt, power-up, pickup, boss-hit, and
exit in the interaction code).

### Mix and volume

Loudness is measured offline with ITU-R BS.1770 K-weighting: integrated loudness
for the songs, the loudest 100 ms window for the short effects.

- **Songs.** A per-song trim brings every song to -19 LUFS. The Warden Machine and
  the vault-clear sting sit 1 LU higher, so the fight and the win land a little
  harder. A trim can only cut, so the target is the level of the quietest bed,
  Undertow (-20.2 LUFS, left as authored). Before the trims the songs spread from
  -14.5 to -20.2 LUFS.
- **Effects.** At full effect volume every one-shot peaks between -24 and -12
  LUFS. Music ducks to 68% while an effect sounds. The held-thruster loop sits
  lower, about -28 LUFS at full revs. Land and shell-kick were below that band
  (-24.7 and -25.3) and were reworked: the land thud is firmer and longer, and
  the shell-kick clang gained a thin falling pulse ring (now -21.2 and -17.5).
  The thruster loop was raised from 0.10 + 0.16 x revs to 0.14 + 0.22 x revs.
- **Volume levels.** The five settings are silent, -16, -10, -5 and 0 dB, so
  each step is a similar change. The earlier linear 25/50/75/100% ramp gave -12,
  -6, -2.5 and 0 dB.
- **Volume across a track change.** Starting a song reset the music gain to
  full, so from the first track change on the music ignored the volume setting,
  0% included. The gain is now applied each time a song starts.

All of this is original synthesis in `src/sound.c`. No samples or outside
material are used.

### Determinism and mix checks

`--sound-test` first runs an offline gate (`sound_render_selfcheck`). It
validates every song and effect, renders a fixed span of a district bed **twice**
through the offline bounce path, and asserts that the two are byte-identical. It
then bounces every song and effect, prints their loudness (songs at each volume
level), and fails in any of these cases:

- a trimmed song is more than 1.5 LU from its target;
- an effect is outside its band;
- a volume step is uneven;
- the 50% setting does not hold across a track change.

This runs with or without an audio sink and is exercised by both `make test` and
`make sanitize`.

## Clean-room enforcement patterns

`make clean-room-check` is a prerequisite of `make test`. It prunes `./.git` and
`./third_party` and then applies three checks:

1. **No reference-format asset files.** A `find` fails the build if any file in
   the tree matches these extensions (case-insensitive):

   ```
   *.nes  *.nsf  *.chr  *.prg  *.fm2  *.bk2  *.pal
   ```

   These are the artifacts a careless port would leak — a ROM, a music dump, a
   character sheet, a program bank, a movie capture, or a palette.

2. **No forbidden brand or expression tokens.** A case-insensitive `grep -R -E`
   over `src`, `docs`, and `README.md` fails the build if any prior game's title,
   character name, or publisher brand appears. Because this search covers the
   docs and the README, not just the source, every shipped document — including
   this one — states its claims *generically* and contains none of the tokens it
   forbids. The exact literal set lives only in the `Makefile`. Build outputs
   (`*.d`, `*.o`) are skipped: they record the absolute build path, and the check
   must not depend on where the checkout lives. `make clean-room-selftest` (run by
   `make test`) proves that a dependency file naming a banned word passes and a
   source file naming one fails.

3. **No publishing-hygiene tokens.** A second case-insensitive `grep` over the
   same paths fails the build if a tooling-vendor string appears anywhere in the
   shipped tree.

The research and reference material that names the studied genre and its
exemplars freely is kept permanently outside the repository and is never added to
it, so the grep never sees it.
