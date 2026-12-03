# Build step 2: wordmarks, lockups, slot renders, animated marks, page.
import json, math, os, subprocess, base64, html
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from fontTools.pens.boundsPen import BoundsPen
SCR = '/private/tmp/claude-502/-Volumes-SSD1-magican-browser/a4116e3c-c6a7-404f-95bf-960e2568b0c7/scratchpad/'
D = SCR + 'brand/'; OUT = D + 'out/'; TOOLS = SCR + 'tools/'
DES = '/Volumes/SSD1/magican-browser/src/plans/designs/'
BR = DES + 'brand/'; os.makedirs(BR, exist_ok=True)
A = json.load(open(D + 'assets.json'))
G = json.load(open(D + 'glyphs.json'))
INK, INK_D = '#2b2230', '#f6ecf4'
DARK_BG, LIGHT_BG = '#1d1622', '#fff9f4'

# ---------------------------------------------------------------- wordmarks
def wm_font(key):
    g = G[key]; body = ''.join(f'<path d="{x["d"]}"/>' for x in g['glyphs'])
    xs = [x['x'] + x['bounds'][0] for x in g['glyphs'] if x['bounds']] + [x['x'] + x['bounds'][2] for x in g['glyphs'] if x['bounds']]
    ys = [-x['bounds'][3] for x in g['glyphs'] if x['bounds']] + [-x['bounds'][1] for x in g['glyphs'] if x['bounds']]
    return body, [min(xs), min(ys), max(xs), max(ys)], g['xh']

def wm_a():
    body, bb, xh = wm_font('fredoka')
    # the tittle of the dotless i becomes the orb from the mark
    f = TTFont('/Users/gouravd/Development/magicbeanbs100x/magician/desktop/public/fonts/Fredoka.ttf')
    inst = instancer.instantiateVariableFont(f, {'wght': 600, 'wdth': 100}); gs = inst.getGlyphSet()
    def bounds(n):
        p = BoundsPen(gs); gs[n].draw(p); return p.bounds
    bi, bd = bounds('i'), bounds('dotlessi')
    gi = [x for x in G['fredoka']['glyphs'] if x['g'] == 'dotlessi'][0]
    stem = bd[2] - bd[0]; r = stem * 0.66
    cx = gi['x'] + (bd[0] + bd[2]) / 2 + stem * 0.12
    cy = -(bi[3] - r * 0.9)
    orb = (f'<g class="orb"><circle cx="{cx:.1f}" cy="{cy:.1f}" r="{r:.1f}"/>'
           f'<circle cx="{cx:.1f}" cy="{cy:.1f}" r="{r:.1f}" fill="url(#wm-orb-hi)" style="fill:url(#wm-orb-hi)"/></g>')
    bb[1] = min(bb[1], cy - r)
    return body + orb, bb, xh

def wm_b():
    return wm_font('nunito')

def wm_today():
    return wm_font('outfit')

def wm_c():
    # Hand-drawn monoline: round-capped strokes, the same ink as the mark's limbs and glasses.
    # Design units: x-height 40 (y 20..60), baseline 60, stroke 9. The two a's are lens circles;
    # the g ends in a round "fist" like the character's hands.
    sw = 9
    def m(x): return f'M{x} 20V60M{x} 33A13 13 0 0 1 {x+26} 33V60M{x+26} 33A13 13 0 0 1 {x+52} 33V60'
    def a(x): return f'M{x+20} 20A20 20 0 1 0 {x+20} 60A20 20 0 1 0 {x+20} 20ZM{x+40} 20V60'
    def g(x): return f'M{x+20} 20A20 20 0 1 0 {x+20} 60A20 20 0 1 0 {x+20} 20ZM{x+40} 20V63C{x+40} 77 {x+31} 85 {x+20} 85C{x+13} 85 {x+8} 82 {x+5} 78'
    def i(x): return f'M{x} 20V60'
    def c(x): return f'M{x+34.1} 25.9A20 20 0 1 0 {x+34.1} 54.1'
    def n(x): return f'M{x} 20V60M{x} 33A13 13 0 0 1 {x+26} 33V60'
    pos = {'m': 0, 'a1': 72, 'g': 132, 'i': 191, 'c': 209, 'a2': 258, 'n': 318}
    d = m(pos['m']) + a(pos['a1']) + g(pos['g']) + i(pos['i']) + c(pos['c']) + a(pos['a2']) + n(pos['n'])
    k = 12.5  # to font-like units (x-height 500)
    body = (f'<g transform="scale({k}) translate(0 -60)"><path d="{d}" fill="none" stroke="currentColor" style="fill:none;stroke:currentColor" '
            f'stroke-width="{sw}" stroke-linecap="round" stroke-linejoin="round"/>'
            f'<circle cx="{pos["i"]}" cy="5" r="6.2"/><circle cx="{pos["g"]+5}" cy="78" r="6.6"/></g>')
    bb = [-4.5 * k, (5 - 6.2 - 60) * k, (pos['n'] + 26 + 4.5) * k, (85 + 4.5 - 60) * k]
    return body, bb, 500

WM = {
    'a': dict(fn=wm_a, name='Round', font='Fredoka SemiBold · wght 600 · wdth 100', file='Fredoka.ttf',
              track='−6 / 1000 em', case='lowercase', slug='wordmark-a-fredoka'),
    'b': dict(fn=wm_b, name='Quiet', font='Nunito ExtraBold · wght 800', file='Nunito.ttf',
              track='−4 / 1000 em', case='Title case', slug='wordmark-b-nunito'),
    'c': dict(fn=wm_c, name='Drawn', font='Hand-drawn vector (no font)', file='—',
              track='set by hand', case='lowercase', slug='wordmark-c-drawn'),
    'today': dict(fn=wm_today, name='Today', font='Outfit Medium · wght 500', file='Outfit.ttf', track='−8 / 1000 em', case='Title case', slug=None),
}
for k, v in WM.items():
    v['body'], v['bb'], v['xh'] = v['fn']()
    x0, y0, x1, y1 = v['bb']; pad = 20
    v['vb'] = f'{x0-pad:.0f} {y0-pad:.0f} {x1-x0+2*pad:.0f} {y1-y0+2*pad:.0f}'
    v['w'], v['h'] = x1 - x0 + 2 * pad, y1 - y0 + 2 * pad
    v['vb0'] = f'0 0 {v["w"]:.0f} {v["h"]:.0f}'  # wrappers around <use href="#wm-k"> must start at 0 0

ORB_GRAD = ('<radialGradient id="wm-orb-hi" cx=".34" cy=".3" r=".75">'
            '<stop offset="0" stop-color="#fff" stop-opacity=".55"/><stop offset=".45" stop-color="#fff" stop-opacity="0"/>'
            '<stop offset="1" stop-color="#000" stop-opacity=".35"/></radialGradient>')

def standalone_wordmark(k):
    v = WM[k]
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{v["vb"]}" width="{v["w"]/10:.0f}" height="{v["h"]/10:.0f}" role="img" aria-label="Magican">\n'
            f'<!-- PROPOSAL {k.upper()} ({v["name"]}) for the Magican wordmark. Not approved: A or the user chooses.\n'
            f'     {v["font"]}; outlined (no font needed). Fredoka/Nunito: SIL Open Font License 1.1.\n'
            f'     Ink follows the OS scheme; for fixed colours replace the fill. -->\n'
            f'<style>svg{{color:{INK};fill:currentColor}}@media (prefers-color-scheme:dark){{svg{{color:{INK_D}}}}}</style>\n'
            f'<defs>{ORB_GRAD}</defs>\n<g fill="currentColor">{v["body"]}</g>\n</svg>\n')

for k in 'abc':
    open(BR + WM[k]['slug'] + '.svg', 'w').write(standalone_wordmark(k))

# ---------------------------------------------------------------- shared mark pieces
L = A['layers']
def lay(name, standalone):
    l = L[name]
    if standalone:
        return f'<image x="{l["x"]}" y="{l["y"]}" width="{l["w"]}" height="{l["h"]}" href="{l["uri"]}"/>'
    return f'<use href="#lay-{name}"/>'
def tile_stops():
    return ''.join(f'<stop offset="{o}" stop-color="{c}"/>' for o, c in A['tileStops'])
DIRS = A['lineDirs']

def lines_markup(standalone, cls='ln'):
    return ''.join(f'<g class="{cls} ln{i+1}" style="--dx:{DIRS[i][0]};--dy:{DIRS[i][1]}">{lay(f"line{i+1}", standalone)}</g>' for i in range(3))

SPARK = 'M0 -50C6 -12 12 -6 50 0C12 6 6 12 0 50C-6 12 -12 6 -50 0C-12 -6 -6 -12 0 -50Z'
SPARKS = [(232, 300, .95, '#ffd84a'), (470, 196, .62, '#fff6c9'), (128, 520, .55, '#ffd84a'),
          (650, 430, .78, '#ffe680'), (585, 168, .46, '#ffd84a'), (850, 380, .6, '#fff6c9')]

ANIMS = {}
ANIMS['launch'] = dict(
    title='Launch reveal', file='mark-launch-reveal.svg', total=1360, once=True,
    css='''
.mk-launch .tile{transform-box:fill-box;transform-origin:50% 50%;animation:mkl-tile .42s cubic-bezier(.2,.9,.3,1) both}
@keyframes mkl-tile{from{opacity:0;transform:scale(.86)}to{opacity:1;transform:none}}
.mk-launch .star{transform-box:fill-box;transform-origin:50% 100%;animation:mkl-star .8s .18s both}
@keyframes mkl-star{0%{transform:translateY(660px);animation-timing-function:cubic-bezier(.2,.8,.3,1)}62%{transform:translateY(-24px);animation-timing-function:cubic-bezier(.5,0,.6,1)}76%{transform:scale(1.05,.93)}90%{transform:scale(.985,1.02)}100%{transform:none}}
.mk-launch .orb{transform-box:fill-box;transform-origin:50% 100%;animation:mkl-orb .52s .62s both}
@keyframes mkl-orb{0%{opacity:0;transform:translateY(-380px) scale(.7);animation-timing-function:cubic-bezier(.55,0,.85,.4)}12%{opacity:1}68%{transform:translateY(0) scale(1.1,.88);animation-timing-function:ease-out}84%{transform:scale(.96,1.05)}100%{transform:none}}
.mk-launch .ln{transform-box:fill-box;transform-origin:50% 50%;animation:mkl-ln .34s both cubic-bezier(.2,.9,.3,1)}
.mk-launch .ln1{animation-delay:1.02s}.mk-launch .ln2{animation-delay:1.1s}.mk-launch .ln3{animation-delay:1.18s}
@keyframes mkl-ln{from{opacity:0;transform:translate(calc(var(--dx) * -40px),calc(var(--dy) * -40px)) scale(.6)}to{opacity:1;transform:none}}''',
    rows=[('Tile', 0, 420, 'opacity 0→1, scale .86→1', 'cubic-bezier(.2,.9,.3,1)'),
          ('Star', 180, 800, 'rises 660u from below the tile edge, overshoots 24u, lands with a squash 1.05 × .93 (origin: feet)', 'spring-like, 4 keys'),
          ('Orb', 620, 520, 'drops 380u, scale .7→1, squash 1.1 × .88 on landing', 'ease-in fall, ease-out settle'),
          ('Lines 1–3', 1020, 340, 'fade in and slide 40u outward from the orb, 80 ms apart', 'cubic-bezier(.2,.9,.3,1)')],
    use='First run, the New Tab feed\'s first paint after an update, the About page. Once per launch, never on every new tab.',
    calm='One-shot. It marks a state change (the app has started), so <i>Calm until it matters</i> allows it.',
    rm='Rest pose: the approved mark, still.',
    export=['<b>WebUI:</b> ship <code>mark-launch-reveal.svg</code> as is. CSS keyframes run inside SVG used as <code>&lt;img&gt;</code> in Chromium.',
            '<b>Chromium <code>product_logo_animation.svg</code> slot:</b> that file uses SMIL (<code>&lt;animateTransform&gt;</code>, ids <code>b</code> and <code>c</code>, 1 s). To reuse this reveal there, port the keyframes to SMIL with the same ids. CSS will not drive it.',
            '<b>macOS native (Core Animation):</b> one <code>CALayer</code> per layer (tile, star, orb, line1–3) with @2x PNGs cut from the 1024 master. Use <code>CAKeyframeAnimation</code> with the same keyTimes and values, and <code>CAMediaTimingFunction(controlPoints:)</code> for each cubic-bezier.',
            '<b>Frame sequence:</b> 30 fps × 1.36 s = 41 frames at @1x and @2x, for surfaces that can only flip images.'])
ANIMS['work'] = dict(
    title='Thinking / working', file='mark-working-loop.svg', total=2400, once=False,
    css='''
.mk-work .ln{animation:mkw-ln 2.4s ease-in-out infinite}
.mk-work .ln2{animation-delay:.3s}.mk-work .ln3{animation-delay:.6s}
@keyframes mkw-ln{0%,55%,100%{opacity:.28}20%{opacity:1}}
.mk-work .orb{transform-box:fill-box;transform-origin:50% 50%;animation:mkw-orb 2.4s ease-in-out infinite}
@keyframes mkw-orb{0%,100%{transform:none}50%{transform:scale(1.04)}}''',
    rows=[('Lines 1–3', 0, 2400, 'opacity .28→1→.28, a wave from the orb outward, 300 ms apart', 'ease-in-out, loop'),
          ('Orb', 0, 2400, 'breathes, scale 1→1.04→1', 'ease-in-out, loop')],
    use='Only while a run is actually executing a step, for example the Dock tile or the About card during an update. It stops on the next step boundary or when the run pauses.',
    calm='The design language says <i>Working: arc only, no spinner and no “thinking” shimmer</i>. So this loop never stands in for progress. The progress arc stays the signal; the mark only echoes that a real run is live. If it would play with nothing running, it must not play.',
    rm='Rest pose. The run\'s state is already shown by the arc and the Loom ring, so nothing is lost.',
    export=['<b>WebUI:</b> <code>mark-working-loop.svg</code>, started and stopped by toggling a class on real run events.',
            '<b>macOS:</b> two <code>CABasicAnimation</code>s with <code>repeatCount = .infinity</code> on the line and orb layers, removed when the run leaves “running”.',
            '<b>Frame sequence:</b> 2.4 s loop = 72 frames at 30 fps. Halve it to 36 frames at 15 fps for the Dock tile.'])
ANIMS['success'] = dict(
    title='Success sparkle', file='mark-success-sparkle.svg', total=1300, once=True,
    css='''
.mk-success .star{transform-box:fill-box;transform-origin:50% 100%;animation:mks-star 1s both}
@keyframes mks-star{0%{transform:none}18%{transform:scale(1.04,.94);animation-timing-function:cubic-bezier(.2,.8,.3,1)}45%{transform:translateY(-70px) scale(.97,1.04);animation-timing-function:cubic-bezier(.5,0,.7,.4)}70%{transform:scale(1.05,.95)}86%{transform:scale(.99,1.01)}100%{transform:none}}
.mk-success .glint{opacity:0;animation:mks-glint 1.3s both}
@keyframes mks-glint{0%,34%{opacity:0;transform:translateX(0)}40%{opacity:.8}70%{opacity:.8;transform:translateX(430px)}74%,100%{opacity:0;transform:translateX(430px)}}
.mk-success .orb{transform-box:fill-box;transform-origin:50% 50%;animation:mks-orb .5s .3s both}
@keyframes mks-orb{0%,100%{transform:none}40%{transform:scale(1.14)}}
.mk-success .spk{opacity:0;transform-box:fill-box;transform-origin:50% 50%;animation:mks-spk .72s both cubic-bezier(.2,.8,.3,1)}
.mk-success .s1{animation-delay:.32s}.mk-success .s2{animation-delay:.38s}.mk-success .s3{animation-delay:.46s}.mk-success .s4{animation-delay:.52s}.mk-success .s5{animation-delay:.58s}.mk-success .s6{animation-delay:.64s}
@keyframes mks-spk{0%{opacity:1;transform:scale(0) rotate(-30deg)}45%{opacity:1;transform:scale(1) rotate(10deg)}100%{opacity:0;transform:scale(0) rotate(60deg)}}''',
    rows=[('Star', 0, 1000, 'anticipation squash, hops 70u, lands, settles (origin: feet)', '4 easings'),
          ('Glint', 440, 470, 'a white bar sweeps across both lenses, clipped to the glasses', 'linear'),
          ('Orb', 300, 500, 'pops to 1.14', 'ease'),
          ('Sparkles ×6', 320, 1040, 'four-point sparkles in star yellow and cream: scale 0→1→0 and rotate, 60–80 ms apart', 'cubic-bezier(.2,.8,.3,1)')],
    use='Once, when something you asked for is delivered: the first run finishes, an import completes, setup is done. Not for routine finishes; those use the Done state in the feed.',
    calm='One-shot, tied to a real state change. The sparkles use the star\'s own yellow and cream, never driver blue (<code>--done</code>), so the brand never pretends to be a status colour.',
    rm='No sparkles and no hop. The UI\'s own Done state carries the message.',
    export=['<b>WebUI:</b> <code>mark-success-sparkle.svg</code>. Re-insert the node to replay it.',
            '<b>macOS:</b> star and orb as <code>CAKeyframeAnimation</code> (transform.scale.x/y, position.y). Sparkles are vector shapes, so draw them as <code>CAShapeLayer</code> paths instead of images.',
            '<b>Frame sequence:</b> 39 frames at 30 fps.'])
ANIMS['idle'] = dict(
    title='Idle shimmer', file='mark-idle-shimmer.svg', total=1500, once=True,
    css='''
.mk-idle .sheen{opacity:0;animation:mki-sheen 1.5s .6s cubic-bezier(.4,0,.2,1) both}
.mk-idle:hover .sheen{animation-name:mki-sheen2;animation-delay:0s}
@keyframes mki-sheen{0%{opacity:1;transform:translateX(0)}100%{opacity:1;transform:translateX(1400px)}}
@keyframes mki-sheen2{0%{opacity:1;transform:translateX(0)}100%{opacity:1;transform:translateX(1400px)}}''',
    rows=[('Sheen', 0, 1500, 'a soft highlight band crosses the star once, masked by the star\'s own alpha, so it never touches the tile, orb or lines', 'cubic-bezier(.4,0,.2,1)')],
    use='Once, on hover or focus of the mark (About page, onboarding hero), or once when that page opens. It never repeats on its own.',
    calm='<b>Conflict to resolve:</b> the design language rules out <i>decorative shimmer</i> and says <i>idle things never animate</i>. This shimmer only ships if it is user-triggered (hover or focus) or plays once on arrival. A looping idle shimmer is not proposed. A or the user decides whether even this is allowed.',
    rm='No sheen.',
    export=['<b>WebUI:</b> <code>mark-idle-shimmer.svg</code>. Hover replays it when the SVG is inline; as an <code>&lt;img&gt;</code> it plays once.',
            '<b>macOS:</b> a <code>CAGradientLayer</code> masked by the star layer\'s contents (<code>layer.mask</code>), with its position animated once.',
            '<b>Frame sequence:</b> 45 frames at 30 fps. Rarely needed.'])
ANIMS['dock'] = dict(
    title='App-icon bounce-safe', file='mark-dock-bounce-safe.svg', total=1200, once=False,
    css='''
.mk-dock .orb{transform-box:fill-box;transform-origin:50% 50%;animation:mkb-orb 1.2s ease-in-out infinite}
@keyframes mkb-orb{0%,60%,100%{transform:none}18%{transform:scale(1.1)}}
.mk-dock .ln{animation:mkb-ln 1.2s ease-in-out infinite}
.mk-dock .ln2{animation-delay:.06s}.mk-dock .ln3{animation-delay:.12s}
@keyframes mkb-ln{0%,12%{transform:none;opacity:1}30%{transform:translate(calc(var(--dx) * 16px),calc(var(--dy) * 16px));opacity:1}55%{transform:none;opacity:.35}80%,100%{opacity:1;transform:none}}''',
    rows=[('Tile, star', 0, 0, 'do not move. The tile silhouette is identical in every frame.', '—'),
          ('Orb', 0, 720, 'pings to 1.1 in place, centred, with no vertical travel', 'ease-in-out, loop'),
          ('Lines 1–3', 0, 1200, 'flick 16u outward along their own direction, then dim and return, 60 ms apart', 'ease-in-out, loop')],
    use='The Dock tile while macOS bounces the icon (launch, needs attention). The system\'s hop is the only vertical motion, so nothing inside the tile moves up or down, grows past the 824 tile, or changes the silhouette.',
    calm='It plays only while the system is already bouncing the icon, a moment macOS has already made loud. It stops when the bounce stops.',
    rm='Static tile. The system\'s own bounce is outside the app\'s control; only the inner motion stops.',
    export=['<b>macOS:</b> <code>NSApp.dockTile.contentView</code> = a layer-backed view with the same layers. Call <code>dockTile.display()</code> each frame (about 15 fps is plenty), or swap <code>NSImage</code> frames from the frame sequence. Stop when the app activates.',
            '<b>Frame sequence:</b> 1.2 s loop = 18 frames at 15 fps, 512 and 1024 px.',
            '<b>Not possible:</b> <code>app.icns</code> and <code>AppIcon.icon</code> are static, and iOS cannot animate a home-screen icon. In-app only.'])

def anim_svg(kind, standalone):
    a = ANIMS[kind]; P = 'mk' + kind[0] + ('s' if standalone else 'i')
    css = a['css'].strip() + '\n@media (prefers-reduced-motion:reduce){.mk *{animation:none!important}}'
    defs = (f'<linearGradient id="{P}-tg" x1="0" y1="0" x2="0" y2="1">{tile_stops()}</linearGradient>'
            f'<filter id="{P}-sh" x="-10%" y="-10%" width="120%" height="125%"><feDropShadow dx="0" dy="12" stdDeviation="14" flood-color="#000" flood-opacity=".28"/></filter>'
            f'<clipPath id="{P}-clip"><rect width="1024" height="1024" rx="230"/></clipPath>')
    star_inner = lay('star', standalone)
    extra = ''
    if kind == 'success':
        lens = ''.join(f'<circle cx="{x}" cy="{y}" r="{r-6}"/>' for x, y, r in A['lens'])
        defs += f'<clipPath id="{P}-lens">{lens}</clipPath>'
        star_inner += (f'<g clip-path="url(#{P}-lens)"><g transform="rotate(24 430 545)">'
                       f'<rect class="glint" x="200" y="380" width="46" height="330" fill="#fff"/></g></g>')
        extra = ''.join(f'<g transform="translate({x} {y}) scale({s})"><path class="spk s{i+1}" d="{SPARK}" fill="{c}" stroke="#f5a222" stroke-width="3"/></g>'
                        for i, (x, y, s, c) in enumerate(SPARKS))
    if kind == 'idle':
        defs += (f'<linearGradient id="{P}-sg" x1="0" x2="1" y1="0" y2="0"><stop offset="0" stop-color="#fff" stop-opacity="0"/>'
                 f'<stop offset=".5" stop-color="#fff" stop-opacity=".62"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></linearGradient>'
                 f'<mask id="{P}-ms" maskUnits="userSpaceOnUse" x="0" y="0" width="1024" height="1024" style="mask-type:alpha">{lay("star", standalone)}</mask>')
        extra = (f'<g mask="url(#{P}-ms)"><g transform="rotate(18 512 512)">'
                 f'<rect class="sheen" x="-420" y="-200" width="240" height="1400" fill="url(#{P}-sg)"/></g></g>')
    body = (f'<g class="tile"><rect x="100" y="100" width="824" height="824" rx="185" fill="url(#{P}-tg)" filter="url(#{P}-sh)"/></g>'
            f'<g transform="translate(100 100) scale(0.8046875)"><g clip-path="url(#{P}-clip)">'
            f'<g class="star">{star_inner}</g>{extra}'
            f'<g class="orb">{lay("orb", standalone)}</g>{lines_markup(standalone)}</g></g>')
    head = '<svg xmlns="http://www.w3.org/2000/svg" ' if standalone else '<svg '
    note = ''
    if standalone:
        note = (f'\n<!-- Magican mark · {a["title"]} · PROPOSAL (motion not yet approved). Raster layers are cut pixel-for-pixel from the approved '
                f'AppIcon.icon/Assets/magican.png (int/v1); nothing is redrawn. Respects prefers-reduced-motion (shows the rest pose). -->\n')
    return (f'{head}class="mk mk-{kind}" viewBox="0 0 1024 1024" role="img" aria-label="Magican mark, {a["title"].lower()} animation">{note}'
            f'<style>{css}</style><defs>{defs}</defs>{body}</svg>')

for k, a in ANIMS.items():
    open(BR + a['file'], 'w').write(anim_svg(k, True) + '\n')

# menu-bar template proposal as a file too
open(BR + 'menubar-template-18pt.svg', 'w').write(A['templateSvg'] + '\n')

# ---------------------------------------------------------------- lockups
def mark_use(x, y, s):
    return f'<use href="#mark-full" x="{x}" y="{y}" width="{s}" height="{s}"/>'
def wm_use(k, x, y, w):
    v = WM[k]; h = w * v['h'] / v['w']
    return f'<svg x="{x:.2f}" y="{y:.2f}" width="{w:.2f}" height="{h:.2f}" viewBox="{v["vb0"]}"><use href="#wm-{k}"/></svg>'
def lockup_h(k):
    v = WM[k]; x0, y0, x1, y1 = v['bb']; kk = 34 / v['xh']
    pad = 20 * kk; W = 126 + (x1 - x0) * kk
    base = 67
    # place the wordmark's viewBox so its baseline (y=0) lands on `base`
    vx = 126 - pad; vy = base + (y0 - 20) * kk
    return W, 100, mark_use(0, 0, 100) + wm_use(k, vx, vy, v['w'] * kk)
def lockup_s(k):
    v = WM[k]; x0, y0, x1, y1 = v['bb']; kk = 150 / (x1 - x0)
    pad = 20 * kk; W = max(150, 100)
    top = 116
    return 150, top + (y1 - y0) * kk + 2, mark_use(25, 0, 100) + wm_use(k, -pad, top - pad, v['w'] * kk)
def lockup_svg(k, kind, color):
    W, H, inner = (lockup_h if kind == 'h' else lockup_s)(k)
    return f'<svg class="lk" viewBox="-4 -4 {W+8:.1f} {H+8:.1f}" style="color:{color}" role="img" aria-label="Magican lockup">{inner}</svg>'

# ---------------------------------------------------------------- 97x22 slot renders (librsvg)
def slot_svg(k, scale, color):
    w, h = 97 * scale, 22 * scale
    v = WM[k]; x0, y0, x1, y1 = v['bb']
    avail_w = (97 - 27) * scale
    kk = avail_w / (x1 - x0)
    kk = min(kk, (8.6 * scale) / v['xh'] * (1.0 if k != 'b' else 1.0))
    # x-height centred on the mark's centre, then clamp into the box
    base = 11 * scale + v['xh'] * kk / 2
    top, bot = base + y0 * kk, base + y1 * kk
    if bot > h: base -= bot - h
    if top < 0: base -= top
    base = round(base)
    mark = A['p1'][str(22 * scale)]
    body = v['body'].replace('url(#wm-orb-hi)', 'url(#hi)')
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">'
            f'<defs>{ORB_GRAD.replace("wm-orb-hi", "hi")}</defs>'
            f'<image x="0" y="0" width="{22*scale}" height="{22*scale}" href="{mark}"/>'
            f'<g transform="translate({27*scale - x0*kk:.2f} {base}) scale({kk:.5f})" fill="{color}" color="{color}">{body}</g></svg>')
SLOT = {}
for k in 'abc':
    for sc in (1, 2):
        for cname, col in (('ink', INK), ('white', '#ffffff')):
            p = OUT + f'slot_{k}_{sc}_{cname}'
            open(p + '.svg', 'w').write(slot_svg(k, sc, col))
            subprocess.check_call(['rsvg-convert', '-o', p + '.png', p + '.svg'])
            SLOT[(k, sc, cname)] = 'data:image/png;base64,' + base64.b64encode(open(p + '.png', 'rb').read()).decode()

# ---------------------------------------------------------------- page fragments
F = {}
F['FIDELITY'] = f'mean {A["fidelity"]["mean"]}/255 per channel · 99th percentile {A["fidelity"]["p99"]}/255'

defs = ['<svg width="0" height="0" style="position:absolute" aria-hidden="true" focusable="false"><defs>']
for n, l in L.items():
    defs.append(f'<image id="lay-{n}" x="{l["x"]}" y="{l["y"]}" width="{l["w"]}" height="{l["h"]}" href="{l["uri"]}"/>')
defs.append(f'<linearGradient id="g-tile" x1="0" y1="0" x2="0" y2="1">{tile_stops()}</linearGradient>')
defs.append(ORB_GRAD)
defs.append('<symbol id="mark-full" viewBox="0 0 1024 1024"><rect width="1024" height="1024" rx="230" fill="url(#g-tile)"/>'
            '<use href="#lay-star"/><use href="#lay-orb"/><use href="#lay-line1"/><use href="#lay-line2"/><use href="#lay-line3"/></symbol>')
defs.append('<symbol id="mark-tile" viewBox="0 0 1024 1024"><rect width="1024" height="1024" rx="230" fill="url(#g-tile)"/></symbol>')
for k in WM:
    v = WM[k]; defs.append(f'<symbol id="wm-{k}" viewBox="{v["vb"]}"><g fill="currentColor">{v["body"]}</g></symbol>')
defs.append(f'<symbol id="star-trace" viewBox="0 0 1024 1024"><path d="{A["starPath"]}"/></symbol>')
defs.append('</defs></svg>')
F['DEFS'] = '\n'.join(defs)

def img(uri, n, cls='', alt=''):
    return f'<img class="{cls}" src="{uri}" width="{n}" height="{n}" alt="{html.escape(alt)}">'
def loupe(uri, n, alt, box=104):
    z = max(1, box // n)
    return f'<div class="loupe" style="--n:{n};--z:{z}"><img src="{uri}" width="{n*z}" height="{n*z}" alt="{html.escape(alt)} at {z}x, pixels"></div>'

# shipped sizes row
S = A['shipped']
ship_rows = [
    (16, S['16'], 'product_logo_16.png', 'tab favicon for chrome:// pages, Windows/Linux'),
    (22, S['22mono'], 'product_logo_22_mono.png', 'mono only; colour 22 does not ship'),
    (24, S['24'], 'product_logo_24.png', 'Linux, small UI'),
    (32, S['32'], 'default_100_percent/…/product_logo_32.png', 'also the @2x of 16'),
    (48, S['48'], 'product_logo_48.png', 'Linux, extensions page'),
    (64, S['64'], 'product_logo_64.png', 'Linux, @2x of 32'),
    (128, S['128'], 'product_logo_128.png', 'about, first run'),
    (256, S['256'], 'product_logo_256.png', 'large about, installers'),
]
cells = []
for n, uri, f, note in ship_rows:
    lo = loupe(uri, n, f'{n}px as shipped') if n <= 64 else ''
    cells.append(f'<figure class="sz{" tplwrap" if n == 22 else ""}"><div class="sz-art" style="--s:{n}px">{img(uri, n, "px", f"{n}px Magican mark as shipped")}</div>{lo}'
                 f'<figcaption><b>{n}</b><code>{f}</code><span>{note}</span></figcaption></figure>')
F['SHIPPED'] = '\n'.join(cells)
F['SHIP1024'] = S['1024']
F['DERIVED22'] = A['derived22']

# small-size matrix
rowsm = [('As shipped', 'Scaled from the 1024 tile with the macOS margin. At 16 the star is about 7 px wide; the glasses and orb blur into the tile.',
          {16: S['16'], 22: A['derived22'], 32: S['32'], 48: S['48']}, 'ship'),
         ('P1 · Close crop', 'Same approved pixels, recomposed: the macOS margin and shadow are removed, the tile is full-bleed, and the crop tightens on the star and orb. The three motion lines are dropped and the legs run off the bottom edge. A light unsharp mask is applied at 32 px and below.',
          {n: A['p1'][str(n)] for n in (16, 22, 32, 48)}, 'p1'),
         ('P2 · Flat glyph', 'A vector redraw for 22 px and below: the star\'s silhouette is traced from the approved art and flattened to its own two yellows. The glasses become two eyes at 16 and heavy rings at 22, and the orb is a solid dot. This is the only redraw on this page, which is why it is a proposal.',
          {n: A['p2'][str(n)] for n in (16, 22, 32, 48)}, 'p2')]
mx = ['<div class="matrix"><div class="mh"></div>' + ''.join(f'<div class="mh">{n} px</div>' for n in (16, 22, 32, 48))]
for title, note, imgs, cls in rowsm:
    tag = '<span class="tag ok">Approved</span>' if cls == 'ship' else '<span class="tag prop">Proposal</span>'
    mx.append(f'<div class="mrow-h {cls}"><h4>{title} {tag}</h4><p>{note}</p></div>')
    for n in (16, 22, 32, 48):
        extra = ' <em>not shipped</em>' if (cls == 'ship' and n == 22) else ''
        mx.append(f'<div class="mcell">{loupe(imgs[n], n, title, 96)}<div class="one">{img(imgs[n], n, "px", title)}<span>1:1{extra}</span></div></div>')
mx.append('</div>')
F['SMALL'] = '\n'.join(mx)
F['TPL36'] = A['tpl']['36']
F['TPL18_LOUPE'] = '<span class="tplwrap">' + loupe(A['tpl']['18'], 18, 'template 18', 108) + '</span>'
F['TPL36_LOUPE'] = '<span class="tplwrap">' + loupe(A['tpl']['36'], 36, 'template 36', 108) + '</span>'
F['MONO22_LOUPE'] = '<span class="tplwrap">' + loupe(S['22mono'], 22, 'shipped 22 mono', 110) + '</span>'

# wordmark cards
wm_html = []
blurbs = {
 'a': ('Round', 'Fredoka is already Sorbet\'s display face, so the wordmark sounds like the app. Lowercase and soft, it matches the star\'s rounded points. The dot of the i is the orb from the mark, the one detail that ties the two together. At 22 px the orb is a 3 px dot, so the detail costs nothing in legibility.'),
 'b': ('Quiet', 'Nunito is Sorbet\'s body face. Here the wordmark stays out of the way: Title case, ExtraBold, no tricks. The character already has a lot of personality, so a plain name lets it carry the brand. Of the three, this one is the most legible in the 97×22 slot.'),
 'c': ('Drawn', 'No font. Each letter is a round-capped stroke in the same black ink as the star\'s arms, legs and glasses. The two a\'s are lens circles, and the g ends in a round fist like the character\'s hands. It is the most ownable of the three, and the hand-built geometry can draw itself on as an animation later. Its weakness: at 22 px the strokes are 2 px, so it has the least margin.'),
}
for k in 'abc':
    v = WM[k]; name, blurb = blurbs[k]
    meta = (f'<dl class="meta"><dt>Type</dt><dd>{v["font"]}</dd><dt>Case</dt><dd>{v["case"]}</dd><dt>Spacing</dt><dd>{v["track"]}</dd>'
            f'<dt>Licence</dt><dd>{"SIL Open Font License 1.1, outlined from <code>magician/…/" + v["file"] + "</code> (the font the app already ships)" if k != "c" else "Original vector drawn for this page; no third-party rights"}</dd>'
            f'<dt>File</dt><dd><code>brand/{v["slug"]}.svg</code></dd></dl>')
    lk = (f'<div class="lockups">'
          f'<div class="lkc light">{lockup_svg(k, "h", INK)}<span>Horizontal · light</span></div>'
          f'<div class="lkc dark">{lockup_svg(k, "h", INK_D)}<span>Horizontal · dark</span></div>'
          f'<div class="lkc light st">{lockup_svg(k, "s", INK)}<span>Stacked · light</span></div>'
          f'<div class="lkc dark st">{lockup_svg(k, "s", INK_D)}<span>Stacked · dark</span></div></div>')
    slot = (f'<div class="slot"><div class="slot-h">97 × 22 slot · <code>product_logo_name_22.png</code></div><div class="slot-row">'
            f'<figure class="sl light"><img src="{SLOT[(k,1,"ink")]}" width="97" height="22" class="px" alt="slot 1x ink"><figcaption>@1x, ink</figcaption></figure>'
            f'<figure class="sl dark"><img src="{SLOT[(k,1,"white")]}" width="97" height="22" class="px" alt="slot 1x white"><figcaption>@1x, <code>_white</code></figcaption></figure>'
            f'<figure class="sl light"><img src="{SLOT[(k,2,"ink")]}" width="97" height="22" alt="slot 2x ink"><figcaption>@2x, 194 × 44</figcaption></figure>'
            f'<figure class="sl light zoom"><img src="{SLOT[(k,1,"ink")]}" width="388" height="88" class="px" alt="slot 1x pixels at 4x"><figcaption>@1x pixels, 4×</figcaption></figure>'
            f'</div></div>')
    wm_html.append(f'<article class="wm" id="wm-{k}"><header><span class="wm-letter">{k.upper()}</span><h3>{name}</h3>'
                   f'<span class="tag prop sticker">Proposal · for A or you to choose</span></header>'
                   f'<div class="spec-big"><svg viewBox="{v["vb0"]}" role="img" aria-label="Magican, direction {k.upper()}"><use href="#wm-{k}"/></svg></div>'
                   f'<div class="wm-body"><p>{blurb}</p>{meta}</div>{lk}{slot}</article>')
F['WORDMARKS'] = '\n'.join(wm_html)
F['TODAY'] = f'<svg viewBox="{WM["today"]["vb0"]}" role="img" aria-label="Magican in Outfit"><use href="#wm-today"/></svg>'
F['NAME22'] = S['name22']; F['NAME22W'] = S['name22w']

# animation cards
an = []
for k, a in ANIMS.items():
    tl = []
    for (lname, start, dur, what, ease) in a['rows']:
        if dur == 0:
            bar = '<div class="bar none"></div>'
        else:
            bar = f'<div class="bar" style="left:{start/a["total"]*100:.2f}%;width:{dur/a["total"]*100:.2f}%"></div>'
        tl.append(f'<div class="tl-row"><span class="tl-l">{lname}</span><div class="tl-track">{bar}</div>'
                  f'<span class="tl-t">{"static" if dur == 0 else f"{start}–{start+dur} ms"}</span></div>')
    spec = ''.join(f'<tr><td>{r[0]}</td><td>{r[3]}</td><td><code>{r[4]}</code></td></tr>' for r in a['rows'])
    ex = ''.join(f'<li>{e}</li>' for e in a['export'])
    replay = '<button type="button" class="replay">Replay</button>' if a['once'] else '<span class="loop-badge">Loops while active</span>'
    hop = '<label class="chk"><input type="checkbox" class="hop-toggle"> Simulate the Dock bounce</label>' if k == 'dock' else ''
    an.append(f'<article class="anim" id="anim-{k}"><div class="stage-wrap"><div class="stage"><div class="hop">{anim_svg(k, False)}</div></div>'
              f'<div class="stage-ctl">{replay}{hop}<span class="len">{a["total"]} ms{" loop" if not a["once"] else ""}</span></div></div>'
              f'<div class="anim-body"><header><h3>{a["title"]}</h3><span class="tag prop">Proposal</span><code class="file">brand/{a["file"]}</code></header>'
              f'<p class="use"><b>When:</b> {a["use"]}</p>'
              f'<div class="tl" style="--total:{a["total"]}">{"".join(tl)}<div class="tl-scale"><span>0</span><span>{a["total"]} ms</span></div></div>'
              f'<table class="spec"><thead><tr><th>Layer</th><th>What moves</th><th>Easing</th></tr></thead><tbody>{spec}</tbody></table>'
              f'<div class="notes"><div><h5>Calm until it matters</h5><p>{a["calm"]}</p></div><div><h5>Reduced motion</h5><p>{a["rm"]}</p></div></div>'
              f'<details class="export"><summary>Export to native</summary><ul>{ex}</ul></details></div></article>')
F['ANIMS'] = '\n'.join(an)
F['HERO'] = anim_svg('launch', False).replace('class="mk mk-launch"', 'class="mk mk-launch hero-mark"')

# exploded layers
def plane(inner, label):
    return f'<div class="plane"><svg viewBox="0 0 1024 1024" aria-hidden="true">{inner}</svg><span>{label}</span></div>'
F['EXPLODED'] = (plane('<use href="#mark-tile"/>', 'Tile · vector, cream gradient sampled from the art') +
                 plane('<use href="#lay-star"/>', 'Star · approved pixels') +
                 plane('<use href="#lay-orb"/>', 'Orb · approved pixels') +
                 plane('<use href="#lay-line1"/><use href="#lay-line2"/><use href="#lay-line3"/>', 'Lines ×3 · approved pixels'))

# themes grid
THEMES = [('sorbet', '#fff9f4', '#2b2230', '#e8505f'), ('sorbet-dark', '#1d1622', '#f6ecf4', '#ff8a94'),
          ('sky', '#f7f9ff', '#1e2440', '#5a68f0'), ('sky-dark', '#0f1424', '#eef1ff', '#8e9aff'),
          ('candy', '#fffdf8', '#2a1a2e', '#e0418f'), ('candy-dark', '#1a1020', '#fbeef6', '#ff8fc7'),
          ('longhand', '#f3ead6', '#1a1612', '#a04020'), ('longhand-dark', '#1a1612', '#f3ead6', '#d8602e'),
          ('cartoon', '#9dd5ff', '#0a0a08', '#ff5499'), ('cartoon-dark', '#1a1830', '#fff5e1', '#ff7eb6'),
          ('risograph', '#f5efe1', '#1a1612', '#ff48b0'), ('risograph-dark', '#14110d', '#f4efe1', '#ff48b0'),
          ('mixtape', '#e9d59f', '#2a1a0e', '#c8362a'), ('mixtape-dark', '#0f0e0c', '#e8c66a', '#ff5040'),
          ('mono', '#f4f4f5', '#000000', '#000000'), ('mono-dark', '#000000', '#ffffff', '#ffffff'),
          ('jarvis-light', '#f0f7ff', '#062035', '#0099cc'), ('jarvis', '#050a14', '#d8ecff', '#00d4ff'),
          ('arcane-terminal-light', '#f6f8fa', '#0a0a0f', '#007a66'), ('arcane-terminal', '#0a0a0f', '#e0e0e0', '#00d4aa'),
          ('retro-16bit-light', '#f5f5f0', '#1a1a1a', '#1a1a1a'), ('retro-16bit', '#0c0a08', '#ffb000', '#ffb000'),
          ('mario-8bit', '#5c94fc', '#000000', '#e40000'), ('mario-8bit-dark', '#000000', '#ffffff', '#fbd000')]
th = []
for name, bg, fg, acc in THEMES:
    wms = ''.join(f'<svg class="tw tw-{k}" viewBox="{WM[k]["vb0"]}" aria-hidden="true"><use href="#wm-{k}"/></svg>' for k in 'abc')
    th.append(f'<div class="th" style="background:{bg};color:{fg}"><svg class="tm" viewBox="0 0 1024 1024" aria-hidden="true"><use href="#mark-full"/></svg>'
              f'{wms}<span class="thn"><i style="background:{acc}"></i>{name}<b>{fg}</b></span></div>')
F['THEMES'] = '\n'.join(th)

files = ['brand-mark.html'] + [f'brand/{WM[k]["slug"]}.svg' for k in 'abc'] + [f'brand/{a["file"]}' for a in ANIMS.values()] + ['brand/menubar-template-18pt.svg']
F['FILES'] = ''.join(f'<li><code>{f}</code></li>' for f in files)

page = open(TOOLS + 'page.html').read()
for k, v in F.items():
    page = page.replace('{{' + k + '}}', v)
assert '{{' not in page, [l for l in page.split('{{')[1:3]]
open(DES + 'brand-mark.html', 'w').write(page)
print('page bytes', len(page), 'files', files)
for f in files[1:]:
    print(f, os.path.getsize(DES + f))
