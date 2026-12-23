#!/bin/sh
# openat3 — the contributors
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# make compare: encodes every ref/*.wav at every bitrate, decodes ours and
# the reference encoder's ref/sony/<wav>-<kbps>.at3 with ffmpeg, and reports
# SNRs and how often the frames' parameters agree. Everything goes under
# build/compare; the console gets a summary by format.

B=build
OUT=$B/compare
# ffmpeg's ATRAC3 output is the input negated, for the reference files too
DELAY_ATRAC3="1093 -1"
DELAY_ATRAC3PLUS="2416 1"

job() {   # name kbps
	n=$1 r=$2 o=$OUT/$1-$2
	src=ref/$n.wav sony=ref/sony/$n-$r.at3
	case $r in 52|66|105|132) d=$DELAY_ATRAC3 c=ATRAC3 ;; *) d=$DELAY_ATRAC3PLUS c=ATRAC3plus ;; esac
	ch=2; case $n in mono-*) ch=1 ;; esac
	$B/openat3 -e -br $r $src $o.at3 2>$o.log || { echo "$n $r $c $ch FAIL" > $o.row; return; }
	ffmpeg -v error -y -i $o.at3 -c:a pcm_f32le $o.ours.wav 2>>$o.log
	ffmpeg -v error -y -i $sony -c:a pcm_f32le $o.sony.wav 2>>$o.log
	s1=$($B/wavcmp $o.sony.wav $o.ours.wav 0)
	s2=$($B/wavcmp $src $o.ours.wav $d)
	s3=$($B/wavcmp $src $o.sony.wav $d)
	$B/at3dump -cmp $sony $o.at3 > $o.params
	a=$(awk '$1 == "all-but-spectrum" { print $4 }' $o.params)
	rm -f $o.ours.wav $o.sony.wav
	echo "$n $r $c $ch $s1 $s2 $s3 $a" > $o.row
}

if [ "$1" = -job ]; then
	job "$2" "$3"
	exit
fi

command -v ffmpeg >/dev/null || { echo "compare: ffmpeg not found" >&2; exit 1; }
[ -d ref/sony ] || { echo "compare: no ref/sony" >&2; exit 1; }
mkdir -p $OUT
rm -f $OUT/*.row
for s in ref/sony/*.at3; do
	f=${s##*/}
	f=${f%.at3}
	echo "${f%-*} ${f##*-}"
done | xargs -P "${JOBS:-8}" -n 2 sh "$0" -job

cat $OUT/*.row | sort -k3,3 -k4,4nr -k2,2n > $OUT/summary.txt

# per-parameter agreement over all files, by codec
for c in ATRAC3 ATRAC3plus; do
	for row in $(awk -v c=$c '$3 == c { print $1 "-" $2 }' $OUT/summary.txt); do
		cat $OUT/$row.params
	done | awk 'NF == 4 && $2 ~ /^[0-9]+$/ { m[$1] += $2; t[$1] += $3 }
		END { for (k in m) printf "%-22s %10d %10d %7.2f\n", k, m[k], t[k], t[k] ? 100 * m[k] / t[k] : 100 }' |
		sort > $OUT/params-$c.txt
done

echo "SNR in dB, mean over the files of each format (decodes by ffmpeg):"
echo "  ours~sony: our decode against the reference encoder's"
echo "  ours~src, sony~src: each decode against the source, at the codec delay (ATRAC3: negated)"
echo "  params: frame parameters that agree with the reference, spectra excluded"
printf "%-10s %3s %5s %5s %9s %9s %9s %7s\n" codec ch kbps files ours~sony ours~src sony~src params
awk '{ k = $3 " " $4 " " $2; n[k]++
	if ($5 ~ /^-?[0-9.]+$/) { s1[k] += $5; c1[k]++ }
	if ($6 ~ /^-?[0-9.]+$/) { s2[k] += $6; c2[k]++ }
	if ($7 ~ /^-?[0-9.]+$/) { s3[k] += $7; c3[k]++ }
	if ($8 ~ /^[0-9.]+$/) { a[k] += $8; ca[k]++ } }
	END { for (k in n) { split(k, p, " ")
		printf "%-10s %3s %5s %5d %9.2f %9.2f %9.2f %7.2f\n", p[1], p[2], p[3], n[k],
		       c1[k] ? s1[k] / c1[k] : 0, c2[k] ? s2[k] / c2[k] : 0,
		       c3[k] ? s3[k] / c3[k] : 0, ca[k] ? a[k] / ca[k] : 0 } }' $OUT/summary.txt |
	sort -k1,1 -k2,2nr -k3,3n
grep -q FAIL $OUT/summary.txt && echo "FAILED encodes: see $OUT/summary.txt"
sh tests/loopcheck.sh
echo "silence files are left out of SNR means (no signal); per file: $OUT/summary.txt,"
echo "per parameter: $OUT/params-ATRAC3.txt, $OUT/params-ATRAC3plus.txt"
