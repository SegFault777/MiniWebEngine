#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Image decoder regression test: generates PNG/BMP/GIF/JPEG files with Pillow, decodes them with
src/mwe_img.h (tests/img/dec.c) and compares every pixel with Pillow's own decoding.
Lossless formats must match exactly; JPEG must stay within +-4 per channel (mean < 0.5).
Progressive JPEG (v0.14) is decoded and compared the same way. Run: python3 tests/img/run.py  (needs Pillow, a C compiler)."""
import os, subprocess, sys, tempfile, zlib, struct, random
from PIL import Image

here = os.path.dirname(os.path.abspath(__file__))
tmp = tempfile.mkdtemp()
exe = os.path.join(tmp, 'dec')
subprocess.check_call(['cc', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-o', exe, os.path.join(here, 'dec.c')])
random.seed(3)

def noise(w, h):
    im = Image.new('RGB', (w, h)); px = []
    for y in range(h):
        for x in range(w):
            px.append(((x * 7 + y * 3) % 256, (x * 2 + y * 11) % 256, (x * y + random.randint(0, 40)) % 256))
    im.putdata(px); return im

def smooth(w, h):
    im = Image.new('RGB', (w, h)); px = im.load()
    for y in range(h):
        for x in range(w):
            px[x, y] = (255 * x // w, 255 * y // h, 128 + 63 * ((x // 16 + y // 16) % 2))
    return im

def adam7(path, im):
    w, h = im.size; px = im.load(); raw = b''
    xs = [0,4,0,2,0,1,0]; ys = [0,0,4,0,2,0,1]; dx = [8,8,4,4,2,2,1]; dy = [8,8,8,4,4,2,2]
    for p in range(7):
        pw = (w - xs[p] + dx[p] - 1) // dx[p]; ph = (h - ys[p] + dy[p] - 1) // dy[p]
        if pw <= 0 or ph <= 0: continue
        prev = bytes(pw * 3)
        for yy in range(ph):
            row = bytearray()
            for xx in range(pw): row += bytes(px[xs[p] + xx * dx[p], ys[p] + yy * dy[p]])
            ft = (yy + p) % 5; out = bytearray()
            for i, v in enumerate(row):
                a = row[i-3] if i >= 3 else 0; b = prev[i]; c = prev[i-3] if i >= 3 else 0
                if ft == 0: x = v
                elif ft == 1: x = v - a
                elif ft == 2: x = v - b
                elif ft == 3: x = v - ((a + b) >> 1)
                else:
                    pp = a + b - c; pa = abs(pp-a); pb = abs(pp-b); pc = abs(pp-c)
                    x = v - (a if pa <= pb and pa <= pc else (b if pb <= pc else c))
                out.append(x & 255)
            raw += bytes([ft]) + bytes(out); prev = bytes(row)
    def ch(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 1)) + ch(b'IDAT', zlib.compress(raw)) + ch(b'IEND', b''))

base = noise(67, 45); sm = smooth(131, 97)
cases = []   # (name, tolerance_max, tolerance_mean)
def save(name, im, tol=(0, 0), **kw):
    im.save(os.path.join(tmp, name), **kw); cases.append((name, tol))
a = base.convert('RGBA'); a.putalpha(Image.linear_gradient('L').resize(base.size))
save('rgb.png', base); save('rgba.png', a); save('gray.png', base.convert('L')); save('la.png', base.convert('LA'))
save('pal.png', base.convert('P', palette=Image.ADAPTIVE, colors=40))
save('pal_trans.png', base.convert('P', palette=Image.ADAPTIVE, colors=16), transparency=3)
save('bw.png', base.convert('1')); save('stored.png', base, compress_level=0)
save('rgb.bmp', base); save('pal.bmp', base.convert('P', palette=Image.ADAPTIVE, colors=200)); save('bw.bmp', base.convert('1')); save('gray.bmp', base.convert('L'))
save('a.gif', base.convert('P', palette=Image.ADAPTIVE, colors=64)); save('i.gif', base.convert('P', palette=Image.ADAPTIVE, colors=128), interlace=True)
save('t.gif', base.convert('P', palette=Image.ADAPTIVE, colors=8), transparency=2)
adam7(os.path.join(tmp, 'adam7.png'), base); cases.append(('adam7.png', (0, 0)))
for n, sub in (('s444.jpg', 0), ('s420.jpg', 2), ('s422.jpg', 1)): save(n, sm, (4, 0.5), quality=92, subsampling=sub)
save('sg.jpg', sm.convert('L'), (4, 0.5), quality=92)
save('big.jpg', smooth(300, 200), (4, 0.5), quality=80, subsampling=2)
for n, sub in (('p444.jpg', 0), ('p420.jpg', 2), ('p422.jpg', 1)): save(n, sm, (4, 0.5), quality=88, subsampling=sub, progressive=True)
save('pg.jpg', sm.convert('L'), (4, 0.5), quality=90, progressive=True)
save('pbig.jpg', smooth(300, 200), (4, 0.5), quality=75, subsampling=2, progressive=True, optimize=True)
save('pnoise.jpg', noise(67, 45), (6, 1.0), quality=95, progressive=True)
save('podd.jpg', smooth(17, 9), (4, 0.5), quality=85, subsampling=2, progressive=True)
save('prst.jpg', sm, (4, 0.5), quality=85, subsampling=2, progressive=True, restart_marker_blocks=3)

# ---- WebP lossless (v0.13): exact match with Pillow/libwebp. Several encoder configurations exercise predictor, cross-colour,
# subtract-green, colour-indexing (palette) transforms, the colour cache, backward references and meta prefix codes.
def webp(name, im, **kw):
    im.save(os.path.join(tmp, name), 'WEBP', lossless=True, **kw)
    cases.append((name, (0, 0)))
random.seed(11)
webp('ll_rgb.webp', smooth(97, 61), quality=100, method=6)
webp('ll_rgb_fast.webp', smooth(64, 64), quality=0, method=0)
webp('ll_noise.webp', noise(120, 90), quality=90, method=4)
rgba = Image.new('RGBA', (70, 50)); rp = rgba.load()
for y in range(50):
    for x in range(70): rp[x, y] = ((x * 3) % 256, (y * 5) % 256, (x * y) % 256, 255 if (x // 7 + y // 7) % 2 else (x * 3) % 256)
webp('ll_rgba.webp', rgba, quality=100, method=5)
pal = Image.new('P', (50, 40)); pal.putpalette([c for i in range(16) for c in (i * 15, 255 - i * 10, (i * 37) % 256)]); pal.putdata([((x // 3) + (y // 4)) % 16 for y in range(40) for x in range(50)])
webp('ll_pal16.webp', pal.convert('RGB'), quality=100, method=6)
pal2 = Image.new('P', (33, 17)); pal2.putpalette([0, 0, 0, 255, 255, 255]); pal2.putdata([(x + y) % 2 for y in range(17) for x in range(33)])
webp('ll_pal2.webp', pal2.convert('RGB'), quality=100)
webp('ll_tiny.webp', Image.new('RGBA', (1, 1), (10, 20, 30, 40)))
big = smooth(400, 300); webp('ll_big.webp', big, quality=75, method=3)
import io
buf = io.BytesIO(); Image.new('RGB', (32, 32), (200, 30, 60)).save(buf, 'WEBP', lossless=True); open(os.path.join(tmp, 'll_flat.webp'), 'wb').write(buf.getvalue()); cases.append(('ll_flat.webp', (0, 0)))

# ---- WebP lossy (v0.14, work in progress): exact match with libwebp (as decoded by Pillow). Fancy upsampling, loop filter, all intra modes.
import math
def wl(name, im, **kw):
    im.save(os.path.join(tmp, name), 'WEBP', **kw)
    cases.append((name, (0, 0)))
random.seed(21)
_n = noise(80, 64); wl('lossy_noise75.webp', _n, quality=75)
wl('lossy_noise30.webp', _n, quality=30, method=6)
_s = Image.new('RGB', (130, 97)); _p = _s.load()
for _y in range(97):
    for _x in range(130): _p[_x, _y] = (int(128 + 100 * math.sin(_x / 9)), int(128 + 100 * math.cos(_y / 7)), (_x * _y) % 256)
wl('lossy_smooth85.webp', _s, quality=85)
wl('lossy_smooth10.webp', _s, quality=10)
wl('lossy_big.webp', smooth(400, 300), quality=60)
wl('lossy_tiny.webp', Image.new('RGB', (1, 1), (9, 99, 199)), quality=80)
wl('lossy_odd.webp', smooth(17, 33), quality=70)
_a = _s.convert('RGBA'); _ap = _a.load()
for _y in range(97):
    for _x in range(130): _ap[_x, _y] = _ap[_x, _y][:3] + ((_x * 2) % 256,)
wl('lossy_alpha.webp', _a, quality=80)

fail = 0
env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0')
for name, (tmax, tmean) in cases:
    r = subprocess.run([exe, os.path.join(tmp, name), os.path.join(tmp, 'o.raw')], capture_output=True, text=True)
    first = r.stdout.split('\n')[0]
    if not first.startswith('OK'): print('FAIL', name, first); fail += 1; continue
    got = open(os.path.join(tmp, 'o.raw'), 'rb').read()
    ref = Image.open(os.path.join(tmp, name)).convert('RGBA'); exp = ref.tobytes()
    gb = bytearray(len(got))
    for i in range(0, len(got), 4): gb[i], gb[i+1], gb[i+2], gb[i+3] = got[i+2], got[i+1], got[i], got[i+3]
    mx = tot = n = 0
    for k in range(0, len(exp), 4):
        if exp[k+3] == 0 and gb[k+3] == 0: continue          # RGB of fully transparent pixels is not defined
        for c in range(4):
            d = abs(gb[k+c] - exp[k+c]); mx = max(mx, d); tot += d; n += 1
    mean = tot / max(n, 1)
    ok = mx <= tmax and mean <= (tmean if tmean else 0)
    print('%-12s max=%d mean=%.3f %s' % (name, mx, mean, 'ok' if ok else 'FAIL'))
    fail += 0 if ok else 1

# ---- animation (v0.14): every frame of animated GIF / WebP, composited like a browser (transparent background)
def run_anim(path):
    r = subprocess.run([exe, path, os.path.join(tmp, 'o.raw'), 'anim'], capture_output=True, text=True, env=env)
    lines = r.stdout.split('\n')
    if not lines[0].startswith('OK'): return None, lines[0], None
    fr = lines[1].split(); nf = int(fr[1]); plays = int(fr[3]); dl = [int(v) for v in fr[4:4 + nf]]
    raw = open(os.path.join(tmp, 'o.raw'), 'rb').read(); w, h = int(lines[0].split()[2]), int(lines[0].split()[3])
    fsz = w * h * 4
    frames = []
    for f in range(nf):
        g = raw[f * fsz:(f + 1) * fsz]; gb = bytearray(fsz)
        for i in range(0, fsz, 4): gb[i], gb[i+1], gb[i+2], gb[i+3] = g[i+2], g[i+1], g[i], g[i+3]
        frames.append(bytes(gb))
    return frames, (plays, dl), None
def cmp_rgba(got, exp, tmax=0, tmean=0.0):
    mx = tot = n = 0
    for k in range(0, len(exp), 4):
        if exp[k+3] == 0 and got[k+3] == 0: continue
        for c in range(4):
            d = abs(got[k+c] - exp[k+c]); mx = max(mx, d); tot += d; n += 1
    return mx, tot / max(n, 1), mx <= tmax and tot / max(n, 1) <= tmean
def pillow_frames(path):
    im = Image.open(path); out = []
    for i in range(im.n_frames): im.seek(i); out.append(im.convert('RGBA').tobytes())
    return out
def check_anim(label, path, exp_frames, tmax=0, tmean=0.0, delays=None, plays=None):
    global fail
    frames, meta, _ = run_anim(path)
    if frames is None: print('FAIL', label, meta); fail += 1; return
    good = len(frames) == len(exp_frames); worst = 0
    if good:
        for a, b in zip(frames, exp_frames):
            mx, mean, ok1 = cmp_rgba(a, b, tmax, tmean); worst = max(worst, mx); good = good and ok1
    if delays is not None and meta[1] != delays: good = False; print('   delays', meta[1], 'expected', delays)
    if plays is not None and meta[0] != plays: good = False; print('   plays', meta[0], 'expected', plays)
    print('%-14s frames=%d/%d max=%d %s' % (label, len(frames), len(exp_frames), worst, 'ok' if good else 'FAIL')); fail += 0 if good else 1

def box_frames(n, size=(48, 36), alpha=False):
    fr = []
    for i in range(n):
        im = Image.new('RGBA' if alpha else 'RGB', size, (0, 0, 0, 0) if alpha else (20, 30, 90))
        px = im.load()
        for y in range(size[1]):
            for x in range(size[0]):
                if abs(x - (6 + i * 7)) < 6 and abs(y - (8 + i * 4)) < 6: px[x, y] = (230, 40 + i * 30, 60, 255) if alpha else (230, 40 + i * 30, 60)
        fr.append(im)
    return fr
# animated GIFs written by Pillow (delta frames, transparency): same frames as Pillow reads them
fa = box_frames(5)
p1 = os.path.join(tmp, 'anim1.gif'); fa[0].save(p1, save_all=True, append_images=fa[1:], duration=[100, 200, 150, 80, 300], loop=0)
check_anim('anim1.gif', p1, pillow_frames(p1), delays=[100, 200, 150, 80, 300], plays=0)

p2 = os.path.join(tmp, 'anim2.gif'); fa[0].save(p2, save_all=True, append_images=fa[1:3], duration=40, loop=3, disposal=1)
check_anim('anim2.gif', p2, pillow_frames(p2), delays=[40, 40, 40], plays=4)
p3 = os.path.join(tmp, 'anim3.gif'); fa[0].save(p3, save_all=True, append_images=fa[1:3], duration=0)   # no loop extension: one play; 0 ms -> 100
check_anim('anim3.gif', p3, pillow_frames(p3), delays=[100, 100, 100], plays=1)
# hand-built GIF: local palettes, interlace, transparency and all disposal methods against a reference compositor (spec / browser semantics)
def lzw_literal(idx):
    clear, eoi = 256, 257; acc = nb = 0; out = bytearray()
    def put(code):
        nonlocal acc, nb
        acc |= code << nb; nb += 9
        while nb >= 8: out.append(acc & 255); acc >>= 8; nb -= 8
    put(clear); cnt = 0
    for v in idx:
        put(v); cnt += 1
        if cnt >= 250: put(clear); cnt = 0
    put(eoi)
    if nb: out.append(acc & 255)
    return bytes(out)
def sub(b): return b''.join(bytes([len(b[i:i+255])]) + b[i:i+255] for i in range(0, len(b), 255)) + b'\x00'
def build_gif(W, H, pal, frames, loop=None):
    o = bytearray(b'GIF89a' + W.to_bytes(2, 'little') + H.to_bytes(2, 'little') + bytes([0xF7, 0, 0])) + bytes(pal)
    if loop is not None: o += b'\x21\xff\x0bNETSCAPE2.0\x03\x01' + loop.to_bytes(2, 'little') + b'\x00'
    for f in frames:
        o += b'\x21\xf9\x04' + bytes([(f['disp'] << 2) | (1 if f.get('trans') is not None else 0)]) + f['delay'].to_bytes(2, 'little') + bytes([f.get('trans') or 0]) + b'\x00'
        o += b'\x2c' + f['x'].to_bytes(2, 'little') + f['y'].to_bytes(2, 'little') + f['w'].to_bytes(2, 'little') + f['h'].to_bytes(2, 'little')
        lp = f.get('lpal'); il = f.get('interlace')
        o += bytes([(0x80 | 7 if lp else 0) | (0x40 if il else 0)])
        if lp: o += bytes(lp)
        rows = f['pix']                                   # list of rows of palette indices
        order = list(range(f['h']))
        if il: order = list(range(0, f['h'], 8)) + list(range(4, f['h'], 8)) + list(range(2, f['h'], 4)) + list(range(1, f['h'], 2))
        flat = [v for r in order for v in rows[r]]
        o += b'\x08' + sub(lzw_literal(flat))
    return bytes(o + b'\x3b')
def ref_composite(W, H, pal, frames):
    canvas = [(0, 0, 0, 0)] * (W * H); out = []; snap = None; prev = None
    for f in frames:
        if prev:
            if prev['disp'] == 2:
                for y in range(prev['y'], prev['y'] + prev['h']):
                    for x in range(prev['x'], prev['x'] + prev['w']): canvas[y * W + x] = (0, 0, 0, 0)
            elif prev['disp'] == 3 and snap is not None: canvas = list(snap)
        if f['disp'] == 3: snap = list(canvas)
        pl = f.get('lpal') or pal
        for y in range(f['h']):
            for x in range(f['w']):
                v = f['pix'][y][x]
                if v != f.get('trans'): canvas[(f['y'] + y) * W + f['x'] + x] = (pl[v*3], pl[v*3+1], pl[v*3+2], 255)
        out.append(b''.join(bytes(c) for c in canvas)); prev = f
    return out
W_, H_ = 20, 14
pal = [0] * 768
for i in range(256): pal[i*3:i*3+3] = [(i * 37) % 256, (i * 91) % 256, (i * 13) % 256]
lpal = [0] * 768
for i in range(256): lpal[i*3:i*3+3] = [255 - (i * 5) % 256, (i * 3) % 256, 200]
def rect(w, h, base): return [[(base + x * 3 + y * 7) % 200 + 1 for x in range(w)] for y in range(h)]
hand = [dict(x=0, y=0, w=20, h=14, pix=rect(20, 14, 1), disp=1, delay=5),
        dict(x=3, y=2, w=8, h=6, pix=rect(8, 6, 50), disp=2, delay=20, trans=51),     # then cleared to transparent
        dict(x=10, y=5, w=9, h=8, pix=rect(9, 8, 90), disp=3, delay=7, lpal=lpal),    # then the canvas before it comes back
        dict(x=1, y=1, w=6, h=11, pix=rect(6, 11, 120), disp=0, delay=30, interlace=True),
        dict(x=0, y=0, w=20, h=14, pix=rect(20, 14, 77), disp=1, delay=1, trans=77)]
pg = os.path.join(tmp, 'hand.gif'); open(pg, 'wb').write(build_gif(W_, H_, pal, hand, loop=0))
check_anim('hand.gif', pg, ref_composite(W_, H_, pal, hand), delays=[50, 200, 70, 300, 100], plays=0)

# animated WebP: exact match with libwebp's animation decoder (Pillow). Pillow's encoder picks sub-rectangles, blend and dispose methods itself.
fb = box_frames(6, (50, 40), alpha=True)
q1 = os.path.join(tmp, 'anim_ll.webp'); fb[0].save(q1, save_all=True, append_images=fb[1:], duration=[50, 60, 70, 80, 90, 100], lossless=True, loop=2, minimize_size=True)
check_anim('anim_ll.webp', q1, pillow_frames(q1), plays=2)
q2 = os.path.join(tmp, 'anim_ly.webp'); fb[0].save(q2, save_all=True, append_images=fb[1:], duration=120, quality=70, loop=0)
check_anim('anim_ly.webp', q2, pillow_frames(q2), plays=0, delays=[120] * 6)
fc = box_frames(5, (64, 48), alpha=False)
q3 = os.path.join(tmp, 'anim_rgb.webp'); fc[0].save(q3, save_all=True, append_images=fc[1:], duration=33, lossless=True, kmin=0, kmax=0)
check_anim('anim_rgb.webp', q3, pillow_frames(q3))
q4 = os.path.join(tmp, 'anim_mix.webp'); fb[0].save(q4, save_all=True, append_images=fb[1:], duration=40, lossless=False, quality=85, allow_mixed=True, method=2)
check_anim('anim_mix.webp', q4, pillow_frames(q4))

# semi-transparent overlays: exercises the non-premultiplied blend
fd = []
for i in range(5):
    im = Image.new('RGBA', (40, 30), (0, 0, 0, 0)); px = im.load()
    for y in range(30):
        for x in range(40):
            if (x - 8 - i * 5) ** 2 + (y - 14) ** 2 < 90: px[x, y] = (250 - i * 40, 60 + i * 30, 120, 60 + i * 40)
    fd.append(im)
q5 = os.path.join(tmp, 'anim_semi.webp'); fd[0].save(q5, save_all=True, append_images=fd[1:], duration=50, lossless=True, minimize_size=True)
check_anim('anim_semi.webp', q5, pillow_frames(q5))
sys.exit(1 if fail else 0)
