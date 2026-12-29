// Synthetic, deterministic pixels only. No camera image is required.
#include "archive.hpp"
#include <fstream>
using namespace ap;
void patch(Bytes &bytes, size_t p, u32 n) {
    for (int k = 0; k < 4; k++)
        bytes.at(p + k) = u8(n >> (8 * k));
}
void tag(Bytes &b, unsigned k, unsigned t, u32 n, u32 x) {
    put16(b, k);
    put16(b, t);
    put32(b, n);
    put32(b, x);
}
int main(int argc, char **argv) try {
    need(argc == 2, "supply a new test file name");
    Frame f;
    for (int y = 0; y < AH; y++)
        for (int x = 0; x < AW; x++)
            for (int c = 0; c < 4; c++) {
                unsigned v =
                    unsigned(x * 7 + y * 13 + 341 * c + 512) ^ unsigned((x * y + 19 * c) & 127);
                f.at(x, y)[c] = u16(v % 16384);
            }
    const u8 header[] = {255, 216, 255, 195, 0, 20, 14, 1, 0,   1,   0,  4,  1,   17,  0, 2,
                         17,  0,   3,   17,  0, 4,  17, 0, 255, 196, 0,  34, 0,   0,   1, 4,
                         2,   3,   1,   1,   1, 1,  1,  0, 0,   0,   0,  0,  0,   7,   8, 6,
                         5,   9,   4,   10,  3, 11, 2,  0, 1,   12,  13, 14, 255, 218, 0, 14,
                         4,   1,   0,   2,   0, 3,  0,  4, 0,   1,   0,  0};
    Huff h(header);
    Bytes b;
    put32(b, 0x2a4949);
    put32(b, 8);
    put16(b, 1);
    tag(b, 330, 4, 1, 26);
    put32(b, 0);
    put16(b, 11);
    tag(b, 256, 3, 1, 2 * W);
    tag(b, 257, 3, 1, 2 * H);
    tag(b, 258, 3, 1, 14);
    tag(b, 259, 3, 1, 7);
    tag(b, 262, 3, 1, 32803);
    tag(b, 273, 4, 1, 196608);
    const size_t rawbytes = b.size() + 8;
    tag(b, 279, 4, 1, 0);
    tag(b, 322, 3, 1, 512);
    tag(b, 323, 3, 1, 512);
    tag(b, 324, 4, TILES, 512);
    tag(b, 325, 4, TILES, 2048);
    put32(b, 0);
    b.resize(196608);
    for (int k = 0; k < TILES; k++) {
        size_t pos = b.size();
        append(b, header);
        BitOut w(b);
        for (int y = 0; y < TH; y++) {
            auto row = f.at(k / NY * TW, k % NY * TH + y);
            for (int a = 0; a < TW * 4; a++) {
                int pred = a >= 4 ? row[a - 4] : y ? row[a - W * 4] : 8192;
                w.diff(row[a] - pred, h);
            }
        }
        // A synthetic fixture uses the same byte alignment as the camera.
        const size_t partial_size = b.size();
        // Move the stream terminator to the first 16-byte boundary that fits.
        bool ok = false;
        for (size_t end = (b.size() + 2 + 15) & ~size_t(15); end <= partial_size + 20; end += 16) {
            size_t original = b.size();
            BitOut copy = w;
            try {
                copy.finish(end);
                ok = true;
                break;
            } catch (const std::runtime_error &) {
                b.resize(original);
            }
        }
        need(ok, "synthetic alignment failed");
        int idx = (k % NY) * NX + k / NY;
        patch(b, 512 + 4 * idx, u32(pos));
        patch(b, 2048 + 4 * idx, u32(b.size() - pos));
    }
    patch(b, rawbytes, u32(b.size() - 196608));
    b.insert(b.end(), 177, 0x5a);
    auto file = std::fopen(argv[1], "wbx");
    need(file != nullptr, "cannot exclusively create fixture");
    need(std::fwrite(b.data(), 1, b.size(), file) == b.size(), "write failed");
    need(!std::fclose(file), "close failed");
    return 0;
} catch (const std::exception &e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
