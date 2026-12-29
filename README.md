# ARWPack

**[한국어 사용법과 압축 통계](README.ko.md)** · [English guide](#english-guide) · [Format reference](docs/FORMATS.md)

소니 ARW를 더 작게 보관하고, 필요할 때 원래 파일을 그대로 복원합니다. 촬영 방식을 자동으로 인식해 두 방식 모두 `.arwp`로 저장합니다.

**사진 19,969장 실측**에서 원본 606.17 GB가 458.70 GB로 **24.33%** 줄었습니다. [한글 설명에서 모델별 결과와 사용법 보기 →](README.ko.md)

```sh
./build/arwpack input.ARW
./build/arwpack verify input.arwp input.ARW
./build/arwpack unpack input.arwp recovered.ARW
```

Reversible storage for supported Sony ARWs. Both camera layouts use the same `.arwp` extension. The original file, embedded previews and metadata can be recovered byte for byte.

## Compression on 19,969 real photographs

The verified archives used **458.70 GB** for **606.17 GB** of ARW files, saving **147.47 GB (24.33%)**.

![File size reduction for 19,969 photographs by camera and recording mode](docs/savings-19969.svg)

Each bin spans two percentage points. Dashed lines show the percentage of bytes saved in each group.

| Camera · mode | Files | ARW → archive (GB) | Bytes saved | Median per file | P10–P90 |
|:--|--:|--:|--:|--:|--:|
| α7C II · Lossless L | 6,324 | 267.90 → 196.62 | 26.61% | 26.58% | 17.50–34.45% |
| α7C II · ARW2 | 134 | 4.80 → 3.74 | 22.03% | 22.89% | 7.94–31.79% |
| α6400 · ARW2 | 12,548 | 313.35 → 242.17 | 22.71% | 22.21% | 10.12–35.58% |
| RX100 VII · ARW2 | 963 | 20.12 → 16.17 | 19.64% | 21.66% | 9.11–27.97% |
| **Total** | **19,969** | **606.17 → 458.70** | **24.33%** | **23.75%** | **11.02–34.96%** |

**α7C II Compressed RAW (ARW2).** All 134 files were packed with ARWPack 1.3.1, restored to disk and compared byte for byte with the originals. Total savings were 18.59% for the 85 14-bit files and 28.18% for the 49 12-bit files. The samples do not isolate the effect of bit depth from scene content and camera settings.

The 19,835 earlier measurements (7,480 verified archives and 12,355 in-memory round trips at default settings) are combined with 134 new files. Each source SHA-256 counts once. Recovery checks compared the original length and SHA-256. Bytes saved = 100 × (1 − total archive bytes / total ARW bytes). The median and the 10th and 90th percentiles use per-file savings with linear interpolation. GB means 10⁹ bytes.

Of 20,087 distinct ARWs evaluated, 118 had unsupported layouts in the earlier run and were not retested. Counting them at their original size gives **24.18%** overall savings (609.97 GB → 462.50 GB). One ARW with a prior read warning and all DNGs were excluded before testing.

## English guide

Run `./build/arwpack input.ARW` after building. It writes `input.arwp` beside the source and reports the size change. Use `test` for a comparison without saving a file.

| Camera input | Archive | How to use it |
| --- | --- | --- |
| Sony α7C II, 14-bit Lossless Compressed L, supported tiled layout | `.arwp` | Restore the ARW before editing |
| Sony ARW2, supported 12- or 14-bit strip layouts | `.arwp` | Restore the camera's original packed bits |
| The supported α7C II lossless layout with LibRaw enabled | `.dng` | Edit a separate copy or keep edits in a sidecar |

For **α7C II Compressed RAW** (7040 × 4688), packing, preview and recovery require **1.3.0 or later** for 14-bit files and **1.3.1 or later** for 12-bit files. The archive format is unchanged. Run `./build/arwpack test input.ARW` to measure savings without writing a file.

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

## Pack and verify one photograph

The first command only measures compression. The second creates the archive. Choose unused output names.

```sh
./build/arwpack test input.ARW
./build/arwpack input.ARW
./build/arwpack verify input.arwp input.ARW
./build/arwpack unpack input.arwp recovered.ARW
cmp input.ARW recovered.ARW
```

To choose another destination, use `./build/arwpack input.ARW shot.arwp`. The explicit `pack` command accepts the same arguments. Version 1.2 and later identify the encoding from the header. Existing `.arw2p` archives still open directly. An explicit `.arw2p` destination remains available for ARW2 scripts. Older readers may need an `.arw2p` copy for ARW2P streams.

- `verify` without an original reconstructs the file in memory and checks its stored SHA-256. Supplying the original adds a full byte comparison.
- `pack` and `dng` check the round trip before creating an output. If the result is equal in size or larger, the program leaves the destination absent.
- A result is written to a temporary file, read back, then installed with a hard link. Use a local filesystem that supports hard links. Existing paths are never overwritten.
- `--max` at the end of a lossless L packing or test command spends more time compressing embedded previews.
- The input limit is 128 MiB. Layout checks are strict. A matching extension by itself does not establish compatibility.

## View the embedded JPEG

[Install the Dolphin thumbnailer and Qt viewer on Linux](linux/README.md)

```sh
./build/arwpack preview input.arwp - | display jpg:-
```

The example pipes the camera JPEG to ImageMagick's `display`. The JPEG stream includes orientation when needed. Preview extraction skips sensor recovery and works with legacy `.arw2p` files as well. Run `verify` to check the complete archive.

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

The tests generate deterministic synthetic data for the lossless tiled layout and all supported ARW2 layouts. They cover byte recovery, damaged archives, refusing occupied destinations, and independent ARW2P decoding. DNG conversion also requires a compatible camera file for an end-to-end test.
