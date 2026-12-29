"""Local integration tests on synthetic pixels only. No real photo is required."""
import hashlib
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

tool, fixture = map(lambda arg: str(Path(arg).resolve()), sys.argv[1:3])

def check(condition, message):
    if not condition:
        raise RuntimeError(message)

def call(*args, expect=True):
    p = subprocess.run([tool, *map(str, args)], capture_output=True, timeout=180)
    check((p.returncode == 0 if expect else p.returncode in (1, 2)),
          (str(args[0]), p.returncode, p.stderr[:200]))
    return p.stdout

def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

with TemporaryDirectory(prefix="arwpack-ci-") as d:
    root = Path(d)
    src, result, restored = (root / f for f in ("가상 원본.ARW", "보관.arwp", "복원.arw"))
    subprocess.run([fixture, src], check=True, timeout=90)
    original_hash = sha(src)
    check(original_hash.encode() in call("test", src), "missing original digest")
    check(len(list(root.iterdir())) == 1, "dry run wrote files")
    call("pack", src, result)
    automatic = src.with_suffix(".arwp")
    check(b".arwp" in call(src), "automatic name was not reported")
    check(automatic.read_bytes() == result.read_bytes(), "default archive differs")
    call("verify", automatic, src)
    check(call("preview", automatic, "-", expect=False) == b"", "fixture has no camera JPEG")
    call(src, expect=False)
    call("pack", src, expect=False)
    call(src, root / "second.ARW", expect=False)
    call(src, root / "wrong.arw2p", expect=False)
    check(not (root / "second.ARW").exists() and not (root / "wrong.arw2p").exists(),
          "invalid output suffix accepted")
    check(automatic.read_bytes() == result.read_bytes(), "automatic destination replaced")
    check(result.stat().st_size < src.stat().st_size, "ineffective archive")
    check(result.stat().st_mode & 0o077 == 0, "unexpected output mode")
    check(sha(result).encode() in call("verify", result, src), "archive digest")
    call("unpack", result, restored)
    check(restored.read_bytes() == src.read_bytes(), "restoration differs")
    before = sha(result)
    call("unpack", result, src, expect=False)
    call("pack", src, result, expect=False)
    link = root / "symbolic.arwp"
    link.symlink_to(src)
    call("pack", src, link, expect=False)
    check(sha(src) == original_hash and sha(result) == before, "overwrite detected")
    check(link.is_symlink(), "symbolic destination was replaced")
    bad = root / "fault.arwp"
    dest = root / "no-output.ARW"
    data = bytearray(result.read_bytes())
    bad.write_bytes(data[:-13])
    call("unpack", bad, dest, expect=False)
    data[len(data)//2] ^= 0x20
    bad.write_bytes(data)
    call("verify", bad, expect=False)
    call("unpack", bad, dest, expect=False)
    check(not dest.exists(), "corrupted archive became output")
    # Exercise the structural checks independently of the outer checksum.
    for pos in (8, 12, 48, 124, 132, 136):
        header = data[pos:pos+4]
        data[pos:pos+4] = b"\xff"*4
        data[-32:] = hashlib.sha256(memoryview(data)[:-32]).digest()
        bad.write_bytes(data)
        call("unpack", bad, dest, expect=False)
        check(not dest.exists(), "bad layout became output")
        data[pos:pos+4] = header
    invalid = root / "truncated.ARW"
    invalid.write_bytes(b"invalid raw")
    call(invalid, expect=False)
    for header in (b"A", b"ARW2P", b"ARWPACK!", b"UNKNOWN!"):
        bad.write_bytes(header)
        check(not call("preview", bad, "-", expect=False), "invalid preview emitted data")
        call("verify", bad, expect=False)
        call("unpack", bad, dest, expect=False)
        check(not dest.exists(), "invalid header became output")
    call("verify", result, invalid, expect=False)
    call("pack", invalid, root / "invalid.arwp", expect=False)
    if b"dng-test" in call("--help"):
        call("dng", invalid, root / "invalid.dng", expect=False)
        invalid_dng = root / "other.dng"
        invalid_dng.write_bytes(b"II*\x00\x08\x00\x00\x00\x00\x00\x00\x00\x00\x00")
        call("unpack", invalid_dng, dest, expect=False)
    check(not any(root.glob(".arwpack-*")), "temp files were not cleaned")
    check(not (root / "invalid.arwp").exists() and not (root / "invalid.dng").exists()
          and not dest.exists(), "invalid input became output")
    check(sha(src) == original_hash, "source changed")
    print("OK: exact round trip, output isolation, integrity and bounds checks")
