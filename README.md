# cleaner-cpp

Desktop/CLI port of [mobile/android/cleaner](../../mobile/android/cleaner) — floods a file with random data until a target volume is full (or hits a safety reserve), reporting live write speed. Built for speed: SIMD PRNG, double-buffered fill/write pipeline, and direct/uncached I/O so the OS page cache never becomes the bottleneck.

## How It Works

- `rng.cpp` — 4-lane AVX2 xorshift128+ PRNG, hardcoded for this machine's CPU (Intel Core Ultra 7 155U / any AVX2-capable x86_64). No runtime dispatch or fallback — rebuild with a different `-mavx2`/`/arch:AVX2` equivalent if targeting different hardware.
- `platform.cpp` — cross-platform disk-free-space query and a `FileWriter` that opens the target file with `FILE_FLAG_NO_BUFFERING` (Windows) or `O_DIRECT` (Linux), falling back to buffered I/O if the filesystem rejects it.
- `main.cpp` — CLI driver. Generates the next write buffer on a background thread while the current buffer is being written to disk, so PRNG fill time overlaps with I/O wait time.

## Build

Requires a C++17 compiler and CMake.

```sh
cmake -B build -S .
cmake --build build --config Release
```

## Usage

```sh
./build/cleaner --target /path/to/test-dir [options]
```

| Option | Default | Description |
| --- | --- | --- |
| `--target, -t <path>` | required | Directory to fill; `filler.dat` is created inside it. |
| `--reserve-mb <N>` | 256 | Stop once free space on the target volume drops to N MB. |
| `--max-mb <N>` | unlimited | Hard cap on total bytes written, regardless of free space. |
| `--buffer-mb <N>` | 64 | Write chunk size in MB. |
| `--buffered` | off | Use regular buffered I/O instead of direct/uncached I/O. |
| `--keep` | off | Keep `filler.dat` after the run instead of deleting it. |

Press `Ctrl+C` to stop early — the file is flushed and closed cleanly before exit.

## Safety Notes

- This intentionally exhausts free space on the target volume. Point `--target` at a test directory or a non-system volume, not your OS drive, unless you specifically want to test that.
- `--reserve-mb` (default 256 MB) keeps a safety margin so the volume never hits exactly zero free space.
- Without `--keep`, the filler file is deleted at the end of the run, returning the space.
