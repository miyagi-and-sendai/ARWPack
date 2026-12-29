# Archive layouts

The file formats have their own versions, independent of the CLI version. All multibyte integers below use little-endian order. The decoders limit inputs and recovered files to 128 MiB. For a longer description in Korean, see [FORMAT.md](FORMAT.md).

Starting with CLI 1.2, both encodings use `.arwp` by default. The first eight bytes identify the decoder. Older `.arw2p` paths still work. Both on-disk formats retain their original version and byte layout.

## ARWPack v1

The accepted Sony tile layout has a 7168 × 5120 raw TIFF extent, 14 bits per sample and 140 tiles of 512 × 512. The encoder checks the ordering, offsets, lengths, padding and lossless JPEG coding. Four active planes are stored at 3520 × 2344 each. The decoder rebuilds the original lossless JPEG stream and all non-sensor bytes.

In order, the archive contains the following elements.

1. Eight bytes `ARWPACK\x1a`, then a 32-bit version of 1.
2. The original 32-bit byte count, 32-byte SHA-256 and common 76-byte JPEG header.
3. A record for the prefix, suffix and embedded previews. Reversible JPEG XL reconstruction is used only for previews that reconstruct exactly. The remaining metadata is compressed using Zstandard.
4. Prediction coefficients, normalized context histograms and an rANS residual stream. The two metadata blocks are compressed with Zstandard. Decoding uses the stored coefficients and integer prediction.
5. A 32-byte SHA-256 over everything preceding it.

See [archive.hpp](../src/archive.hpp), [sony.hpp](../src/sony.hpp), [predict.hpp](../src/predict.hpp) and [entropy.hpp](../src/entropy.hpp).

## ARW2P v1

The ARW2 input is a little-endian TIFF with a single supported raw strip. The SubIFD must have compression 32767, CFA photometric interpretation 32803 and one byte per raw sample in the packed strip. The accepted (width, height, bits) triples are (5504, 3672, 12), (6048, 4024, 12), (6048, 4024, 14), (7040, 4688, 12) and (7040, 4688, 14). For 7040 × 4688 strips, use the CLI or reference reader from version 1.3.0 or later for 14-bit inputs and 1.3.1 or later for 12-bit inputs. Dimensions refer to the stored strip, including padding.

| Offset | Contents |
| --- | --- |
| 0 | Eight bytes `ARW2P\x01\r\n` |
| 8 | 32-bit original byte count |
| 12 | 32-byte SHA-256 of the entire original ARW |
| 44 | Three length-prefixed blocks containing the TIFF prefix, trailing bytes and frequency tables |
| After blocks | 32-bit initial rANS state followed by the coded symbols |

Each block starts with its 32-bit byte count. This count covers a 32-bit decoded length followed by one zlib stream. The prefix is bounded at 20 MiB and the tail at 1 MiB. The table decodes to 416 × 320 unsigned 16-bit frequencies. Each context sums to 0 or 32768.

The coder splits each 16-byte ARW2 block into extrema, two positions and fourteen 7-bit fields. Four predictors follow the line and block parities. A literal escape preserves blocks with noncanonical extrema. Rebuilding the packed bytes retains quantization, ties and low bits. No demosaicing or second RAW quantization takes place.

The stream must finish at state 8388608 with no bytes remaining. Compare the SHA-256 of the recovered ARW with the stored original digest before accepting output. ARW2P v1 has no separate digest for the container. Keep an external checksum of the archive for storage audits.

The [C++ implementation](../src/arw2p.cpp) and [Python reader](../tools/arw2ref.py) specify the exact predictor and symbol ordering.

## Reversible DNG

The optional [DNG path](../src/dng.hpp) writes a 7040 × 4688 RGGB mosaic, 14-bit lossless JPEG tiles and a private recovery record in tag 50740. The decoder reads the mosaic with LibRaw and uses the private record to reconstruct the original ARW. Rewriting the sensor or private data may prevent recovery. This mode is limited to the tested ILCE-7CM2 lossless L geometry.
