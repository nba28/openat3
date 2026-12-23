#!/bin/sh
# openat3 — the contributors
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Part of make compare: for every ref/sony-loop/<wav>-<kbps>-<loop>.at3,
# encodes the same WAV with the same loop and checks that the header bytes
# (everything before the frames, data size included) are the reference's.
# Also checks the non-loop headers and frame counts of ref/sony, and the loop
# fill: a -wholeloop file's frames must equal the leading frames
# of the same WAV played twice and encoded with the same loop points, as the
# encoder sees the loop's start again after its end. (The reference files
# have silence there; their decoded output ends at the loop end, so this compares the
# frames rather than a decode.)

B=build
OUT=$B/compare/loop
mkdir -p $OUT
bad=0 n=0

check() {   # ours sony label
	h=$(LC_ALL=C grep -abo data "$2" | head -1 | cut -d: -f1)
	h=$((h + 8))
	if cmp -s -n $h "$1" "$2" && [ $(wc -c < "$1") -eq $(wc -c < "$2") ]; then
		:
	else
		echo "  $3: header or size differs"
		bad=$((bad + 1))
	fi
	n=$((n + 1))
}

for s in ref/sony-loop/*.at3; do
	f=${s##*/}
	f=${f%.at3}
	case $f in
	*-wholeloop) opt=-wholeloop rest=${f%-wholeloop} ;;
	*) se=${f##*-loop} rest=${f%-loop*}; opt="-loop ${se%-*} ${se#*-}" ;;
	esac
	kbps=${rest##*-}
	wav=${rest%-*}
	$B/openat3 -e -br $kbps $opt ref/$wav.wav $OUT/$f.at3 2>/dev/null || { echo "  $f: encode failed"; bad=$((bad + 1)); continue; }
	check $OUT/$f.at3 $s $f
done
for s in ref/sony/*.at3; do
	f=${s##*/}
	f=${f%.at3}
	o=$B/compare/${f%-*}-${f##*-}.at3
	[ -f $o ] && check $o $s $f
done
echo "headers and frame counts: $((n - bad)) of $n equal to the reference's"

fills=0 fbad=0
for s in ref/sony-loop/*-wholeloop.at3; do
	f=${s##*/}
	rest=${f%-wholeloop.at3}
	kbps=${rest##*-}
	wav=${rest%-*}
	o=$OUT/$f d=$OUT/$wav-twice.wav
	[ -f $d ] || ffmpeg -v error -y -stream_loop 1 -i ref/$wav.wav -c:a pcm_s16le $d || continue
	samples=$(od -An -tu4 -N4 -j$(( $(LC_ALL=C grep -abo fact $o | head -1 | cut -d: -f1) + 8 )) $o | tr -d ' ')
	$B/openat3 -e -br $kbps -loop 0 $((samples - 1)) $d $OUT/twice.at3 2>/dev/null || { fbad=$((fbad + 1)); continue; }
	h1=$(( $(LC_ALL=C grep -abo data $o | head -1 | cut -d: -f1) + 8 ))
	h2=$(( $(LC_ALL=C grep -abo data $OUT/twice.at3 | head -1 | cut -d: -f1) + 8 ))
	len=$(( $(wc -c < $o) - h1 ))
	tail -c +$((h1 + 1)) $o > $OUT/a.bin
	tail -c +$((h2 + 1)) $OUT/twice.at3 | head -c $len > $OUT/b.bin
	if cmp -s $OUT/a.bin $OUT/b.bin; then :; else
		echo "  $f: the loop's last frames are not a seamless continuation"
		fbad=$((fbad + 1))
	fi
	fills=$((fills + 1))
done
echo "loop fill: $((fills - fbad)) of $fills -wholeloop encodes continue seamlessly into the loop's start"
