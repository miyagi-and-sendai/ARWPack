// POSIX command line tool. All formats are validated before any output is created.
#include "archive.hpp"
#include "arw2p.hpp"
#include "preview.hpp"
#ifdef ARWPACK_DNG
#include "dng.hpp"
#endif
#include <cerrno>
#include <cctype>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <filesystem>
#include <iostream>
#include <iomanip>
#include <string_view>
namespace {
using namespace ap;
namespace fs = std::filesystem;
using Path = fs::path;
struct FD {
    int d;
    explicit FD(int n) : d(n) {}
    FD(const FD &) = delete;
    FD &operator=(const FD &) = delete;
    ~FD() {
        if (d >= 0)
            ::close(d);
    }
};
std::string ext(const Path &p) {
    std::string e = p.extension().string();
    for (auto &c : e)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return e;
}
void expect(const Path &p, const char *suffix) {
    if (ext(p) != suffix)
        throw std::runtime_error(std::string("expected a ") + suffix + " file");
}
void must_be_new(const Path &p) {
    struct stat st{};
    need(lstat(p.c_str(), &st) < 0 && errno == ENOENT,
         "output already exists or cannot be checked");
}
Bytes load(const Path &p) {
    FD fd(open(p.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    struct stat before{}, after{};
    need(fd.d >= 0 && fstat(fd.d, &before) == 0 && S_ISREG(before.st_mode),
         "cannot read regular input file");
    need(before.st_size > 0 && u64(before.st_size) <= MAX_SIZE,
         "file outside supported size range");
    Bytes bytes(size_t(before.st_size));
    size_t done = 0;
    while (done < bytes.size()) {
        ssize_t n = read(fd.d, bytes.data() + done, bytes.size() - done);
        if (n < 0 && errno == EINTR)
            continue;
        need(n > 0, "file read failed");
        done += size_t(n);
    }
    need(fstat(fd.d, &after) == 0 && before.st_size == after.st_size &&
             before.st_mtime == after.st_mtime && before.st_ctime == after.st_ctime
#ifdef __linux__
             && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec &&
             before.st_ctim.tv_nsec == after.st_ctim.tv_nsec
#endif
         ,
         "input changed while reading");
    return bytes;
}
struct Temp {
    std::string name;
    bool mine = false;
    ~Temp() {
        if (mine)
            unlink(name.c_str());
    }
};
void publish(const Path &p, View data) {
    must_be_new(p);
    Path parent = p.has_parent_path() ? p.parent_path() : Path(".");
    Temp tmp{(parent / ".arwpack-XXXXXX").string()};
    FD f(mkstemp(tmp.name.data()));
    need(f.d >= 0, "cannot create temporary output");
    tmp.mine = true;
    need(fchmod(f.d, 0600) == 0, "cannot restrict output permissions");
    size_t i = 0;
    while (i < data.size()) {
        auto n = write(f.d, data.data() + i, data.size() - i);
        if (n < 0 && errno == EINTR)
            continue;
        need(n > 0, "output write failed");
        i += size_t(n);
    }
    need(fsync(f.d) == 0, "cannot sync output");
    std::array<u8, 65536> buf{};
    for (i = 0; i < data.size();) {
        size_t piece = std::min(buf.size(), data.size() - i);
        auto n = pread(f.d, buf.data(), piece, off_t(i));
        if (n < 0 && errno == EINTR)
            continue;
        need(n > 0 && size_t(n) <= piece && memcmp(buf.data(), data.data() + i, size_t(n)) == 0,
             "written bytes differ");
        i += size_t(n);
    }
    struct stat a{}, b{};
    need(fstat(f.d, &a) == 0 && lstat(tmp.name.c_str(), &b) == 0 && a.st_ino == b.st_ino &&
             a.st_dev == b.st_dev && a.st_nlink == 1 && size_t(a.st_size) == data.size(),
         "output changed");
    need(link(tmp.name.c_str(), p.c_str()) == 0,
         "target exists or filesystem does not support hard links");
    if (unlink(tmp.name.c_str()) == 0)
        tmp.mine = false;
    FD dir(open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (dir.d < 0 || fsync(dir.d) < 0)
        std::cerr << "Warning: result verified, directory sync unavailable.\n";
}
std::string hexhash(View x) {
    auto v = digest(x);
    std::string s;
    for (auto c : v) {
        static const char h[] = "0123456789abcdef";
        s += h[c >> 4];
        s += h[c & 15];
    }
    return s;
}
// Both encodings share the .arwp extension. The on-disk signatures are unchanged.
bool is_strip_archive(View bytes) {
    static_assert(sizeof MAGIC == sizeof arw2::MAGIC);
    need(bytes.size() >= sizeof MAGIC, "truncated archive header");
    const auto header = bytes.first(sizeof MAGIC);
    if (same(header, arw2::MAGIC))
        return true;
    need(same(header, MAGIC), "unrecognized ARWPack archive header");
    return false;
}
void help() {
    std::cout << "ARWPack " ARWPACK_VERSION " | reversible archives for supported Sony ARWs\n"
                 "  arwpack input.ARW [output.arwp] [--max]  default: input.arwp beside input\n"
                 "  arwpack pack input.ARW [output.arwp] [--max]\n"
                 "  arwpack test input.ARW [--max]       in-memory round trip, no output file\n"
                 "  arwpack verify input.arwp [source.ARW]\n"
                 "  arwpack unpack input.arwp restored.ARW\n"
                 "  arwpack preview input.arwp -         embedded JPEG to stdout, no RAW file\n"
#ifdef ARWPACK_DNG
                 "  arwpack dng-test input.ARW [--max]   in-memory round trip, no output file\n"
                 "  arwpack dng input.ARW output.dng [--max]\n"
                 "  arwpack verify input.dng [source.ARW]\n"
                 "  arwpack unpack input.dng restored.ARW\n"
#endif
                 "Auto-detects tiles and strips. Legacy .arw2p is supported. --max is for lossless L.\n"
                 "Never removes or replaces a source or an existing destination.\n";
}
void report(View src, View arch) {
    std::cout << "Original bytes  " << src.size() << "\nArchive bytes   " << arch.size()
              << "\nSaved           " << std::fixed << std::setprecision(3)
              << 100. * (1. - double(arch.size()) / double(src.size())) << "%\nOriginal SHA256 "
              << hexhash(src) << "\nArchive SHA256  " << hexhash(arch) << "\n";
}
} // namespace
int main(int argc, char **argv) try {
    using namespace ap;
    umask(0077);
    if (argc < 2 || std::string_view(argv[1]) == "--help") {
        help();
        return argc < 2 ? 2 : 0;
    }
    if (std::string_view(argv[1]) == "--version") {
        std::cout << "ARWPack " ARWPACK_VERSION ", ARWPack v1 and ARW2P v1\n";
        return 0;
    }
    const bool shorthand = ext(argv[1]) == ".arw";
    const std::string_view cmd = shorthand ? "pack" : argv[1];
    const bool max = argc > (shorthand ? 2 : 3) && std::string_view(argv[argc - 1]) == "--max";
    if (max)
        --argc;
#ifdef ARWPACK_DNG
    if ((cmd == "dng" && argc == 4) || (cmd == "dng-test" && argc == 3)) {
        expect(argv[2], ".arw");
        if (cmd == "dng") {
            expect(argv[3], ".dng");
            must_be_new(argv[3]);
        }
        auto original = load(argv[2]);
        auto result = ap::dng::encode(original, max ? 9 : 7);
        need(ap::dng::restore(result) == original, "trial DNG restoration differs from input");
        if (cmd == "dng") {
            need(result.size() < original.size(), "DNG is not smaller, no output");
            publish(argv[3], result);
        }
        report(original, result);
        std::cout << "Verified        DNG sensor decode and byte-for-byte ARW recovery\n"
                     "Use sidecars. Rewriting the DNG can break recovery.\n";
        return 0;
    }
#endif
    const int first = shorthand ? 1 : 2;
    const int count = argc - first;
    if ((cmd == "pack" && (count == 1 || count == 2)) || (cmd == "test" && count == 1)) {
        const Path input = argv[first];
        expect(input, ".arw");
        Path output;
        if (cmd == "pack") {
            output = count == 2 ? Path(argv[first + 1]) : Path(input).replace_extension(".arwp");
            if (ext(output) != ".arw2p")
                expect(output, ".arwp");
            must_be_new(output);
        }
        const auto original = load(input);
        need(u32le(original, 0) == 0x002a4949u, "expected little-endian Sony TIFF");
        Layout::IFD primary{original, u32le(original, 4)};
        Layout::IFD raw{original, primary.get(330)};
        const auto compression = raw.get(259);
        need(compression == 7 || compression == 32767, "unsupported RAW compression");
        const bool strip = compression == 32767;
        need(!strip || !max, "--max only applies to lossless L files");
        need(strip || ext(output) != ".arw2p", "use .arwp for lossless L files");
        Profile p;
        auto result = strip ? arw2::pack(original) : encode_archive(original, p, max ? 9 : 7);
        auto restored = strip ? arw2::unpack(result) : decode_archive(result);
        need(restored == original, "trial restoration differs from input");
        if (cmd == "pack") {
            need(result.size() < original.size(), "compression made file larger, no output");
            publish(output, result);
        }
        std::cout << "Archive format  " << (strip ? "ARW2P v1" : "ARWPack v1")
                  << " (" << (output.empty() ? ".arwp" : ext(output)) << ")\n";
        if (!output.empty())
            std::cout << "Output          " << output << "\n";
        report(original, result);
        std::cout << "Verified        byte-for-byte with source\n";
        if (!strip)
            std::cout << "JPEG previews   " << p.previews << " (reversible)\n";
        return 0;
    }
    if (!max && cmd == "preview" && argc == 4 && std::string_view(argv[3]) == "-") {
        need(!isatty(STDOUT_FILENO), "pipe the preview to a JPEG viewer");
        if (ext(argv[2]) != ".arw2p")
            expect(argv[2], ".arwp");
        const auto arc = load(argv[2]);
        const auto prefix = is_strip_archive(arc) ? arw2::preview_prefix(arc)
                                                  : read_tile_header(arc).aux.prefix;
        const auto jpeg = camera_preview(prefix);
        std::cout.write(reinterpret_cast<const char *>(jpeg.data()), std::streamsize(jpeg.size()));
        need(bool(std::cout.flush()), "preview write failed");
        return 0;
    }
    if (!max && ((cmd == "verify" && (argc == 3 || argc == 4)) || (cmd == "unpack" && argc == 4))) {
        bool dng_input = false;
#ifdef ARWPACK_DNG
        dng_input = ext(argv[2]) == ".dng";
#endif
        if (!dng_input && ext(argv[2]) != ".arw2p")
            expect(argv[2], ".arwp");
        if (argc == 4)
            expect(argv[3], ".arw");
        if (cmd == "unpack")
            must_be_new(argv[3]);
        auto arc = load(argv[2]);
        Bytes result;
#ifdef ARWPACK_DNG
        if (dng_input)
            result = ap::dng::restore(arc);
        else
#endif
            result = is_strip_archive(arc) ? arw2::unpack(arc) : decode_archive(arc);
        if (cmd == "verify" && argc == 4)
            need(load(argv[3]) == result, "source file does not match this archive");
        if (cmd == "unpack")
            publish(argv[3], result);
        report(result, arc);
        std::cout << ((cmd == "verify" && argc == 4)
                          ? "Verified        byte-for-byte with source\n"
                          : "Verified        recovery data and original SHA-256\n");
        return 0;
    }
    help();
    return 2;
} catch (const std::exception &e) {
    std::cerr << "ARWPack: " << e.what() << "\n";
    return 1;
}
