# Build step 1: layers, small-size renders, vector traces. Writes brand/assets.json.
# Every raster pixel comes from the approved art on int/v1 (AppIcon.icon/Assets/magican.png,
# product_logo.svg's embedded 1024 PNG, and the shipped product_logo_*.png set).
import numpy as np, json, base64, io, subprocess, math, os
from PIL import Image, ImageDraw, ImageFilter
D = '/private/tmp/claude-502/-Volumes-SSD1-magican-browser/a4116e3c-c6a7-404f-95bf-960e2568b0c7/scratchpad/brand/'
OUT = D + 'out/'; os.makedirs(OUT, exist_ok=True)
A = {}

def b64(im, fmt='PNG', **kw):
    buf = io.BytesIO(); im.save(buf, fmt, **kw)
    mime = 'image/png' if fmt == 'PNG' else 'image/webp'
    return f'data:{mime};base64,' + base64.b64encode(buf.getvalue()).decode()

def b64file(p):
    return 'data:image/png;base64,' + base64.b64encode(open(p, 'rb').read()).decode()

def resize_pm(im, size):
    return im.convert('RGBa').resize(size, Image.LANCZOS).convert('RGBA')

src = np.array(Image.open(D + 'appicon_magican.png').convert('RGB')).astype(float)
keyed = np.array(Image.open(D + 'char_keyed.png'))
H, W = keyed.shape[:2]
X, Y = np.meshgrid(np.arange(W), np.arange(H))
alpha = keyed[..., 3] > 0
inBall = ((X - 700) ** 2 + (Y - 287) ** 2) < 75 ** 2
ball = inBall & alpha
lines = (X >= 740) & (Y < 330) & ~inBall & alpha

# --- background gradient of the approved tile (vertical only) ---
coef = np.load(D + 'bg_coef.npy')
def B(y): return [float(np.clip(np.polyval(coef[c], y), 0, 255)) for c in range(3)]
A['tileStops'] = [[round(t, 3), '#%02x%02x%02x' % tuple(int(round(v)) for v in B(t * 1023))] for t in (0, .25, .5, .75, 1)]

# --- animation layers (cropped, positioned in 1024 art space) ---
def layer(mask, name, scale=0.75, webp=True):
    L = keyed.copy(); L[..., 3] = np.where(mask, L[..., 3], 0)
    ys, xs = np.where(L[..., 3] > 0)
    x0, x1, y0, y1 = xs.min() - 2, xs.max() + 3, ys.min() - 2, ys.max() + 3
    im = Image.fromarray(L[y0:y1, x0:x1], 'RGBA')
    w, h = im.size
    im2 = resize_pm(im, (max(1, round(w * scale)), max(1, round(h * scale))))
    uri = b64(im2, 'WEBP', quality=92, method=6, alpha_quality=100) if webp else b64(im2)
    A.setdefault('layers', {})[name] = {'x': int(x0), 'y': int(y0), 'w': int(w), 'h': int(h), 'uri': uri}
    return im
star = alpha & ~ball & ~lines
layer(star, 'star', 0.75)
layer(ball, 'orb', 0.75)
lab_lines = []
# split the three lines by their known centroids
cents = [(780, 159), (825, 206), (840, 279)]
d = np.stack([np.hypot(X - cx, Y - cy) for cx, cy in cents])
which = d.argmin(0)
for i in range(3):
    layer(lines & (which == i), f'line{i+1}', 0.75)
A['lineDirs'] = []
for cx, cy in cents:
    vx, vy = cx - 697.5, cy - 286.5; n = math.hypot(vx, vy); A['lineDirs'].append([round(vx / n, 3), round(vy / n, 3)])

# --- fidelity check: rebuild (gradient tile + keyed layers) vs the approved full-bleed art ---
bg = np.zeros((H, W, 3))
for y in range(H): bg[y] = B(y)
ka = keyed[..., 3:4] / 255.0
re = keyed[..., :3] * ka + bg * (1 - ka)
inside = np.ones((H, W), bool)
for cx, cy in [(0, 0), (W, 0), (0, H), (W, H)]:
    inside &= (np.abs(X - cx) + np.abs(Y - cy)) >= 300
err = np.abs(re - src)[inside]
A['fidelity'] = {'mean': round(float(err.mean()), 2), 'p99': round(float(np.percentile(err, 99)), 1), 'max': round(float(err.max()), 1)}
print('fidelity', A['fidelity'])

# --- shipped sizes, embedded as-is ---
ship = {
    16: 'product_logo_16.png', 24: 'product_logo_24.png', 32: 'default_100_percent_chromium_product_logo_32.png',
    48: 'product_logo_48.png', 64: 'product_logo_64.png', 128: 'product_logo_128.png', 256: 'product_logo_256.png',
    1024: 'logo1024.png', '22mono': 'product_logo_22_mono.png', 'name22': 'name22.png', 'name22w': 'name22_white.png', 'name44': 'name44.png'}
A['shipped'] = {str(k): b64file(D + v) for k, v in ship.items()}
# 22 colour is not shipped; derive it the same way the set was made (Lanczos from the 1024)
logo = Image.open(D + 'logo1024.png').convert('RGBA')
A['derived22'] = b64(resize_pm(logo, (22, 22)))

# --- small-size proposal P1: close crop (approved pixels, recomposed) ---
def rr_mask(n, r_frac=185 / 824, ss=8):
    m = Image.new('L', (n * ss, n * ss), 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, n * ss - 1, n * ss - 1), radius=r_frac * n * ss, fill=255)
    return m.resize((n, n), Image.LANCZOS)
art = src.copy()
lm = lines.copy()
for _ in range(3):
    lm2 = lm.copy(); lm2[1:] |= lm[:-1]; lm2[:-1] |= lm[1:]; lm2[:, 1:] |= lm[:, :-1]; lm2[:, :-1] |= lm[:, 1:]; lm = lm2
art[lm] = bg[lm]
artim = Image.fromarray(art.astype(np.uint8), 'RGB')
CROP = (135, 185, 795, 845)  # 660 square: star + orb, lines dropped, legs run off the tile
A['p1crop'] = CROP
def p1(n):
    im = artim.crop(CROP).resize((n, n), Image.LANCZOS)
    if n <= 32: im = im.filter(ImageFilter.UnsharpMask(radius=0.6, percent=60, threshold=0))
    im = im.convert('RGBA'); im.putalpha(rr_mask(n)); return im
A['p1'] = {}
for n in (16, 22, 32, 48, 44, 64):
    im = p1(n); im.save(OUT + f'p1_{n}.png'); A['p1'][str(n)] = b64(im)

# --- star silhouette trace (vector) ---
rad = json.load(open(D + 'star_radial.json'))
cx, cy, R = rad['cx'], rad['cy'], np.array(rad['R'])
n = len(R); k = 5
Rs = np.array([np.r_[R, R, R][n + i - k:n + i + k + 1].mean() for i in range(n)])
ang = np.radians(np.arange(0, 360, 360 / n))
pts = [(cx + r * math.cos(t), cy + r * math.sin(t)) for r, t in zip(Rs, ang)]
def rdp(p, eps):
    if len(p) < 3: return p
    a, b = np.array(p[0]), np.array(p[-1]); ab = b - a; L = np.hypot(*ab) or 1e-9
    ds = [abs(np.cross(ab, np.array(q) - a)) / L for q in p[1:-1]]
    i = int(np.argmax(ds)) + 1
    if ds[i - 1] > eps: return rdp(p[:i + 1], eps)[:-1] + rdp(p[i:], eps)
    return [p[0], p[-1]]
h_ = len(pts) // 2
simp = rdp(pts[:h_ + 1], 1.6)[:-1] + rdp(pts[h_:] + [pts[0]], 1.6)[:-1]
def catmull(p, closed=True):
    s = f'M{p[0][0]:.1f} {p[0][1]:.1f}'
    N = len(p)
    for i in range(N):
        p0, p1_, p2, p3 = p[(i - 1) % N], p[i], p[(i + 1) % N], p[(i + 2) % N]
        c1 = (p1_[0] + (p2[0] - p0[0]) / 6, p1_[1] + (p2[1] - p0[1]) / 6)
        c2 = (p2[0] - (p3[0] - p1_[0]) / 6, p2[1] - (p3[1] - p1_[1]) / 6)
        s += f'C{c1[0]:.1f} {c1[1]:.1f} {c2[0]:.1f} {c2[1]:.1f} {p2[0]:.1f} {p2[1]:.1f}'
    return s + 'Z'
A['starPath'] = catmull(simp)
A['starPts'] = len(simp)
A['lens'] = [[355.8, 544.8, 63.9], [507.6, 545.0, 63.8]]
A['orbC'] = [697.5, 286.5, 62.5]
# star colours sampled from the approved art
ys_, xs_ = np.where(star & (src[..., 0] > 200))
top = src[(Y < 380) & star].mean(0); bot = src[(Y > 720) & (Y < 790) & star & (src[..., 0] > 200)].mean(0)
A['starTop'] = '#%02x%02x%02x' % tuple(int(v) for v in top)
A['starBot'] = '#%02x%02x%02x' % tuple(int(v) for v in bot)
print('star colours', A['starTop'], A['starBot'], 'trace pts', len(simp))

# --- P2 flat glyph + menu-bar template, rendered with librsvg at exact pixel sizes ---
cx0, cy0, cw = CROP[0], CROP[1], CROP[2] - CROP[0]
def glyph_svg(mode):
    # mode 'dots' (<=22px: lenses as solid ink, optically bigger) or 'rings' (>=32px)
    s = 1024 / cw
    g = f'<g transform="scale({s:.5f}) translate({-cx0} {-cy0})">'
    g += f'<path d="{A["starPath"]}" fill="url(#sg)"/>'
    if mode == 'dots':
        g += ''.join(f'<circle cx="{x}" cy="{y+4}" r="{r*0.72:.1f}" fill="#1a1416"/>' for x, y, r in A['lens'])
        g += f'<circle cx="{A["orbC"][0]}" cy="{A["orbC"][1]}" r="{A["orbC"][2]*1.15:.1f}" fill="#1a1416"/>'
    else:
        sw = 46 if mode == 'heavy' else 30
        g += ''.join(f'<circle cx="{x}" cy="{y}" r="{r-4:.1f}" fill="none" stroke="#1a1416" stroke-width="{sw}"/>' for x, y, r in A['lens'])
        g += f'<path d="M{A["lens"][0][0]+60} {A["lens"][0][1]-6}H{A["lens"][1][0]-60}" stroke="#1a1416" stroke-width="22"/>'
        g += f'<circle cx="{A["orbC"][0]}" cy="{A["orbC"][1]}" r="{A["orbC"][2]:.1f}" fill="#1a1416"/>'
    g += '</g>'
    st = A['tileStops']
    grad = ''.join(f'<stop offset="{o}" stop-color="{c}"/>' for o, c in st)
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024"><defs>'
            f'<linearGradient id="tg" x1="0" y1="0" x2="0" y2="1">{grad}</linearGradient>'
            f'<linearGradient id="sg" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="{A["starTop"]}"/><stop offset="1" stop-color="{A["starBot"]}"/></linearGradient></defs>'
            f'<rect width="1024" height="1024" rx="230" fill="url(#tg)"/>{g}</svg>')
def rsvg(svg, n, name):
    p = OUT + name + '.svg'; open(p, 'w').write(svg)
    subprocess.check_call(['rsvg-convert', '-w', str(n), '-h', str(n), '-o', OUT + name + '.png', p])
    return b64file(OUT + name + '.png')
A['p2'] = {}
A['p2svgDots'] = glyph_svg('dots'); A['p2svgHeavy'] = glyph_svg('heavy'); A['p2svgRings'] = glyph_svg('rings')
for n in (16, 22, 32, 48, 44, 64):
    A['p2'][str(n)] = rsvg(A['p2svgDots'] if n <= 16 else A['p2svgHeavy'] if n <= 22 else A['p2svgRings'], n, f'p2_{n}')
# template: mask must sit in the same user space as the star, so build it un-scaled
x0, y0, x1, y1 = 140, 215, 770, 845; s = 18 / (x1 - x0)
lens = ''.join(f'<circle cx="{x}" cy="{y}" r="{r*0.74:.1f}" fill="#000"/>' for x, y, r in A['lens'])
bridge = ''
A['templateSvg'] = (f'<svg xmlns="http://www.w3.org/2000/svg" width="18" height="18" viewBox="0 0 18 18">'
    f'<!-- Magican menu-bar template, 18pt. PROPOSAL. Black + alpha only; set NSImage.isTemplate = YES. -->'
    f'<defs><mask id="lenses" maskUnits="userSpaceOnUse" x="{x0}" y="{y0}" width="{x1-x0}" height="{y1-y0}">'
    f'<rect x="{x0}" y="{y0}" width="{x1-x0}" height="{y1-y0}" fill="#fff"/>{lens}{bridge}</mask></defs>'
    f'<g transform="scale({s:.6f}) translate({-x0} {-y0})"><path d="{A["starPath"]}" fill="#000" mask="url(#lenses)"/>'
    f'<circle cx="{A["orbC"][0]}" cy="{A["orbC"][1]}" r="{A["orbC"][2]*1.2:.1f}" fill="#000"/></g></svg>')
A['tpl'] = {str(n): rsvg(A['templateSvg'], n, f'tpl_{n}') for n in (18, 36)}
json.dump(A, open(D + 'assets.json', 'w'))
print('layers', {k: (v['w'], v['h'], len(v['uri']) // 1024) for k, v in A['layers'].items()})
