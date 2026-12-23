# Contributing to openat3

Bug reports, listening impressions, results from real devices and code are all welcome. Open an
[issue](https://github.com/nba28/openat3/issues) or a pull request.

## Help make it the best-sounding ATRAC encoder

Today's quality is the starting point, not the limit. The file format fixes how a file is decoded, but not how an
encoder decides where to spend its bits, so better decisions give better sound at the same bitrate, on the same players.

That work happens on the [`experimental`](https://github.com/nba28/openat3/tree/experimental) branch:

| Branch | Purpose |
|---|---|
| `stock` | The stable encoder, and what changes are measured against. Takes bug fixes, portability and features |
| `experimental` | Free to change any encoding decision to sound better. Today it is the same as `stock`, so the field is open |

Places to look:

- **Bit allocation:** which bands get the bits, especially at 66 kbps and below. `src/atrac3_alloc.c`,
  `src/atrac3plus_alloc.c`
- **Tuning values:** they sit in files of their own, so another set is easy to try. `src/atrac3_tuning.c`, `src/atrac3plus_tuning_analysis.c`, `src/atrac3plus_tuning_coding.c`
- **Transients:** less pre-echo on drums and other attacks. `src/atrac3plus_gain.c`
- **Tones:** what is coded as sine waves, and when. `src/atrac3plus_tones.c`

For a sound quality change, please:

1. Branch from `experimental` and open the pull request against it.
2. Keep files valid: same bitrate, and decodable by FFmpeg.
3. Show that it helps. A blind listening test (ABX) against `stock` counts most. SNR alone doesn't settle it: a change can
   sound better and measure worse. Say which music, which bitrates and how many trials.
4. Say what gets worse, if anything does.

## Make it easier to use in other software

openat3 should be an easy choice for any program that writes ATRAC3 or ATRAC3plus. The main gaps today:

- accepting atracdenc's command line, so that programs calling it need no changes
- ready-made builds for Windows, macOS and Linux
- a WebAssembly package for browser-based programs
- a library interface

If you maintain such a program, an issue saying what you need helps a lot. So do reports from real MiniDisc recorders,
PSPs and Walkmans: device model, bitrate, and whether it played.

## Before you send code

- Run `make check`, and `make sanitize` if you touched parsing or memory handling.
- Plain C11, no new dependencies, no compiler warnings.
- **Contributions must be your own work.** Do not submit code, tables or text taken from Sony software or SDKs, or from
  disassembly or decompilation of them.
- By contributing you agree to license your work under LGPL-2.1-or-later.
