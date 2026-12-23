#!/bin/sh
# openat3 — the contributors
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# make sanitize's corpus run: with the sanitizer build in $1, encodes every
# ref/*.wav at every bitrate of the reference files (ref/sony) and parses the
# result and the reference with at3dump. Any sanitizer report fails it.

B=$1
OUT=$B/corpus

if [ "$2" = -job ]; then
	n=$3 r=$4 o=$OUT/$3-$4
	{ $B/openat3 -e -br $r ref/$n.wav $o.at3 && $B/at3dump -cmp ref/sony/$n-$r.at3 $o.at3 > /dev/null; } 2> $o.log ||
		{ echo "sanitize: $n $r failed (see $o.log)"; exit 1; }
	exit
fi
[ -d ref/sony ] || { echo "sanitize: no reference encodes, corpus run skipped"; exit 0; }
mkdir -p $OUT
for s in ref/sony/*.at3; do
	f=${s##*/}
	f=${f%.at3}
	echo "${f%-*} ${f##*-}"
done | xargs -P "${JOBS:-8}" -n 2 sh "$0" "$B" -job && echo "sanitize: $(ls ref/sony/*.at3 | wc -l | tr -d ' ') corpus encodes clean"
