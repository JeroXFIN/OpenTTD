"""Generate the metro sprites in the DOS palette, using only Python 3."""
from pathlib import Path
from struct import pack

sprites = []


def sprite(rows, left=0, top=0):
    """Container v1, indexed transparency, literal runs of up to 127 bytes."""
    pixels = b''.join(bytes(row) for row in rows)
    width = len(rows[0])
    assert len(pixels) == width * len(rows)
    data = pack('<HBBHhh', len(pixels) + 8, 1, len(rows), width, left, top)
    for i in range(0, len(pixels), 127):
        run = pixels[i:i + 127]
        data += bytes([len(run)]) + run
    sprites.append(data)


def tile(pixel):
    """Sample an isometric diamond in local 32 x 32 coordinates."""
    rows = []
    for y in range(32):
        row = []
        for x in range(-32, 32):
            u, v = (2*y - x) // 2, (2*y + x + 1) // 2
            row.append(pixel(u, v) if 0 <= u < 32 and 0 <= v < 32 else 0)
        rows.append(row)
    sprite(rows, -32)


def block(u, v, shape):
    if shape == 1 and u < 15 and v < 16:
        return 16
    if shape == 2 and v > 20:
        return 16
    if 3 <= u < 29 and 3 <= v < 29:
        if min(u, v) == 3:
            return 18
        if max(u, v) > 26:
            return 3
        if shape == 0 and 9 < u < 22 and 9 < v < 22:
            return 16
        return 17
    return 16


def street(u, v, bits):
    # RoadBit order NW, SW, SE, NE.
    d = min([max(abs(a-16), b-16) for i, (a, b) in enumerate(
        [(u, v), (v, 32-u), (u, 32-v), (v, u)]) if bits & (1 << i)] + [32])
    return 19 if d < 6 else 17 if d < 8 else 16


def section(u, v, track):
    # Return the signed transverse distance and the distance along the line.
    return [(v-16, u), (u-16, v), (u+v-16, u-v),
            (u+v-48, u-v), (u-v-16, u+v), (u-v+16, u+v)][track]


def line(u, v, track, layer):
    across, along = section(u, v, track)
    d = abs(across)
    if layer == 'surface':
        return 18 if d <= 3 else 0
    if layer == 'overview':
        return 151 if d <= 6 else 1 if d <= 10 else 0
    if layer == 'bed':
        if d > 10:
            return 0
        if d >= 9:
            return 1
        if d >= 7:
            return 151 if along % 16 < 4 else 149
        return 2
    if layer == 'rails':
        if d == 3:
            return 15
        if d == 4:
            return 19
        return 6 if d < 6 and along % 4 < 2 else 0
    if layer == 'reserved':
        return 50 if d <= 1 else 0
    if layer == 'ghost':
        return 102 if d <= 5 else 103 if d <= 7 else 0
    if layer == 'platform':
        if d < 6:
            return 0
        if d == 6:
            return 1
        if d <= 8:
            return 50 if along % 8 else 64
        if d >= 14:
            return 146 if d == 14 else 150
        return 19 if along % 8 == 0 else (23 if across < 0 else 21)


def ramp(u, v, direction):
    d, along = section(u, v, direction % 2)
    if direction in (0, 3):
        along = 31 - along
    if 9 <= abs(d) <= 13:
        return 1 if abs(d) == 13 else (50 if (along + d) % 8 < 4 else 3)
    return 52 if abs(d) < 6 and (along + abs(d)) % 16 < 4 else 0


def roundel(size, post=0):
    rows = []
    for y in range(size):
        row = []
        for x in range(size):
            a, b = abs(2*x-size+1), 2*y-size+1
            r = a*a + b*b
            ink = 0
            if r < size**2:
                ink = 1 if r >= (size-2)**2 else 15 if r >= (size-4)**2 else 155
                if a <= size*.5 and abs(b) <= size*.4 and (a > size*.29 or abs(b + a - size*.09) < size*.14):
                    ink = 15
            row.append(ink)
        rows.append(row)
    for i in range(post):
        row = [0]*size
        row[size//2-1:size//2+2] = [1, 22, 3]
        rows.append(row)
    sprite(rows, -(size//2) if post else 0, -len(rows) if post else 0)


tile(lambda u, v: 17 if u < 2 and v < 2 else 16)
tile(lambda u, v: 154 if (u-v) % 29 else 155)
for shape in range(3):
    tile(lambda u, v: block(u, v, shape))
for bits in range(16):
    tile(lambda u, v: street(u, v, bits))
for layer in ('surface', 'bed', 'rails', 'reserved', 'overview', 'ghost', 'platform'):
    for track in range(2 if layer == 'platform' else 6):
        tile(lambda u, v: line(u, v, track, layer))
for direction in range(4):
    tile(lambda u, v: ramp(u, v, direction))
roundel(17, 11)
roundel(21)
# Socket lights at open ends, in DiagDirection order.
for cx, cy in [(3, 16), (16, 28), (28, 16), (16, 3)]:
    tile(lambda u, v: 15 if abs(cx-u)+abs(cy-v) < 4 else
         148 if abs(cx-u)+abs(cy-v) < 6 else 0)
for colour in (180, 206):
    sprite([[1, 1, 1, 1, 1], [1, colour, colour, colour, 1],
            [1, colour, 15, colour, 1], [1, colour, colour, colour, 1],
            [1, 1, 1, 1, 1]], -2, -16)
# Portal tool: a masonry arch, black bore and twin rails.
rows = []
for y in range(20):
    row = []
    for x in range(-11, 12):
        r = x*x + max(0, 10-y)**2
        c = 0 if r > 110 else 1 if r > 94 else 22 if r > 72 else 17 if r > 53 else 1
        if y > 12 and abs(x) == 2+(y-12)//2:
            c = 15
        if 7 <= abs(x) <= 9 and y >= 11:
            c = 50 if (x+y) % 6 < 3 else 2
        row.append(c)
    rows.append(row)
sprite(rows)
assert len(sprites) == 72
Path(__file__).resolve().parents[1].joinpath('metro.grf').write_bytes(b''.join(sprites) + b'\0\0')
