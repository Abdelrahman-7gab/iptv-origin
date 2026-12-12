#!/usr/bin/env python3
# IPTV Origin's own mark (an original drawing: a flat square, a white ring and its centre dot), drawn without any library, into every size the
# app and the webOS launcher use. Run: python3 -I tools/make-icons.py  (then splashbg.png -> jpg with sips)
import math, os, struct, sys, zlib
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
def clamp(v, a=0.0, b=1.0): return a if v < a else b if v > b else v
def mix(c1, c2, t): return tuple(c1[i] + (c2[i] - c1[i]) * t for i in range(3))
def sd_rbox(x, y, cx, cy, h, r):  # signed distance to a rounded square
    dx, dy = abs(x - cx) - (h - r), abs(y - cy) - (h - r)
    return math.hypot(max(dx, 0), max(dy, 0)) + min(max(dx, dy), 0) - r
def sd_seg(x, y, ax, ay, bx, by):
    vx, vy = bx - ax, by - ay; t = clamp(((x - ax) * vx + (y - ay) * vy) / (vx * vx + vy * vy))
    return math.hypot(x - ax - t * vx, y - ay - t * vy)
BG = (0xff, 0x6a, 0x2b)
def sample(x, y):  # flat: one colour, a white ring with a dot at its centre (an origin)
    if sd_rbox(x, y, .5, .5, .5, .23) > 0: return None
    r = math.hypot(x - .5, y - .5)
    return (255, 255, 255) if abs(r - .25) <= .055 or r <= .085 else BG
def mark(n, ss=4):
    px = []
    for j in range(n):
        row = []
        for i in range(n):
            acc = [0, 0, 0, 0]
            for a in range(ss):
                for b in range(ss):
                    c = sample((i + (a + .5) / ss) / n, (j + (b + .5) / ss) / n)
                    if c: acc[0] += c[0]; acc[1] += c[1]; acc[2] += c[2]; acc[3] += 1
            k = acc[3]; row.append((acc[0] // k, acc[1] // k, acc[2] // k, 255 * k // (ss * ss)) if k else (0, 0, 0, 0))
        px.append(row)
    return px
def canvas(w, h, top, bot):
    return [[tuple(int(top[c] + (bot[c] - top[c]) * j / max(1, h - 1)) for c in range(3)) + (255,) for i in range(w)] for j in range(h)]
def paste(dst, src, ox, oy):
    for j, row in enumerate(src):
        for i, (r, g, b, a) in enumerate(row):
            if a: R, G, B, _ = dst[oy + j][ox + i]; dst[oy + j][ox + i] = ((r * a + R * (255 - a)) // 255, (g * a + G * (255 - a)) // 255, (b * a + B * (255 - a)) // 255, 255)
def png(path, px):
    h, w = len(px), len(px[0]); raw = b''.join(b'\0' + bytes(v for p in row for v in p) for row in px)
    ch = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + ch(b'IDAT', zlib.compress(raw, 9)) + ch(b'IEND', b''))
    print(path, w, h)
for rel, n in (('assets/icon.png', 256), ('assets/logo.png', 512), ('assets/splashicon.png', 400), ('pkg/icon.png', 80), ('pkg/largeIcon.png', 130)):
    png(os.path.join(ROOT, rel), mark(n))
DARK, DEEP = (0x14, 0x10, 0x22), (0x06, 0x05, 0x0b)
bg = canvas(1920, 1080, DARK, DEEP); paste(bg, mark(320, 3), 800, 380); png(os.path.join(ROOT, 'pkg/bgImage.png'), bg)
rc = canvas(400, 350, DARK, DEEP); paste(rc, mark(180, 3), 110, 85); png(os.path.join(ROOT, 'pkg/imageForRecents.png'), rc)
png(os.path.join(sys.argv[1] if len(sys.argv) > 1 else ROOT, 'splashbg.png'), canvas(960, 540, DARK, DEEP))
# Android TV: launcher icons, the channel logo and the banner (the mark on the dark backdrop)
A = os.path.join(ROOT, 'androidtv/app/src/main/res')
for d, n in (('mipmap-xhdpi', 96), ('mipmap-xxhdpi', 144), ('mipmap-xxxhdpi', 192)):
    png(os.path.join(A, d, 'ic_launcher.png'), mark(n))
png(os.path.join(A, 'drawable-nodpi/channel_logo.png'), mark(320))
for d, w, h in (('drawable-xhdpi', 640, 360), ('drawable-xxhdpi', 960, 540)):
    b = canvas(w, h, DARK, DEEP); m = h * 2 // 3; paste(b, mark(m, 3), (w - m) // 2, (h - m) // 2); png(os.path.join(A, d, 'banner.png'), b)
# Android phone: adaptive icon (orange background, the white ring as the foreground and the themed icon), legacy icons, the splash mark
P = os.path.join(ROOT, 'android-phone/app/src/main/res')
def ring(n, k=2 / 3, ss=4):  # the white ring and dot alone, scaled to the adaptive icon's visible part
    px = []
    for j in range(n):
        row = []
        for i in range(n):
            a = 0
            for sa in range(ss):
                for sb in range(ss):
                    r = math.hypot((i + (sa + .5) / ss) / n - .5, (j + (sb + .5) / ss) / n - .5) / k
                    a += abs(r - .25) <= .055 or r <= .085
            row.append((255, 255, 255, 255 * a // (ss * ss)))
        px.append(row)
    return px
fg = ring(432); png(os.path.join(P, 'drawable-nodpi/ic_launcher_fg.png'), fg); png(os.path.join(P, 'drawable-nodpi/ic_launcher_mono.png'), fg)
for d, n in (('mipmap-mdpi', 48), ('mipmap-hdpi', 72), ('mipmap-xhdpi', 96), ('mipmap-xxhdpi', 144), ('mipmap-xxxhdpi', 192)):
    m = mark(n); png(os.path.join(P, d, 'ic_launcher.png'), m); png(os.path.join(P, d, 'ic_launcher_round.png'), m)
sp = [[(0, 0, 0, 0)] * 288 for _ in range(288)]; sm = mark(192); [sp[48 + j].__setitem__(slice(48, 240), sm[j]) for j in range(192)]; png(os.path.join(P, 'drawable-nodpi/splash_mark.png'), sp)
