"""Draws the VHS logos of the core: src/assets/header.png (name) and pad.png (cassette)."""
from PIL import Image, ImageDraw
K = 8
def out(im, size, fn):
    m = im.resize(size, Image.BOX).point(lambda v: 255 if v > 127 else 0)
    o = Image.new('RGBA', size, (0, 0, 0, 0)); o.paste((0, 0, 0, 255), (0, 0), m); o.save(fn)
def canvas(w, h):
    im = Image.new('L', (w * K, h * K), 0); d = ImageDraw.Draw(im)
    return im, lambda pts, f=255: d.polygon([(x * K, y * K) for x, y in pts], fill=f), d
# name: heavy V, H, S joined at the top
im, p, d = canvas(112, 24)
p([(0, 0), (12, 0), (20, 15), (28, 0), (40, 0), (25, 24), (15, 24)])
p([(40, 0), (52, 0), (52, 24), (40, 24)]); p([(60, 0), (72, 0), (72, 24), (60, 24)]); p([(40, 9), (72, 9), (72, 15), (40, 15)])
p([(38, 0), (41, 0), (41, 6), (36.2, 6)], 0); p([(38, 0), (40, 0), (40, 24), (38, 24)], 0)
p([(80, 0), (111, 0), (108, 6), (88, 6), (87, 8), (87, 9), (105, 9), (110, 13), (110, 18), (104, 24), (74, 24), (77, 18), (97, 18), (98, 16), (97, 15), (80, 15), (75, 11), (75, 5)])
out(im, (112, 24), 'src/assets/header.png')
# cassette
im, p, d = canvas(56, 32)
R = lambda a, b, c, e, f, r=0: d.rounded_rectangle([a * K, b * K, c * K - 1, e * K - 1], r * K, fill=f)
C = lambda x, y, r, f: d.ellipse([(x - r) * K, (y - r) * K, (x + r) * K - 1, (y + r) * K - 1], fill=f)
R(1, 2, 55, 30, 255, 3)
R(6, 5, 50, 10, 0); R(8, 7, 48, 8, 255)
R(6, 13, 50, 25, 0, 2); R(22, 13, 34, 25, 255); R(24, 15, 32, 23, 0)
for x in (14, 42):
    C(x, 19, 5, 255); C(x, 19, 2.5, 0)
    for a, b in ((0, -2.5), (0, 2.5), (-2.5, 0), (2.5, 0)): R(x + a - .5, 19 + b - .5, x + a + .5, 19 + b + .5, 255)
R(14, 28, 18, 30, 0); R(38, 28, 42, 30, 0)
out(im, (56, 32), 'src/assets/pad.png')
