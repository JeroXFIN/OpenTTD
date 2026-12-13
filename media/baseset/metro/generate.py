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


def roundel(size):
    """A round metro sign with an M on a blue field."""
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
    sprite(rows)


roundel(11)  # Badge: the underground button of the rail and road toolbars.
assert len(sprites) == 1

Path(__file__).resolve().parents[1].joinpath('metro.grf').write_bytes(b''.join(sprites) + b'\0\0')
