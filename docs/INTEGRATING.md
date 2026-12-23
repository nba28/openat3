# Using openat3 in your program

There are two ways in: link the C library, or run the command-line program. Both give the same frames.

| You have | Use |
|---|---|
| A C, C++, Rust, Python, Swift... program | [The library](#the-library): one header, one static library, no dependencies |
| A program that already runs an encoder as a separate process | [The program](#the-program) from the [releases](https://github.com/nba28/openat3/releases) |
| atracdenc today | Either one, and [this section](#coming-from-atracdenc) |

Input is always 44,100 Hz, mono or stereo, and at least 6144 samples (0.14 s) long. Resample first if yours isn't.

## Which format

| For | kbps, stereo | Frame | Samples a frame |
|---|---:|---:|---:|
| MiniDisc LP2 | 132 | 384 bytes | 1024 |
| MiniDisc LP4 | 66 | 192 bytes | 1024 |
| Hi-MD Hi-SP | 256 | 1488 bytes | 2048 |
| Hi-MD Hi-LP | 64 | 376 bytes | 2048 |

132 and 66 kbps are ATRAC3, the other two ATRAC3plus. The bitrate and channel count alone choose the format.
`openat3_formats()` lists all 19 of them, with their frame sizes. openat3 has not been tested on Hi-MD hardware yet.

## The library

`make lib` builds `build/libopenat3.a`. Your program needs that and `include/openat3.h`, which documents every call. Or
add `src/*.c` to your own build, leaving out `openat3.c`, `at3dump.c` and `wavcmp.c`, with `include` on the include path.
It is C11 and needs only libm.

### All at once

This gives a complete file in memory. `OPENAT3_AT3` makes an `.at3`, `OPENAT3_OMA` an `.oma`, and `OPENAT3_RAW` bare
frames, which is what a MiniDisc transfer wants.

```c
#include <stdio.h>
#include <stdlib.h>
#include "openat3.h"

/* pcm: left, right, left, right...; n counts each pair once */
int save_lp2(const char *path, const int16_t *pcm, size_t n)
{
	uint8_t *file;
	size_t size;
	int err = openat3_encode_buffer_s16(OPENAT3_AT3, 132, 2, NULL, pcm, n, &file, &size);
	FILE *f;

	if (err) {
		fprintf(stderr, "openat3: %s\n", openat3_strerror(err));
		return -1;
	}
	f = fopen(path, "wb");
	if (f) {
		if (fwrite(file, 1, size, f) != size)
			err = -1;
		if (fclose(f))
			err = -1;
	}
	openat3_free(file);
	return f ? err : -1;
}
```

For floats, call `openat3_encode_buffer_f32`. Loop points and tags go in `openat3_options`, where the `NULL` is.

### Piece by piece

For long recordings, or to show progress. Pieces can have any size, and give exactly the frames the whole would.

```c
/* Bare LP2 frames to send(), one second of input at a time. */
int stream_lp2(const int16_t *pcm, size_t n, void (*send)(const uint8_t *frames, size_t bytes))
{
	int err;
	long frames = 0;
	int frame_bytes = openat3_find_format(132, 2)->frame_bytes;
	openat3_encoder *e = openat3_open(132, 2, NULL, &err);
	size_t room = e ? openat3_out_size(e, 44100) : 0;
	uint8_t *out = malloc(room);

	if (!e || !out)
		frames = e ? OPENAT3_ERR_MEMORY : err;
	while (frames >= 0 && n) {
		size_t now = n < 44100 ? n : 44100;

		frames = openat3_encode_s16(e, pcm, now, out, room);
		if (frames > 0)
			send(out, frames * frame_bytes);
		pcm += 2 * now;
		n -= now;
	}
	if (frames >= 0) {
		frames = openat3_finish(e, out, room);   /* the last frames */
		if (frames > 0)
			send(out, frames * frame_bytes);
	}
	openat3_close(e);
	free(out);
	return frames < 0 ? (int)frames : 0;
}
```

`openat3_header` makes the `.at3` or `.oma` header that goes before such frames, once you know the input's length.

### Good to know

- **Errors** are negative numbers. `openat3_strerror` gives a short English text. The library never prints or exits.
- **Threads:** use as many encoders at once as you like, each from one thread at a time.
- **Delay:** a decoder outputs `delay` samples (in `openat3_format`) before the first input sample. `.at3` players skip
  them; for bare frames, nothing does.
- **Same input, same output** on one build. Builds for different processors can round a sample differently, so don't
  compare files across them byte by byte.
- **Versions:** until 1.0, a minor version can change the interface. Pin the version you use.
- **Licence:** LGPL-2.1-or-later. If you link it statically into a program under another licence, section 6 of the
  licence says what to provide.

## The program

```sh
openat3 -e -br 132 in.wav out.at3
openat3 -e -br 256 -title "Song" -artist "Artist" -album "Album" -track 3 in.wav out.oma
```

- The output's name picks the container: `.oma`, or anything else for `.at3`.
- The exit status is 0 when the file is complete. On an error it is 1, the reason is the first line on stderr, and no
  partial file is left behind.
- An `.at3` is a RIFF/WAVE file. To get at the bare frames, walk its chunks to `data`: that chunk is the frames.
- Input is read in pieces, so memory use stays at a few megabytes for any length.
- File names and tags are UTF-8. On Windows this needs Windows 10 1903 or later.

## Coming from atracdenc

The command line is different, so a swap takes a few lines:

| | [atracdenc](https://github.com/dcherednik/atracdenc) | openat3 |
|---|---|---|
| LP2 | `-e atrac3 -i in.wav -o out.at3` | `-e -br 132 in.wav out.at3` |
| LP4 | `-e atrac3_lp4 -i in.wav -o out.at3` | `-e -br 66 in.wav out.at3` |
| ATRAC3plus | `-e atrac3plus -i in.wav -o out.at3` | `-e -br 256 in.wav out.at3`, or another of its bitrates |
| Start of an `.oma` | The 96-byte header | A block of tags, then the 96-byte header |
| Other outputs | RealMedia, bare frames | Bare frames, from the library |
| ATRAC1 (MiniDisc SP) | Yes | No |

- **If you read an `.at3`:** find the `data` chunk by walking the chunks, not at a fixed position.
- **If you read an `.oma`:** code that skips the first 96 bytes breaks on the tag block. The `.at3` is easier.
- **Frames have the same size** for LP2 and LP4, so what your program does with them afterwards stays the same.
- **Keep atracdenc for SP.** The two work well side by side.

Something missing or unclear? [Open an issue](https://github.com/nba28/openat3/issues).
