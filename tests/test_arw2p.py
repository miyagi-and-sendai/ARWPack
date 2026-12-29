"""Synthetic ARW2 strips for all three supported layouts, without a camera."""
from hashlib import sha256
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


def synthetic(w, h, bits, tail):
    prefix = bytearray(2048)
    pack_into('<2sHIH', prefix, 0, b'II', 42, 8, 1)
    pack_into('<HHII', prefix, 10, 330, 4, 1, 32)
    fields = [(256, w), (257, h), (258, bits), (259, 32767),
              (262, 32803), (273, len(prefix)), (279, w * h)]
    pack_into('<H', prefix, 32, len(fields))
    for j, (tag, value) in enumerate(fields):
        pack_into('<HHII', prefix, 34 + 12*j, tag, 4 if value >= 65536 else 3, 1, value)
    chunk = b''.join(block(seed) for seed in range(128))
    n, remainder = divmod(w*h, len(chunk))
    return bytes(prefix) + chunk*n + chunk[:remainder] + tail


def check_case(folder, shape, deep=False):
    name = '-'.join(map(str, shape))
    src = folder / (name + ' 입력.ARW')
    out = folder / (name + ' 보관.arw2p')
    dst = folder / (name + ' 복원.ARW')
    data = synthetic(*shape, b'' if deep else b'preserved tail')
    src.write_bytes(data)
    expect = sha256(data).digest()
    require(b'.arw2p' in run(tool, 'test', src), 'wrong format detection')
    require(not out.exists(), 'test wrote an archive')
    run(tool, 'pack', src, out)
    encoded = out.read_bytes()
    require(encoded[:8] == b'ARW2P\x01\r\n' and encoded[12:44] == expect, 'header mismatch')
    require(len(encoded) < len(data), 'expected smaller archive')
    require(expect.hex().encode() in run(tool, 'verify', out, src), 'digest mismatch')
    run(tool, 'unpack', out, dst)
    require(dst.read_bytes() == data and dst.stat().st_mode & 0o077 == 0, 'restored bytes or mode')
    run(tool, 'unpack', out, src, ok=False)
    run(tool, 'pack', src, out, ok=False)
    require(src.read_bytes() == data and out.read_bytes() == encoded, 'replaced input or output')
    if not deep:
        return
    ref = folder / 'reference.ARW'
    run(sys.executable, '-IB', reference, out, ref)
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
    run(tool, 'pack', src, folder/'wrong.arwp', ok=False)
    run(tool, 'test', src, '--max', ok=False)
    require(not missing.exists() and not list(folder.glob('.arwpack-*')), 'unexpected output')


with TemporaryDirectory(prefix='arw2p-test-') as tmp:
    for i, geometry in enumerate(((5504, 3672, 12), (6048, 4024, 12), (6048, 4024, 14))):
        check_case(Path(tmp), geometry, deep=(i == 0))
    print('Verified all strip layouts, SHA-256, independent recovery and file handling.')
