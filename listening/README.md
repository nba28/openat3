# Listening test

Eight music clips of 10 seconds, each encoded by three ATRAC3 encoders at the same frame size, and a page to compare
them on: by name, or in a blind test.

```sh
listening/build.sh build/site          # needs FFmpeg
python3 -m http.server -d build/site   # then open http://localhost:8000
```

## Encoders

| Name | What it is |
|---|---|
| openat3 | this repository, `-br 132` and `-br 66` |
| atracdenc | [atracdenc](https://github.com/dcherednik/atracdenc) master, commit `cb17070` (2026-09-08), `-e atrac3` and `-e atrac3_lp4` |
| Reference encoder | a closed-source ATRAC3 encoder, at 132 and 66 kbps |

LP2 is 132 kbps (384-byte frames) and LP4 is 66 kbps (192-byte frames). FFmpeg decodes all three. Every version of a
clip, the original included, is then made 2 dB quieter, so that no decode clips.

## Blind test

The method follows [ITU-R BS.1534](https://www.itu.int/rec/R-REC-BS.1534) (MUSHRA) in the main: the listener rates
unnamed versions from 0 to 100 against the original, in random order. The original is hidden among them, and so is a low
anchor (the original without anything above 3.5 kHz). It leaves out the standard's 7 kHz anchor and its training
session, and listeners use their own headphones.

**There are no results yet.** To take part, finish the test on the page and send your ratings with its button. Each
listener's ratings go into `results/` as one file, whichever encoder they favour, and `python3 listening/results.py` sums
them up. A listener who rates the hidden original under 90 in more than 15% of the clips is left out, as the standard says.

## Measurements

These are **software measurements, not listening results**. SNR says how far the decoded waveform is from the original,
in dB (higher is closer). [ViSQOL](https://github.com/google/visqol) (`visqol-python` 3.8.0, audio mode) predicts a
listener's rating from 1 to 5. No single number settles which encoder sounds better.

**LP2 (132 kbps)**

| Clip | SNR: openat3 | Reference | atracdenc | ViSQOL: openat3 | Reference | atracdenc |
|---|---|---|---|---|---|---|
| rock | 20.59 | 20.59 | 19.80 | 4.01 | 4.01 | 3.88 |
| indie | 19.13 | 19.13 | 17.88 | 4.47 | 4.47 | 4.46 |
| folkrock | 21.17 | 21.17 | 20.06 | 4.22 | 4.22 | 4.22 |
| guitars | 21.89 | 21.90 | 24.00 | 4.26 | 4.26 | 3.84 |
| jazz | 16.84 | 16.84 | 16.60 | 3.84 | 3.84 | 4.16 |
| electronic | 14.50 | 14.50 | 13.08 | 4.12 | 4.12 | 4.13 |
| piano | 32.47 | 32.47 | 31.97 | 4.64 | 4.64 | 4.58 |
| voice | 22.42 | 22.42 | 20.88 | 4.12 | 4.12 | 4.08 |
| **Mean** | 21.13 | 21.13 | 20.53 | 4.21 | 4.21 | 4.17 |

**LP4 (66 kbps)**

| Clip | SNR: openat3 | Reference | atracdenc | ViSQOL: openat3 | Reference | atracdenc |
|---|---|---|---|---|---|---|
| rock | 17.03 | 17.03 | 15.73 | 3.56 | 3.56 | 3.73 |
| indie | 13.63 | 13.63 | 13.40 | 3.92 | 3.92 | 2.90 |
| folkrock | 16.84 | 16.84 | 15.38 | 3.64 | 3.64 | 3.84 |
| guitars | 16.33 | 16.33 | 15.09 | 3.66 | 3.66 | 3.25 |
| jazz | 13.82 | 13.82 | 13.05 | 3.28 | 3.28 | 3.10 |
| electronic | 12.80 | 12.80 | 11.88 | 3.92 | 3.92 | 4.07 |
| piano | 20.96 | 20.96 | 22.78 | 4.34 | 4.34 | 4.11 |
| voice | 23.53 | 23.54 | 20.11 | 3.88 | 3.88 | 4.03 |
| **Mean** | 16.87 | 16.87 | 15.93 | 3.77 | 3.77 | 3.63 |

- openat3 and the reference encoder are the same to within 0.01 dB and 0.001 ViSQOL points on every clip.
- openat3 has the higher ViSQOL score than atracdenc on 5 of 8 clips at LP2 and 4 of 8 at LP4; atracdenc has it on the
  others.

The clips were picked by style before anything was encoded, and each one starts 40% into its track.

## Music

Each clip is 10 seconds of the track, as 16-bit 44.1 kHz stereo; the page plays it 2 dB quieter and re-encoded. Licences
are as given on the archive.org pages.

| Clip | Track | By | Licence |
|---|---|---|---|
| rock | [Bill Collector](https://archive.org/details/bloodyprophets_201601) | Tiger Bomb | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| indie | [Unconscious Bliss](https://archive.org/details/SCL120) | Sans Nom | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| folkrock | [Fotocopias](https://archive.org/details/OrquestaDePerros-RolesYOficios) | Orquesta de Perros | [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/) |
| guitars | [Oxygen Mask](https://archive.org/details/andy-g-cohen-2014-2017) | Andy G. Cohen | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| jazz | [Green Monster](https://archive.org/details/SkyShip) | Jesse Spillane | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| electronic | [Smokehouse](https://archive.org/details/woodenpeople) | Sciurid | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| piano | [Goldberg Variations, Variatio 1](https://archive.org/details/OpenGoldbergVariations) | Kimiko Ishizaka (J. S. Bach) | [CC0](https://creativecommons.org/publicdomain/zero/1.0/) |
| voice | [Better Days](https://archive.org/details/femaleacapellavocals) | Courtney Odom | [CC0](https://creativecommons.org/publicdomain/zero/1.0/) |

The recordings and the files made from them keep these licences; the code here is LGPL-2.1-or-later like the rest.
