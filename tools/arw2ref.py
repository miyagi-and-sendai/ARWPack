"""Slow ARW2P v1 recovery reader. Python 3 standard library only.

Run with the source archive alone to verify. A second path extracts a new ARW.
The unpack function decodes into memory and verifies the stored original digest.
"""
from array import array
from struct import unpack_from
from hashlib import sha256
import zlib

def guard(condition):
    if not condition:
        raise ValueError('invalid ARW2P structure or recovery digest')

def unpack(data):
    guard(64 < len(data) <= 128 << 20 and data[:8] == b'ARW2P\x01\r\n')
    size = unpack_from('<I', data, 8)[0]
    guard(20_000_000 < size <= 128 << 20)
    pos = 44

    def piece(bound):
        nonlocal pos
        compressed, actual = unpack_from('<II', data, pos)
        guard(4 < compressed <= len(data) - pos - 4 and actual <= bound)
        z = zlib.decompressobj()
        end = pos + 4 + compressed
        decoded = z.decompress(data[pos+8:end], actual+1)
        guard(len(decoded) == actual and z.eof and not z.unused_data and not z.unconsumed_tail)
        pos = end
        return decoded

    prefix = piece(20 << 20)
    suffix = piece(1 << 20)
    guard(len(prefix) >= 1024)
    guard(prefix[:4] == b'II*\x00')
    def fields(off):
        n = unpack_from('<H', prefix, off)[0]
        guard(n <= 512)
        vals = {}
        for i in range(n):
            tag, fmt, num, val = unpack_from('<HHII', prefix, off + 2 + i*12)
            if fmt in (3,4) and num == 1 and tag not in vals:
                vals[tag] = val if fmt == 4 else val & 65535
        return vals
    main = fields(unpack_from('<I', prefix, 4)[0])
    s = fields(main[330])
    w, h = s[256], s[257]
    guard((w,h,s[258]) in ((5504,3672,12), (6048,4024,12), (6048,4024,14),
                            (7040,4688,12), (7040,4688,14)))
    guard(s[259] == 32767 and s[262] == 32803 and s[273] == len(prefix) and
          s[279] == w*h and len(prefix) + w*h + len(suffix) == size)
    # 416 separate rANS tables with a 15-bit total each.
    table = piece(416*320*2)
    guard(len(table) == 416*320*2)
    freq, base, symbol = [], [], []
    for j in range(416):
        f = unpack_from('<320H', table, j*640)
        guard(sum(f) in (0,32768))
        reverse, cumul = array('H'), []
        for i, n in enumerate(f):
            cumul.append(len(reverse))
            if n:
                reverse.extend(array('H',[i])*n)
        freq.append(f)
        base.append(cumul)
        symbol.append(reverse)
    state = unpack_from('<I', data, pos)[0]
    pos += 4
    guard(1 << 23 <= state < 1 << 31)

    def read(ctx, limit):
        nonlocal pos, state
        low = state & 32767
        t = symbol[ctx][low]
        state = (state >> 15)*freq[ctx][t] + low - base[ctx][t]
        while state < 8388608:
            state = (state << 8) + data[pos]
            pos += 1
        if t >= 64:
            extra = (t >> 5) - 1
            t = ((32 | (t & 31)) << extra) | (state & ((1 << extra)-1))
            state >>= extra
            while state < 8388608:
                state = (state << 8) + data[pos]
                pos += 1
        if t > limit:
            raise ValueError('invalid ARW2P symbol')
        return t
    out = bytearray(prefix)
    planes = [([512]*(w//2+1), [18]*(w//2+1), [0]*(w//32)) for _ in range(4)]
    for y in range(h):
        left, diag, le, prev = [512]*2, [512]*2, [18]*2, [0]*2
        for b in range(w//16):
            j, col = b&1, b>>1
            start = col*16
            pixels, errors, steps = planes[2*(y&1)+j]
            sh = read(5*prev[j]+steps[col], 5)
            if sh == 5:
                out.extend(read(25,255) for _ in range(16))
                left[j] = diag[j] = pixels[start+15]
                le[j] = errors[start+15]
                continue
            steps[col] = prev[j] = sh
            unit = 1 << sh
            rem = read(26+sh,unit*unit-1) if sh else 0
            lo = rem & (unit-1)
            vs = []
            for x in range(start,start+16):
                a, u, c, d = left[j], pixels[x], diag[j], pixels[x+1]
                med = min(max(a,u),max(min(a,u),a+u-c))
                gx = abs(u-c)+abs(u-d)
                gy = 2*abs(a-c)
                avg = u if gx > 3*gy+6 else a if gy > 3*gx+6 else (a+u+1)//2
                p = (med+avg+1)//2
                pred = max(0,(p+unit//2-lo) >> sh)
                band = min(14,((le[j]+errors[x]+abs(a-u)+gx)>>sh).bit_length())
                z = read(48 + 60*sh + 4*band + min(3,u>>9),8191)
                q = pred + (-(z//2)-1 if z&1 else z//2)
                guard(0 <= q <= (2047>>sh)+127)
                vs.append(q)
                diag[j] = u
                pixels[x] = left[j] = (q<<sh)+lo
                errors[x] = le[j] = abs(left[j]-p)
            largest, smallest = max(vs), min(vs)
            mx = read(350+min(12,vs.count(largest)),16)
            mn = read(365+min(12,vs.count(smallest)),16)
            imax = mx-1 if mx else vs.index(largest)
            imin = mn-1 if mn else vs.index(smallest)
            high = (vs[imax]<<sh)+(rem>>sh)
            low = (vs[imin]<<sh)+lo
            guard(0 <= low <= high <= 2047 and imax!=imin and
                  min(4,max(0,(high-low).bit_length()-7))==sh)
            word = high | (low<<11) | (imax<<22) | (imin<<26)
            bit = 30
            for i,v in enumerate(vs):
                if i not in (imax,imin):
                    guard(0 <= v-vs[imin] < 128)
                    word |= (v-vs[imin]) << bit
                    bit += 7
            out.extend(word.to_bytes(16,'little'))
    out.extend(suffix)
    guard(pos == len(data) and state == 8388608 and len(out)==size and
          sha256(out).digest()==data[12:44])
    return bytes(out)


def main():
    import argparse
    import os
    from pathlib import Path
    import stat
    import struct
    import tempfile

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    parser.add_argument('output', type=Path, nargs='?')
    args = parser.parse_args()
    os.umask(0o077)
    try:
        if args.output is not None and os.path.lexists(args.output):
            raise FileExistsError('output already exists')
        if not stat.S_ISREG(args.archive.lstat().st_mode):
            raise ValueError('expected a regular archive file')
        with args.archive.open('rb') as f:
            data = f.read((128 << 20) + 1)
        content = unpack(data)
        if args.output is not None:
            with tempfile.TemporaryDirectory(dir=args.output.parent) as folder:
                part = Path(folder) / 'restored.ARW'
                with part.open('xb') as out:
                    if out.write(content) != len(content):
                        raise OSError('short write')
                    out.flush()
                    os.fsync(out.fileno())
                if part.read_bytes() != content:
                    raise OSError('output verification failed')
                os.link(part, args.output)
        print('Verified source SHA-256', sha256(content).hexdigest())
    except (OSError, IndexError, KeyError, ValueError, struct.error, zlib.error) as exc:
        parser.exit(1, f'arw2ref: {exc}\n')


if __name__ == '__main__':
    main()
