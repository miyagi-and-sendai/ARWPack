# ARWPack

**Reversible compression for selected Sony ARW files.** Pack one capture, verify it, and recover the original file byte for byte, including its embedded previews and metadata.

[한국어 안내](README.ko.md) · [Format notes](docs/FORMATS.md) · [상세 형식 설명](docs/FORMAT.md)

Run `arwpack test` first. It tries an in-memory round trip, identifies the archive format and reports the exact size change for your input. It writes no output file. Savings vary with the camera, scene and embedded previews.

| Camera input | Archive | How to use it |
| --- | --- | --- |
| Sony α7C II, 14-bit Lossless Compressed L, supported tiled layout | `.arwp` | Restore the ARW before editing |
| Sony ARW2, supported 12- or 14-bit strip layouts | `.arw2p` | Restore the camera's original packed bits |
| The supported α7C II lossless layout with LibRaw enabled | `.dng` | Edit a separate copy or keep edits in a sidecar |

**Keep a separate original backup.** This is an experimental archive format. ARW2P preserves every byte the camera recorded. It cannot recover information discarded by the camera's own lossy encoding. Recovery covers file contents. File names, permissions, timestamps, catalogs and external sidecars need separate backups.

## Build on Linux

Use a C++20 compiler, CMake 3.18+, pkg-config, libjxl, libzstd, OpenSSL libcrypto and zlib 1.2.9+. The default build also needs LibRaw for DNG support and Python 3.9+ for the synthetic tests. Install the development headers for each library.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
./build/arwpack --help
```

For an archive-only build, add `-DARWPACK_DNG=OFF` to the first command. To omit the test programs, add `-DBUILD_TESTING=OFF`. Both archive formats work with DNG support disabled.

## Try it without a camera

The default build includes a small generator. Run these commands in a fresh directory containing the build. It creates a deterministic test pattern locally. No sample photo or private metadata is downloaded.

```sh
./build/arwpack_fixture synthetic.ARW
./build/arwpack pack synthetic.ARW shot.arwp
./build/arwpack verify shot.arwp synthetic.ARW
./build/arwpack unpack shot.arwp recovered.ARW
cmp synthetic.ARW recovered.ARW
```

The recovered file must match the generated input exactly. In a Linux release build the pattern occupied 38,562,465 bytes before packing and 30,852,091 bytes after packing. The synthetic TIFF tests the codec. It is not a camera capture or a predictor of compression on real photographs.

## Try one photograph

```sh
./build/arwpack test input.ARW
```

Use the extension reported by the test. For the tiled layout, try the following commands in a directory where the output names are unused.

```sh
./build/arwpack pack input.ARW shot.arwp
./build/arwpack verify shot.arwp input.ARW
./build/arwpack unpack shot.arwp recovered.ARW
cmp input.ARW recovered.ARW
```

For a supported ARW2 strip, use the same commands with `.arw2p`.

```sh
./build/arwpack pack input.ARW shot.arw2p
./build/arwpack verify shot.arw2p input.ARW
./build/arwpack unpack shot.arw2p recovered.ARW
```

- `verify` without an original reconstructs the file in memory and checks its stored SHA-256. Supplying the original adds a full byte comparison.
- `pack` and `dng` check the round trip before creating an output. If the result is equal in size or larger, the program leaves the destination absent.
- A result is written to a temporary file, read back, then installed with a hard link. Use a local filesystem that supports hard links. Existing paths are never overwritten.
- `--max` at the end of a lossless L packing or test command spends more time compressing embedded previews.
- The input limit is 128 MiB. Layout checks are strict. A matching extension by itself does not establish compatibility.

## Optional DNG path

```sh
./build/arwpack dng-test input.ARW
./build/arwpack dng input.ARW shot.dng
./build/arwpack verify shot.dng input.ARW
./build/arwpack unpack shot.dng recovered.ARW
```

The DNG carries sensor data and a private recovery record. Rewriting the DNG, stripping metadata or changing sensor values can break ARW recovery. Keep the original DNG untouched. A converter may render DNG colors or lens corrections differently. Only DNG files written by this tool are supported.

## Long-term recovery

Keep the source and a working build alongside your backups. The independent [Python ARW2P reader](tools/arw2ref.py) needs only the standard library. It is slower than the C++ reader.

```sh
python3 -IB tools/arw2ref.py shot.arw2p
python3 -IB tools/arw2ref.py shot.arw2p recovered.ARW
```

The archives retain private EXIF data and previews. They are not encrypted. Keep them private unless you intend to share the entire original.

The tests generate deterministic synthetic data for the lossless tiled layout and all three supported ARW2 geometries. They cover byte recovery, damaged archives, refusing occupied destinations, and independent ARW2P decoding. DNG conversion also requires a compatible camera file for an end-to-end test.
