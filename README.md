# openat3

**An open-source encoder for ATRAC3 and ATRAC3plus-compatible audio.** It turns WAV files into `.at3` files for PSP
games and homebrew, or tagged `.oma` files for Sony's network players.

[![License: LGPL-2.1-or-later](https://img.shields.io/badge/license-LGPL--2.1--or--later-blue)](LICENSE)
![Language: C11](https://img.shields.io/badge/language-C11-555)
![Dependencies: none](https://img.shields.io/badge/dependencies-none-brightgreen)

- **All the usual bitrates:** 19 formats, from 32 kbps mono to 352 kbps stereo ([list](#usage)).
- **On par with a reference encoder in SNR** at the same bitrate, measured on 8 test signals ([numbers](#quality)).
- **Seamless loops** in `.at3`, by sample position or over the whole file ([how](#loops-at3)).
- **Tags in any script** in `.oma`: title, artist, album, genre and track number.
- **Easy to build in:** a C library with one header and no dependencies ([guide](docs/INTEGRATING.md)).
- **Fast and light:** a 10-minute song takes 2 seconds at 132 kbps and 16 at 256 on an Apple silicon Mac, in 3 MB of
  memory.

## Quick start

Download the program for Windows, macOS or Linux from the [releases](https://github.com/nba28/openat3/releases), or build
it:

```sh
git clone https://github.com/nba28/openat3.git
cd openat3
make

# any source -> 44.1 kHz stereo WAV
ffmpeg -i song.flac -ar 44100 -ac 2 -c:a pcm_s16le song.wav

build/openat3 -e -br 128 song.wav song.at3
build/openat3 -e -br 256 -title "Song" -artist "Artist" song.wav song.oma

ffplay song.at3
```

The Mac program isn't signed with an Apple developer account, so macOS blocks a copy downloaded in a browser. In the
folder you unpacked it to, run `xattr -d com.apple.quarantine openat3` once.

You only need FFmpeg to convert other formats to WAV and to listen to the result. It decodes both formats, and so do
players built on it, such as mpv and VLC.

## Where it's useful

| For | Use | Notes |
|---|---|---|
| PSP games and homebrew | `.at3`, either codec | The PSP's usual format for music and sound, with loop points |
| Network Walkmans | `.oma` | Only for models that take files without DRM, such as the NW-S20xF series. A Walkman lists only the tracks in its own database (`OMGAUDIO`), so a transfer tool has to add the file |
| MiniDisc | ATRAC3 at 132 or 66 kbps stereo | The bitstream of LP2 and LP4. A transfer tool has to write it to the disc |

> [!NOTE]
> LP2 and LP4 tracks play on a real MiniDisc recorder, a Sony MZ-N1. Everything else has been checked with FFmpeg's
> decoders, but not yet on a real PSP, Walkman or Hi-MD player. If you try it on one, please
> [open an issue](https://github.com/nba28/openat3/issues) and say how it went.

## Building

```sh
make            # build/openat3, build/libopenat3.a, build/at3dump, build/wavcmp
make lib        # only the library
make check      # the tests
make threads    # several encoders at once under ThreadSanitizer
make sanitize   # the tests built with AddressSanitizer/UBSan (its corpus run needs the reference encodes)
make fuzz       # mutated WAV and .at3 files through the sanitizer build (FUZZ=cases, default 300)
```

Plain C11 and libm, with a Makefile for any `cc`. Every change is built and tested on Linux (Intel and ARM), macOS and
Windows (MinGW). Files can differ slightly between processors, because
floating-point rounding does; the quality is the same.

## Usage

```sh
openat3 -e [-br KBPS] [-loop START END | -wholeloop] in.wav out.at3
openat3 -e [-br KBPS] [-title T] [-artist A] [-album A] [-genre G] [-track N] in.wav out.oma
```

The output file's name picks the container: `.oma` (any case) gets OpenMG audio, any other name `.at3`. The bitrate
picks the codec:

| Codec      | Stereo kbps                              | Mono kbps          |
|------------|------------------------------------------|--------------------|
| ATRAC3     | 66 (joint stereo), 105, 132              | 52, 66             |
| ATRAC3plus | 48, 64, 96, 128, 160, 192, 256, 320, 352 | 32, 48, 64, 96, 128|

- `-br` defaults to 128 (ATRAC3plus). Run `openat3` with no arguments to list the formats.
- Use ATRAC3 when the player needs it (MiniDisc, older software); PSP and later players take either.
- The output can't be the input file itself.
- Input: a 44,100 Hz mono or stereo WAV of at least 6144 samples, in 8/16/24/32-bit integer or 32/64-bit float PCM. Other
  sample rates are refused, so resample first (`-ar 44100` above). Malformed files are refused too. A file cut short inside
  its data is encoded as far as it goes, with a warning.

### .oma files

- The audio is the same as in an `.at3` of the same bitrate. Only the container differs.
- The tags (`-title`, `-artist`, `-album`, `-genre`, `-track`) are UTF-8 and stored as UTF-16, so any script works. The
  track's length is stored too.
- ATRAC3 in `.oma` is stereo only: the container has no way to say mono. For mono, use ATRAC3plus.
- `.oma` has no loop points, so `-loop` and `-wholeloop` are for `.at3` only.
- Files are written without DRM (OpenMG encryption). Players and Walkmans that require encrypted files won't play them.

### Loops (.at3)

- `-loop START END` stores a loop from sample START to sample END, both inclusive and at least 6144 samples apart, in a
  `smpl` chunk.
- `-wholeloop` loops the whole file.
- Without either option, a loop in the input WAV's `smpl` chunk is kept.

The file still ends at the loop's end. After that point, the encoder is fed the loop's start again, as a looping player
would play it, so the frames around the jump overlap seamlessly.

### Other tools

- `at3dump file.at3` prints every frame's parameters.
- `at3dump -cmp a.at3 b.at3` counts how often two files' parameters agree.
- `wavcmp ref.wav test.wav [LAG [SCALE]]` gives the SNR of one WAV file against another.

## Using it in other software

- **In your own program:** a C library with one header, [`openat3.h`](include/openat3.h). Give it samples, get frames or
  a whole file back.
- **As a separate process:** the command-line program above.

[The integration guide](docs/INTEGRATING.md) has working examples of both, MiniDisc formats, and what changes when
coming from atracdenc.

Two programs already run encoders with openat3's command line. The commands have been checked, but not yet the programs
themselves:

| Program | Where to choose openat3 | Modes |
|---|---|---|
| [ElectronWMD](https://github.com/asivery/ElectronWMD) | The local encoder's "psp_at3tool Path" | LP2, LP4, 105 kbps and ATRAC3plus |
| [NetMD Wizard](https://github.com/Jo2003/cd2netmd_gui) | The alternate encoder (at3tool) in the settings | LP2 and LP4 |

## Quality

Hear it for yourself: the [listening page](https://nba28.github.io/openat3/) has music clips from three encoders, by name
or as a blind test. Every listener's ratings help. [How it was made, and measurements](listening/README.md).

This is measured on 8 test signals (noise, sweeps, transients, silence and others) at every bitrate. Each column is the
mean SNR in dB of the decoded file against the source, for openat3 and for a reference encoder at the same bitrate.
Silent files are left out of the means.

| Codec      | Ch | kbps | openat3 | Reference |
|------------|----|-----:|--------:|----------:|
| ATRAC3     | 2  |   66 |   13.48 | 13.46 |
| ATRAC3     | 2  |  105 |   24.04 | 24.04 |
| ATRAC3     | 2  |  132 |   24.04 | 24.04 |
| ATRAC3     | 1  |   52 |   19.99 | 20.00 |
| ATRAC3     | 1  |   66 |   19.46 | 19.46 |
| ATRAC3plus | 2  |   48 |   14.50 | 14.53 |
| ATRAC3plus | 2  |   64 |   17.41 | 17.42 |
| ATRAC3plus | 2  |   96 |   20.18 | 20.18 |
| ATRAC3plus | 2  |  128 |   21.99 | 21.99 |
| ATRAC3plus | 2  |  160 |   23.47 | 23.47 |
| ATRAC3plus | 2  |  192 |   24.78 | 24.78 |
| ATRAC3plus | 2  |  256 |   31.51 | 31.51 |
| ATRAC3plus | 2  |  320 |   35.04 | 35.04 |
| ATRAC3plus | 2  |  352 |   35.77 | 35.77 |
| ATRAC3plus | 1  |   32 |   15.97 | 15.65 |
| ATRAC3plus | 1  |   48 |   17.70 | 17.41 |
| ATRAC3plus | 1  |   64 |   19.98 | 19.98 |
| ATRAC3plus | 1  |   96 |   22.50 | 22.50 |
| ATRAC3plus | 1  |  128 |   28.72 | 28.72 |

SNR is not a listening test: it doesn't say how either encoder sounds. `make compare` runs the comparison. It needs the
reference encodes, which are not distributed.

## Limitations

- 44,100 Hz mono and stereo only. ATRAC3plus's multichannel layouts are not encoded.
- `.oma` files are unencrypted. Tracks on DRM-only Walkmans, and the Walkman database itself, are a transfer tool's job.
- No decoder. Use FFmpeg for that.

## Branches

- `stock`: the encoder described above, kept stable.
- `experimental`: `stock` plus work on sound quality, each change measured against `stock`. Today it is the same as
  `stock`.

## Licence

LGPL-2.1-or-later (see `LICENSE`). The bitstream's tables follow FFmpeg's ATRAC3/ATRAC3plus decoders (LGPL-2.1-or-later)
and are credited where they are used.

## Contributing

**The goal is the best-sounding ATRAC encoder there is, and you can help get it there.** ATRAC's format leaves the
encoder free to decide where the bits go, so there is room to improve on every encoder made so far, including the
original ones. The `stock` branch stays stable; the `experimental` branch is open to anything that sounds better at the same bitrate.
[CONTRIBUTING.md](CONTRIBUTING.md) says where to start and how to show that a change helps. Bug reports and results from
real devices are just as welcome.

## Trademarks

Not affiliated with or endorsed by Sony. ATRAC, ATRAC3, ATRAC3plus, Walkman, PSP and MiniDisc are trademarks of Sony
Group Corporation, used here only to say what the encoder is compatible with.
