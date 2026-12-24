"""Knights of Britannia (packaging/windows/package_kob.sh): the launcher's icon and the window's,
made from the player's dump (sce_sys/icon0.png) when the folder is built. No game art is kept in
the repository. Standard library only: the MSYS2 Python has no Pillow.

usage: kob_icons.py <icon0.png> <launcher .ico> <window .bmp>"""
import struct
import sys
import zlib


def read_png(path):
    """8-bit RGB or RGBA, not interlaced (the PS4's icon0.png): width, height and RGBA rows."""
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('not a PNG file')
    pos, idat, header = 8, [], None
    while pos + 8 <= len(data):
        length, kind = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b'IHDR':
            header = struct.unpack('>IIBBBBB', body)
        elif kind == b'IDAT':
            idat.append(body)
        elif kind == b'IEND':
            break
    if not header:
        raise ValueError('PNG without a header')
    width, height, depth, color, _, _, interlace = header
    if depth != 8 or color not in (2, 6) or interlace:
        raise ValueError(f'unsupported PNG (depth {depth}, color type {color}, interlace {interlace})')
    step = 3 if color == 2 else 4
    raw = zlib.decompress(b''.join(idat))
    stride = width * step
    rows, previous = [], bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        kind, line = raw[start], bytearray(raw[start + 1:start + 1 + stride])
        if kind == 1:
            for i in range(step, stride):
                line[i] = (line[i] + line[i - step]) & 255
        elif kind == 2:
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 255
        elif kind == 3:
            for i in range(stride):
                left = line[i - step] if i >= step else 0
                line[i] = (line[i] + ((left + previous[i]) >> 1)) & 255
        elif kind == 4:
            for i in range(stride):
                left = line[i - step] if i >= step else 0
                up, corner = previous[i], previous[i - step] if i >= step else 0
                guess = left + up - corner
                pa, pb, pc = abs(guess - left), abs(guess - up), abs(guess - corner)
                line[i] = (line[i] + (left if pa <= pb and pa <= pc else up if pb <= pc else corner)) & 255
        elif kind:
            raise ValueError(f'bad PNG filter {kind}')
        rows.append(line)
        previous = line
    if step == 3:
        rgba = []
        for row in rows:
            out = bytearray(width * 4)
            out[0::4], out[1::4], out[2::4] = row[0::3], row[1::3], row[2::3]
            out[3::4] = b'\xff' * width
            rgba.append(out)
        rows = rgba
    return width, height, rows


def resize(width, height, rows, size):
    """Area average (alpha weighted) down to size x size."""
    out = []
    for y in range(size):
        y0 = y * height // size
        y1 = max(y0 + 1, (y + 1) * height // size)
        line = bytearray()
        for x in range(size):
            x0 = x * width // size
            x1 = max(x0 + 1, (x + 1) * width // size)
            red = green = blue = alpha = 0
            for row in rows[y0:y1]:
                for o in range(x0 * 4, x1 * 4, 4):
                    a = row[o + 3]
                    red += row[o] * a
                    green += row[o + 1] * a
                    blue += row[o + 2] * a
                    alpha += a
            count = (y1 - y0) * (x1 - x0)
            line += bytes((red // alpha, green // alpha, blue // alpha, alpha // count)) if alpha else bytes(4)
        out.append(line)
    return out


def bgra_bottom_up(rows):
    pixels = bytearray()
    for row in reversed(rows):
        swapped = bytearray(row)
        swapped[0::4], swapped[2::4] = row[2::4], row[0::4]
        pixels += swapped
    return pixels


def write_ico(path, images):
    """Each image as a 32-bit DIB (height doubled: colors, then an empty AND mask)."""
    entries, blobs, offset = [], [], 6 + 16 * len(images)
    for size, rows in images:
        blob = struct.pack('<IiiHHIIiiII', 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
        blob += bgra_bottom_up(rows) + bytes((size + 31) // 32 * 4 * size)
        entries.append(struct.pack('<BBBBHHII', size % 256, size % 256, 0, 0, 1, 32, len(blob), offset))
        blobs.append(blob)
        offset += len(blob)
    with open(path, 'wb') as file:
        file.write(struct.pack('<HHH', 0, 1, len(images)) + b''.join(entries) + b''.join(blobs))


def write_bmp(path, size, rows):
    """32-bit BMP with an alpha mask (BITMAPV4HEADER), as SDL loads it for the window."""
    pixels = bgra_bottom_up(rows)
    header = struct.pack('<IiiHHIIiiII', 108, size, size, 1, 32, 3, len(pixels), 2835, 2835, 0, 0)
    header += struct.pack('<IIIII', 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000, 0x73524742) + bytes(48)
    offset = 14 + len(header)
    with open(path, 'wb') as file:
        file.write(struct.pack('<2sIHHI', b'BM', offset + len(pixels), 0, 0, offset) + header + pixels)


def main():
    source, ico, bmp = sys.argv[1:4]
    width, height, rows = read_png(source)
    write_ico(ico, [(size, resize(width, height, rows, size)) for size in (256, 48, 32, 16)])
    write_bmp(bmp, 64, resize(width, height, rows, 64))


if __name__ == '__main__':
    main()
