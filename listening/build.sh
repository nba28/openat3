#!/bin/sh
# openat3 - the contributors
# SPDX-License-Identifier: LGPL-2.1-or-later
# build.sh OUTDIR: the listening page with its audio, decoded by FFmpeg from clips/ and encoded/.
# Every version of a clip, the original included, gets the same treatment: 2 dB quieter (so that no decode clips) and
# cut to 9.9 s. The decodes are shifted by the encoder's delay and inverted, as FFmpeg's ATRAC3 output is.
set -eu
cd "$(dirname "$0")"
out=$1
mkdir -p "$out/audio"
cp index.html "$out/"
flac() {   # in filter out
	ffmpeg -v error -y -i "$1" -af "$2,atrim=end_sample=436590" -ar 44100 -sample_fmt s16 -map_metadata -1 "$out/audio/$3.flac"
}
for f in clips/*.flac; do
	n=$(basename "$f" .flac)
	flac "$f" "volume=0.794" "$n-original"
	# BS.1534's low anchor: 3.5 kHz
	flac "$f" "volume=0.794,lowpass=f=3500:p=2,lowpass=f=3500:p=2,lowpass=f=3500:p=2,lowpass=f=3500:p=2" "$n-anchor"
done
for f in encoded/*.at3; do
	case $f in *-atracdenc.at3) d=1162 ;; *) d=1093 ;; esac
	flac "$f" "atrim=start_sample=$d,asetpts=PTS-STARTPTS,volume=-0.794" "$(basename "$f" .at3)"
done
