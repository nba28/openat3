#!/bin/sh
# openat3 — the contributors
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# make measure: the ATRAC3plus analysis' gain points and tones against the
# reference encoder's (ref/sony/*.at3), by build/a3pmeasure; per format and
# in all. For as long as our coder does not write them, so make compare's
# bitstream agreement cannot show them.

B=build
OUT=$B/measure

if [ "$1" = -job ]; then
	f=$2 n=${2%-*}
	$B/a3pmeasure ref/$n.wav ref/sony/$f.at3 > $OUT/$f.txt 2>&1
	exit
fi
mkdir -p $OUT
rm -f $OUT/*.txt
for s in ref/sony/*.at3; do
	f=${s##*/}
	f=${f%.at3}
	case ${f##*-} in 66|105|132|52) continue ;; esac
	echo $f
done | xargs -P "${JOBS:-8}" -n 1 sh "$0" -job

summary() {   # files...
	cat "$@" | awk 'NF == 3 { a[$1] += $2; t[$1] += $3; if (!($1 in o)) o[$1] = n++ }
		END { for (k in o) printf "%d %-18s %9d %9d %7.2f\n", o[k], k, a[k], t[k], t[k] ? 100 * a[k] / t[k] : 0 }' |
		sort -n | cut -d' ' -f2-
}
for kind in mono stereo; do
	for r in 32 48 64 96 128 160 192 256 320 352; do
		if [ $kind = mono ]; then set -- $OUT/mono-*-$r.txt; else set -- $(ls $OUT/*-$r.txt | grep -v /mono-); fi
		[ -e "$1" ] || continue
		echo "== $kind $r kbps ($# files)"
		summary "$@"
	done
done > $OUT/summary.txt
echo "== all" >> $OUT/summary.txt
summary $OUT/*-*.txt >> $OUT/summary.txt
cat $OUT/summary.txt
