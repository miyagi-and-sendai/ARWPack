"""Synthetic ARW2 strips for every supported layout, without a camera."""
from hashlib import sha256
from os import environ
from pathlib import Path
from struct import pack, pack_into
from tempfile import TemporaryDirectory
import subprocess
import sys

tool, reference = (str(Path(arg).resolve()) for arg in sys.argv[1:3])


def require(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def run(*args, ok=True):
    r = subprocess.run(args, timeout=300, capture_output=True)
    require(r.returncode == 0 if ok else r.returncode in (1, 2),
            (str(args[0]), r.returncode, r.stderr[:160]))
    return r.stdout


def block(seed):
    # Exercise all five step sizes, ties, and the literal-block escape.
    if seed % 29 == 28:
        return bytes(16)
    if seed % 31 == 30:
        return (123 << 11 | 1 << 22).to_bytes(16, 'little')
    lo = 180 + seed % 11
    span = [31, 164, 314, 683, 1800][seed % 5]
    hi = lo + span
    step = max(0, span.bit_length() - 7)
    high_at, low_at = (seed + 9) % 16, seed % 16
    data = hi | lo << 11 | high_at << 22 | low_at << 26
    offset = 30
    for j in range(16):
        if j not in (high_at, low_at):
            data |= ((seed + 3 * j) % ((span >> step) + 1)) << offset
            offset += 7
    require(offset == 128, 'block layout')
    return data.to_bytes(16, 'little')


def check_thumbnail(viewer, archive):
    png = archive.with_name('preview test.png')
    cmd = (viewer, '--thumbnail', '128', archive, png)
    # KIO provides an empty temporary file. Do not overwrite other contents.
    png.touch()
    run(*cmd)
    result = png.read_bytes()
    require(result.startswith(b'\x89PNG\r\n\x1a\n') and result[16:24] == pack('>II', 8, 8),
            'missing 8x8 thumbnail')
    run(*cmd, ok=False)
    require(png.read_bytes() == result, 'existing thumbnail was replaced')
    png.unlink()
    run(viewer, '--thumbnail', '0', archive, png, ok=False)
    require(not png.exists(), 'invalid thumbnail created output')


def tiny_jpeg():
    # One constant 8x8 block, with a DC symbol of zero and an AC end marker.
    def segment(tag, content):
        return bytes((255, tag)) + pack('>H', len(content) + 2) + content
    table = b'\x01' + bytes(16)
    return (b'\xff\xd8' + segment(219, b'\0' + bytes([1])*64)
            + segment(192, bytes((8, 0, 8, 0, 8, 1, 1, 17, 0)))
            + segment(196, b'\0' + table + b'\x10' + table)
            + segment(218, bytes((1, 1, 0, 0, 63, 0))) + b'\x3f\xff\xd9')


def synthetic(w, h, bits, tail, orientation):
    prefix = bytearray(2048)
    pack_into('<2sHIH', prefix, 0, b'II', 42, 8, 4)
    pack_into('<HHII', prefix, 10, 274, 3, 1, orientation)
    pack_into('<HHII', prefix, 22, 330, 4, 1, 80)
    pack_into('<HHII', prefix, 34, 513, 4, 1, 1024)
    pack_into('<HHII', prefix, 46, 514, 4, 1, len(tiny_jpeg()))
    prefix[1024:1024+len(tiny_jpeg())] = tiny_jpeg()
    fields = [(256, w), (257, h), (258, bits), (259, 32767),
              (262, 32803), (273, len(prefix)), (279, w * h)]
    pack_into('<H', prefix, 80, len(fields))
    for j, (tag, value) in enumerate(fields):
        pack_into('<HHII', prefix, 82 + 12*j, tag, 4 if value >= 65536 else 3, 1, value)
    chunk = b''.join(block(seed) for seed in range(128))
    n, remainder = divmod(w*h, len(chunk))
    return bytes(prefix) + chunk*n + chunk[:remainder] + tail


def check_case(folder, shape, deep=False):
    name = '-'.join(map(str, shape))
    src = folder / (name + ' 입력.ARW')
    out = folder / (name + ' 보관.arw2p')
    dst = folder / (name + ' 복원.ARW')
    data = synthetic(*shape, b'' if deep else b'preserved tail', 6 if deep else 1)
    src.write_bytes(data)
    expect = sha256(data).digest()
    automatic = src.with_suffix('.arwp')
    report = run(tool, 'test', src)
    require(b'ARW2P v1 (.arwp)' in report, 'wrong format detection')
    require(not automatic.exists() and not out.exists(), 'test wrote an archive')
    if deep:
        run(tool, src)
    else:
        run(tool, 'pack', src)
    require(automatic.exists(), 'missing default output')
    run(tool, 'pack', src, out)  # old scripts still work
    encoded = out.read_bytes()
    require(automatic.read_bytes() == encoded, 'legacy encoding changed')
    jpeg = run(tool, 'preview', automatic, '-')
    require(jpeg == run(tool, 'preview', out, '-'), 'legacy preview differs')
    if deep:
        require(jpeg[2:12] == b'\xff\xe1\x00\x22Exif\x00\x00' and jpeg[30:32] == b'\x06\x00',
                'preview orientation')
        jpeg = jpeg[:2] + jpeg[38:]
    require(jpeg == tiny_jpeg(), 'changed camera JPEG')
    if deep and (viewer := environ.get('ARWPACK_TEST_PREVIEW')):
        check_thumbnail(viewer, automatic)
        check_thumbnail(viewer, out)
    run(tool, 'verify', automatic, src)
    run(tool, src, ok=False)
    require(automatic.read_bytes() == encoded, 'auto output modified')
    require(encoded[:8] == b'ARW2P\x01\r\n' and encoded[12:44] == expect, 'header mismatch')
    require(len(encoded) < len(data), 'expected smaller archive')
    require(expect.hex().encode() in run(tool, 'verify', out, src), 'digest mismatch')
    run(tool, 'unpack', automatic if deep else out, dst)
    require(dst.read_bytes() == data and dst.stat().st_mode & 0o077 == 0, 'restored bytes or mode')
    run(tool, 'unpack', out, src, ok=False)
    run(tool, 'pack', src, out, ok=False)
    require(src.read_bytes() == data and out.read_bytes() == encoded, 'replaced input or output')
    if not deep:
        return
    ref = folder / 'reference.ARW'
    run(sys.executable, '-IB', reference, automatic, ref)
    require(ref.read_bytes() == data, 'independent decoder mismatch')
    run(sys.executable, '-IB', reference, out, ref, ok=False)
    bad = folder / 'corrupt.arw2p'
    missing = folder / 'must not exist.ARW'
    for content in (encoded[:-1], encoded + b'\0', encoded[:12] + bytes(32) + encoded[44:],
                    encoded[:44] + pack('<I', 2**32 - 1) + encoded[48:]):
        bad.write_bytes(content)
        run(tool, 'unpack', bad, missing, ok=False)
        require(not missing.exists(), 'invalid archive created output')
    run(sys.executable, '-IB', reference, bad, missing, ok=False)
    for command, stem in (([], 'custom.name'), (['pack'], 'explicit')):
        new = folder / (stem + '.arwp')
        run(tool, *command, src, new)
        require(new.read_bytes() == encoded, 'explicit archive differs')
        run(tool, *command, src, new, ok=False)
    damaged = folder / 'broken.arwp'
    damaged.write_bytes(encoded[:-1])
    run(tool, 'unpack', damaged, missing, ok=False)
    run(tool, src, '--max', ok=False)
    run(tool, 'test', src, '--max', ok=False)
    require(not missing.exists() and not list(folder.glob('.arwpack-*')), 'unexpected output')


def reject_unverified_depth(folder):
    # A matching strip length alone does not qualify a new bit depth.
    src = folder / 'unverified.ARW'
    src.write_bytes(synthetic(7040, 4688, 13, b'', 1))
    run(tool, 'pack', src, ok=False)
    require(not src.with_suffix('.arwp').exists(), 'unverified bit depth was accepted')


with TemporaryDirectory(prefix='arw2p-test-') as tmp:
    for geometry in ((5504, 3672, 12), (6048, 4024, 12), (6048, 4024, 14),
                     (7040, 4688, 12), (7040, 4688, 14)):
        folder = Path(tmp) / '-'.join(map(str, geometry))
        folder.mkdir()
        check_case(folder, geometry, deep=geometry[0] in (5504, 7040))
    reject_unverified_depth(Path(tmp))
    print('Verified all strip layouts, SHA-256, independent recovery and file handling.')
