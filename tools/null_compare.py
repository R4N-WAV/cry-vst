"""Null comparison of two float WAV renders (same length/alignment).

python3 tools/null_compare.py reference.wav candidate.wav [--skip seconds]
Prints the residual RMS relative to the reference RMS and the residual peak
relative to the reference peak, per channel and overall.
"""
import struct, sys
import numpy as np


def read_wav(path):
    with open(path, 'rb') as f:
        data = f.read()
    assert data[:4] == b'RIFF' and data[8:12] == b'WAVE', path
    pos, fmt, raw = 12, None, None
    while pos + 8 <= len(data):
        cid, size = data[pos:pos + 4], struct.unpack('<I', data[pos + 4:pos + 8])[0]
        body = data[pos + 8:pos + 8 + size]
        if cid == b'fmt ':
            tag, ch, rate, _, _, bits = struct.unpack('<HHIIHH', body[:16])
            if tag == 0xFFFE:
                tag = struct.unpack('<H', body[24:26])[0]
            fmt = (tag, ch, rate, bits)
        elif cid == b'data':
            raw = body
        pos += 8 + size + (size & 1)
    tag, ch, rate, bits = fmt
    if tag == 3:
        x = np.frombuffer(raw, dtype='<f4' if bits == 32 else '<f8').astype(np.float64)
    elif bits == 16:
        x = np.frombuffer(raw, dtype='<i2') / 32768.0
    elif bits == 24:
        b = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3).astype(np.int32)
        v = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
        x = np.where(v >= 1 << 23, v - (1 << 24), v) / float(1 << 23)
    else:
        x = np.frombuffer(raw, dtype='<i4') / 2147483648.0
    return x.reshape(-1, ch), rate


def db(v):
    return 20 * np.log10(max(v, 1e-30))


def main():
    a, ra = read_wav(sys.argv[1])
    b, rb = read_wav(sys.argv[2])
    skip = 0.0
    if '--skip' in sys.argv:
        skip = float(sys.argv[sys.argv.index('--skip') + 1])
    n = min(len(a), len(b))
    s = int(skip * ra)
    a, b = a[s:n], b[s:n]
    d = a - b
    out = []
    for c in range(a.shape[1]):
        out.append(f"ch{c}: rms {db(np.sqrt(np.mean(d[:, c]**2)) / max(np.sqrt(np.mean(a[:, c]**2)), 1e-30)):.1f} dB, "
                   f"peak {db(np.max(np.abs(d[:, c])) / max(np.max(np.abs(a[:, c])), 1e-30)):.1f} dB")
    print("null " + " | ".join(out))


if __name__ == '__main__':
    main()
