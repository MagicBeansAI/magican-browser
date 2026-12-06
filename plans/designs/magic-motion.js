/*
  magic-motion.js — shared motion runtime for Magican design pages (v0.2, 2026-12-06).
  Source of truth for behaviour: motion-and-delight.html v0.2 ("everything alive").
  Extracted from everyday-magic-motion.html so every page uses the same star and rules.

  Usage:  <script src="magic-motion.js"></script>   then   const M = window.MagicMotion;
    M.level()                    -> 'full' | 'calm' | 'still'   (default 'full')
    M.setLevel(l)                -> persists to localStorage('magican.motion'), notifies pages
    M.onLevel(fn)                -> fn(level) on change
    new M.Star(host, opts)       -> living mascot (opts: noOrb, swing, armL, armR); .play(state)
                                    states: idle notice think present delight shrug wave sleepy
    M.burst(parent, x, y, kind, size)   kind: burst | confetti | ring | puff  (Lottie in palette)
    M.token(family, size)        -> animated family glyph (deeper what_if make do connect)
    M.gooAt(parent, x, y)        -> gooey thinking blobs; returns { el, done() }
    M.trail(parent, x1, y1, x2, y2, n)  particle trail along a curve
    M.ambient(container, n)      -> drifting abstract shapes (never put behind web PAGE content)
    M.holdToConfirm(button, {ms, color, onConfirm, onEarly})  premium hold-to-confirm
    M.wipe(el, color)            -> premium driver-colour wipe (350 ms settle)
    star.say(ms)                 -> mouth flaps (Listen / captions)
    M.setMarkup(node, staticMarkup)     static authored markup only
    M.css(varName)               -> computed CSS custom property on <body>

  Levels (motion-and-delight v0.2 §H):
    full  — everything.
    calm  — premium + essential feedback: springs settle (no overshoot), no flourishes
            (burst/trail/goo off), no ambient drift. The star stays alive but calmer.
    still — no travel at all. Expressions and colour changes stay; the star blinks.
    Precedence: ?motion= URL param > saved setting > prefers-reduced-motion (still) > full.
    The design index broadcasts { magicanMotion: level } to page iframes.
*/
(() => {
  'use strict';
  if (window.MagicMotion) return;
  const NS = 'http://www.w3.org/2000/svg';
  const KEY = 'magican.motion';
  const LEVELS = ['full', 'calm', 'still'];
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  const clamp = (v, a, b) => Math.max(a, Math.min(b, v));
  const rnd = (a, b) => a + Math.random() * (b - a);
  const css = (name) => getComputedStyle(document.body || document.documentElement).getPropertyValue(name).trim();
  const setMarkup = (node, markup) => { const doc = node.ownerDocument || document; const r = doc.createRange(); r.selectNodeContents(node); node.replaceChildren(r.createContextualFragment(markup)); };

  /* ------------------------------------------------------------------ level */
  let level = 'full';
  const listeners = new Set();
  function initialLevel() {
    try { const q = new URLSearchParams(location.search).get('motion'); if (LEVELS.includes(q)) return q; } catch (_) { /* ignore */ }
    try { const s = localStorage.getItem(KEY); if (LEVELS.includes(s)) return s; } catch (_) { /* ignore */ }
    if (matchMedia('(prefers-reduced-motion: reduce)').matches) return 'still';
    return 'full';
  }
  function apply(l, broadcast) {
    if (!LEVELS.includes(l)) return;
    level = l;
    document.documentElement.dataset.motion = l;
    listeners.forEach((fn) => { try { fn(l); } catch (e) { console.warn(e); } });
    if (broadcast) {
      try { localStorage.setItem(KEY, l); } catch (_) { /* ignore */ }
      document.querySelectorAll('iframe').forEach((f) => { try { f.contentWindow.postMessage({ magicanMotion: l }, '*'); } catch (_) { /* ignore */ } });
    }
  }
  addEventListener('storage', (e) => { if (e.key === KEY && LEVELS.includes(e.newValue)) apply(e.newValue, false); });
  addEventListener('message', (e) => { const l = e.data && e.data.magicanMotion; if (LEVELS.includes(l)) apply(l, false); });
  const still = () => level === 'still';
  const calm = () => level === 'calm';

  /* ------------------------------------------------------------------ shared CSS */
  const STYLE = `
:root{--dur-press:110ms;--dur-quick:180ms;--dur-base:320ms;--dur-slow:560ms;--dur-reward:1100ms;--rise:18px;
--ease-settle:cubic-bezier(.22,1,.36,1);--ease-exit:cubic-bezier(.4,0,1,1);--spring-pop:cubic-bezier(.34,1.56,.64,1);
--spring-bouncy:linear(0,.25 5%,.75 13%,1.08 22%,1.12 28%,1.02 40%,.98 50%,1.01 62%,1);
--spring-jelly:linear(0,.32 6%,.92 14%,1.18 22%,1.08 30%,.95 40%,1.03 52%,.99 66%,1);
--spring-gentle:linear(0,.12 8%,.45 20%,.8 34%,.97 48%,1.01 62%,1)}
html[data-motion="calm"]{--spring-pop:cubic-bezier(.22,1,.36,1);--spring-bouncy:cubic-bezier(.22,1,.36,1);--spring-jelly:cubic-bezier(.22,1,.36,1)}
html[data-motion="calm"] .mm-amb, html[data-motion="still"] .mm-amb{display:none}
html[data-motion="still"] *, html[data-motion="still"] *::before, html[data-motion="still"] *::after{animation-duration:1ms!important;animation-iteration-count:1!important;transition-duration:1ms!important}
.mm-sp{transform-box:fill-box;transform-origin:center;animation:mmspk .9s var(--spring-pop) forwards}
@keyframes mmspk{0%{transform:scale(0) rotate(0);opacity:1}60%{opacity:1}100%{transform:scale(1.2) rotate(90deg) translate(0,-6px);opacity:0}}
.mm-zz{font:700 16px/1 "Fredoka",system-ui,sans-serif;fill:#8b6cf0;animation:mmzz 2.4s ease-out infinite;opacity:0}
@keyframes mmzz{0%{opacity:0;transform:translate(0,0)}30%{opacity:1}100%{opacity:0;transform:translate(14px,-30px)}}
.mm-goo{position:absolute;z-index:5;width:150px;height:150px;margin:-75px 0 0 -75px;filter:url(#mm-goo);pointer-events:none}
.mm-goo i{position:absolute;left:50%;top:50%;width:30px;height:30px;margin:-15px 0 0 -15px;border-radius:50%;animation:mmgorb var(--d,2.2s) linear infinite}
@keyframes mmgorb{from{transform:rotate(0deg) translateX(var(--r,34px)) rotate(0deg)}to{transform:rotate(360deg) translateX(var(--r,34px)) rotate(-360deg)}}
.mm-ptl{position:absolute;z-index:40;width:8px;height:8px;border-radius:50%;margin:-4px 0 0 -4px;pointer-events:none;left:0;top:0}
.mm-rip{position:absolute;border-radius:50%;pointer-events:none;background:currentColor;opacity:.25;transform:scale(0);animation:mmrip .6s var(--ease-settle) forwards}
@keyframes mmrip{to{transform:scale(1);opacity:0}}
.mm-amb{position:absolute;inset:0;pointer-events:none;overflow:hidden;z-index:0}
.mm-amb i{position:absolute;opacity:.16;animation:mmdrift var(--t,20s) ease-in-out infinite alternate}
@keyframes mmdrift{to{transform:translate(var(--dx,40px),var(--dy,-30px)) rotate(var(--dr,90deg)) scale(var(--ds,1.2))}}
.mm-fx{position:absolute;pointer-events:none;z-index:30}
.mm-tok{flex:none;border-radius:11px;display:inline-grid;place-items:center}`;
  function installStyle() {
    if (document.getElementById('mm-style')) return;
    const st = document.createElement('style'); st.id = 'mm-style'; st.textContent = STYLE; document.head.prepend(st);
    const svg = document.createElementNS(NS, 'svg'); svg.setAttribute('width', '0'); svg.setAttribute('height', '0'); svg.setAttribute('aria-hidden', 'true'); svg.style.position = 'absolute';
    setMarkup(svg, '<filter id="mm-goo"><feGaussianBlur in="SourceGraphic" stdDeviation="7" result="b"/><feColorMatrix in="b" mode="matrix" values="1 0 0 0 0  0 1 0 0 0  0 0 1 0 0  0 0 0 22 -10" result="g"/><feComposite in="SourceGraphic" in2="g" operator="atop"/></filter>');
    (document.body || document.documentElement).appendChild(svg);
  }

  /* ------------------------------------------------------------------ palette */
  // Paper family colours fall back to Sorbet if a page does not define them.
  const FALLBACK = { '--c-deeper': '#3fa9f5', '--c-whatif': '#8b6cf0', '--c-make': '#ffb703', '--c-do': '#21c08b', '--c-connect': '#ff6b6b', '--glow': '#ffd23f', '--ink-2': '#76697c' };
  const col = (v) => css(v) || FALLBACK[v] || '#888';
  const PAL = () => ['--c-make', '--c-connect', '--c-deeper', '--c-whatif', '--c-do', '--glow'].map(col);

  /* ------------------------------------------------------------------ the star rig */
  const STARS = [];
  const pointer = { x: -9999, y: -9999, t: 0 };
  addEventListener('pointermove', (e) => { pointer.x = e.clientX; pointer.y = e.clientY; pointer.t = performance.now(); }, { passive: true });
  function el(tag, attrs = {}, parent) { const e = document.createElementNS(NS, tag); for (const k in attrs) e.setAttribute(k, attrs[k]); if (parent) parent.appendChild(e); return e; }
  function puffyStar(cx, cy, R, r) {
    const pts = [];
    for (let i = 0; i < 10; i++) { const a = -Math.PI / 2 + i * Math.PI / 5, rad = i % 2 === 0 ? R : r; pts.push([cx + rad * Math.cos(a), cy + rad * Math.sin(a), i % 2 === 0]); }
    let d = '';
    for (let i = 0; i < 10; i++) {
      const [x, y, outer] = pts[i], p = pts[(i + 9) % 10], n = pts[(i + 1) % 10], t = outer ? 0.36 : 0.22;
      const ax = x + (p[0] - x) * t, ay = y + (p[1] - y) * t, bx = x + (n[0] - x) * t, by = y + (n[1] - y) * t;
      d += (i === 0 ? `M${ax.toFixed(1)},${ay.toFixed(1)}` : `L${ax.toFixed(1)},${ay.toFixed(1)}`) + `Q${x.toFixed(1)},${y.toFixed(1)} ${bx.toFixed(1)},${by.toFixed(1)}`;
    }
    return d + 'Z';
  }
  const BODY = puffyStar(120, 122, 104, 60);
  const EYE = { L: [95, 126], R: [145, 126] };
  const arc = ([cx, cy], up = true) => (up ? `M${cx - 9},${cy + 3} Q${cx},${cy - 8} ${cx + 9},${cy + 3}` : `M${cx - 8},${cy} Q${cx},${cy + 5} ${cx + 8},${cy}`);
  const MOUTH = {
    smile: { d: 'M110,151 Q120,161 130,151', fill: false }, grin: { d: 'M107,148 Q120,170 133,148 Q120,153 107,148Z', fill: true },
    o: { d: 'M120,147 C126,147 126,158 120,158 C114,158 114,147 120,147Z', fill: true }, flat: { d: 'M112,154 L128,154', fill: false },
    wobble: { d: 'M109,155 Q114,150 119,155 T129,155', fill: false }, sleepy: { d: 'M114,154 Q120,157 126,154', fill: false },
  };
  class Spring {
    constructor(v = 0, k = 170, c = 16) { this.v = v; this.t = v; this.vel = 0; this.k = k; this.c = c; }
    step(dt) {
      if (still()) { this.v = this.t; this.vel = 0; return this.v; }
      const c = calm() ? Math.max(this.c, 2 * Math.sqrt(this.k)) : this.c; // calm: critically damped, no overshoot
      const f = -this.k * (this.v - this.t) - c * this.vel; this.vel += f * dt; this.v += this.vel * dt; return this.v;
    }
    kick(dv) { if (level === 'full') this.vel += dv; }
  }
  let STAR_ID = 0;
  class Star {
    constructor(host, opts = {}) {
      installStyle();
      this.id = ++STAR_ID; this.host = host; this.opts = opts;
      const id = (n) => `mmst${this.id}-${n}`;
      const svg = el('svg', { viewBox: '-10 0 260 250', width: '100%', height: '100%', role: 'img', 'aria-label': 'Magican star' });
      svg.style.overflow = 'visible'; svg.style.display = 'block'; svg.style.width = '100%'; svg.style.height = '100%'; // page-level `svg {width}` rules must not shrink the rig
      const defs = el('defs', {}, svg);
      const g1 = el('radialGradient', { id: id('body'), cx: '36%', cy: '28%', r: '78%' }, defs);
      [['0%', '#fff2a8'], ['22%', '#ffd84a'], ['58%', '#ffbf1f'], ['86%', '#f59f00'], ['100%', '#e48a00']].forEach(([o, c]) => el('stop', { offset: o, 'stop-color': c }, g1));
      const g2 = el('radialGradient', { id: id('orb'), cx: '34%', cy: '30%', r: '70%' }, defs);
      [['0%', '#7a7a7a'], ['18%', '#2c2c2c'], ['62%', '#111'], ['88%', '#0a0a0a'], ['100%', '#d9782b']].forEach(([o, c]) => el('stop', { offset: o, 'stop-color': c }, g2));
      const blur = el('filter', { id: id('blur'), x: '-50%', y: '-50%', width: '200%', height: '200%' }, defs); el('feGaussianBlur', { stdDeviation: '5' }, blur);
      const clip = el('clipPath', { id: id('lens') }, defs); el('circle', { cx: EYE.L[0], cy: EYE.L[1] - 1, r: 18 }, clip); el('circle', { cx: EYE.R[0], cy: EYE.R[1] - 1, r: 18 }, clip);
      this.shadow = el('ellipse', { cx: 120, cy: 229, rx: 54, ry: 7, fill: '#000', opacity: 0.14 }, svg);
      this.root = el('g', {}, svg);
      const legs = el('g', {}, this.root); this.legL = el('g', {}, legs); this.legR = el('g', {}, legs);
      const leg = (g, x, foot) => { el('path', { d: `M${x},184 L${x},212`, stroke: '#1d1a17', 'stroke-width': 11, 'stroke-linecap': 'round', fill: 'none' }, g); el('ellipse', { cx: foot, cy: 217, rx: 14, ry: 8.5, fill: '#1d1a17' }, g); };
      leg(this.legL, 105, 101); leg(this.legR, 135, 139);
      this.armL = el('g', {}, this.root); this.armR = el('g', {}, this.root);
      const arm = (g, dir) => { el('path', { d: `M0,0 Q${dir * 9},8 ${dir * 18},22`, stroke: '#1d1a17', 'stroke-width': 11, 'stroke-linecap': 'round', fill: 'none' }, g); el('circle', { cx: dir * 19, cy: 24, r: 10.5, fill: '#1d1a17' }, g); };
      arm(this.armL, -1); arm(this.armR, 1);
      this.bodyG = el('g', {}, this.root);
      el('path', { d: BODY, fill: `url(#${id('body')})`, stroke: '#d98200', 'stroke-opacity': 0.35, 'stroke-width': 2 }, this.bodyG);
      el('ellipse', { cx: 86, cy: 76, rx: 30, ry: 15, fill: '#fff', opacity: 0.5, transform: 'rotate(-28 86 76)', filter: `url(#${id('blur')})` }, this.bodyG);
      el('ellipse', { cx: 150, cy: 196, rx: 38, ry: 12, fill: '#c46e00', opacity: 0.18, filter: `url(#${id('blur')})` }, this.bodyG);
      this.face = el('g', {}, this.bodyG);
      this.blush = el('g', { opacity: 0 }, this.face);
      el('ellipse', { cx: 76, cy: 148, rx: 9, ry: 5, fill: '#ff7a7a' }, this.blush); el('ellipse', { cx: 164, cy: 148, rx: 9, ry: 5, fill: '#ff7a7a' }, this.blush);
      this.brows = el('g', { opacity: 0 }, this.face);
      this.browL = el('path', { stroke: '#1d1a17', 'stroke-width': 4, 'stroke-linecap': 'round', fill: 'none' }, this.brows);
      this.browR = el('path', { stroke: '#1d1a17', 'stroke-width': 4, 'stroke-linecap': 'round', fill: 'none' }, this.brows);
      this.eyes = {};
      for (const side of ['L', 'R']) {
        const g = el('g', {}, this.face);
        const arcP = el('path', { d: arc(EYE[side]), stroke: '#1d1a17', 'stroke-width': 4.5, 'stroke-linecap': 'round', fill: 'none' }, g);
        const open = el('g', { opacity: 0 }, g);
        el('ellipse', { cx: EYE[side][0], cy: EYE[side][1], rx: 5.2, ry: 6.4, fill: '#1d1a17' }, open);
        el('circle', { cx: EYE[side][0] + 1.8, cy: EYE[side][1] - 2.4, r: 1.8, fill: '#fff' }, open);
        this.eyes[side] = { g, arcP, open };
      }
      const gl = el('g', {}, this.face);
      el('circle', { cx: EYE.L[0], cy: EYE.L[1] - 1, r: 18, fill: '#fff', 'fill-opacity': 0.1, stroke: '#1d1a17', 'stroke-width': 5 }, gl);
      el('circle', { cx: EYE.R[0], cy: EYE.R[1] - 1, r: 18, fill: '#fff', 'fill-opacity': 0.1, stroke: '#1d1a17', 'stroke-width': 5 }, gl);
      el('path', { d: 'M112,122 Q120,116 128,122', stroke: '#1d1a17', 'stroke-width': 4.5, fill: 'none', 'stroke-linecap': 'round' }, gl);
      el('path', { d: 'M77,119 L66,114 M163,119 L174,114', stroke: '#1d1a17', 'stroke-width': 4.5, fill: 'none', 'stroke-linecap': 'round' }, gl);
      const gg = el('g', { 'clip-path': `url(#${id('lens')})` }, gl);
      this.glint = el('rect', { x: 40, y: 90, width: 10, height: 70, fill: '#fff', opacity: 0 }, gg);
      this.mouth = el('path', { d: MOUTH.smile.d, stroke: '#1d1a17', 'stroke-width': 4.5, 'stroke-linecap': 'round', 'stroke-linejoin': 'round', fill: 'none' }, this.face);
      this.orb = el('circle', { r: 12, fill: `url(#${id('orb')})` }, svg);
      this.fxG = el('g', {}, svg);
      host.appendChild(svg); this.svg = svg;
      this.s = {
        y: new Spring(0, 180, 14), sx: new Spring(1, 260, 13), sy: new Spring(1, 260, 13), rot: new Spring(0, 120, 12),
        armL: new Spring(opts.armL ?? 0, 150, 12), armR: new Spring(opts.armR ?? 0, 150, 12), legL: new Spring(0, 140, 10), legR: new Spring(0, 140, 10),
        lx: new Spring(0, 120, 14), ly: new Spring(0, 120, 14), blink: new Spring(1, 900, 30), orbA: new Spring(0, 40, 9), mouthS: new Spring(1, 400, 14),
      };
      this.state = 'idle'; this.expr = {}; this.orbMode = 'rest'; this.t = rnd(0, 10);
      this.nextBlink = performance.now() + rnd(800, 3000); this.nextGlance = 0; this.glance = [0, 0]; this.swing = !!opts.swing;
      this.setExpr({ eyes: 'happy', mouth: 'smile', brows: 'none', blush: false });
      svg.addEventListener('pointerdown', (e) => { e.stopPropagation(); this.poke(); });
      STARS.push(this); ensureLoop();
    }
    destroy() { const i = STARS.indexOf(this); if (i >= 0) STARS.splice(i, 1); this.svg.remove(); }
    setExpr(x) {
      Object.assign(this.expr, x); const e = this.expr;
      for (const side of ['L', 'R']) {
        const { arcP, open } = this.eyes[side], isOpen = e.eyes === 'open' || e.eyes === 'wide' || e.eyes === 'up';
        open.setAttribute('opacity', isOpen ? 1 : 0); arcP.setAttribute('opacity', isOpen ? 0 : 1);
        if (!isOpen) arcP.setAttribute('d', e.eyes === 'closed' ? arc(EYE[side], false) : e.eyes === 'squint' ? `M${EYE[side][0] - 8},${EYE[side][1]} L${EYE[side][0] + 8},${EYE[side][1]}` : arc(EYE[side]));
        const sc = e.eyes === 'wide' ? 1.32 : 1;
        open.setAttribute('transform', `translate(${EYE[side][0]} ${EYE[side][1]}) scale(${sc}) translate(${-EYE[side][0]} ${-EYE[side][1] + (e.eyes === 'up' ? 3 : 0)})`);
      }
      const m = MOUTH[e.mouth] || MOUTH.smile; this.mouth.setAttribute('d', m.d); this.mouth.setAttribute('fill', m.fill ? '#3b1a10' : 'none');
      this.s.mouthS.v = 0.6; this.s.mouthS.t = 1;
      this.brows.setAttribute('opacity', e.brows === 'none' ? 0 : 1);
      if (e.brows === 'up') { this.browL.setAttribute('d', 'M82,96 Q95,88 108,95'); this.browR.setAttribute('d', 'M132,95 Q145,88 158,96'); }
      if (e.brows === 'worried') { this.browL.setAttribute('d', 'M84,95 Q96,96 106,101'); this.browR.setAttribute('d', 'M134,101 Q144,96 156,95'); }
      if (e.brows === 'focus') { this.browL.setAttribute('d', 'M84,99 Q96,96 107,98'); this.browR.setAttribute('d', 'M133,98 Q144,96 156,99'); }
      this.blush.style.transition = 'opacity .4s'; this.blush.setAttribute('opacity', e.blush ? 0.55 : 0);
    }
    pose(p) { for (const k in p) if (this.s[k]) this.s[k].t = p[k]; }
    neutral() { this.pose({ y: 0, sx: 1, sy: 1, rot: 0, armL: this.opts.armL ?? 0, armR: this.opts.armR ?? 0, legL: 0, legR: 0 }); this.orbMode = 'rest'; }
    squash(a = 0.18) { if (still()) return; a *= calm() ? 0.5 : 1; this.s.sy.v = 1 - a; this.s.sx.v = 1 + a * 0.8; }
    stretch(a = 0.14) { if (still()) return; a *= calm() ? 0.5 : 1; this.s.sy.v = 1 + a; this.s.sx.v = 1 - a * 0.7; }
    hopH(h) { return still() ? 0 : calm() ? h * 0.4 : h; }
    async hop(h = 26) { this.squash(0.14); await sleep(90); this.s.y.t = -this.hopH(h); this.stretch(0.12); await sleep(170); this.s.y.t = 0; await sleep(170); this.squash(0.12); }
    glintNow() { if (level !== 'full') return; this.glint.animate([{ transform: 'translate(-10px,0) skewX(-25deg)', opacity: 0 }, { opacity: 0.85, offset: 0.3 }, { transform: 'translate(150px,0) skewX(-25deg)', opacity: 0 }], { duration: 650, easing: 'cubic-bezier(.3,0,.2,1)' }); }
    sparkle(n = 6) {
      if (level !== 'full') return;
      const cols = PAL();
      for (let i = 0; i < n; i++) {
        const a = rnd(-Math.PI, 0), r = rnd(95, 135), x = 120 + Math.cos(a) * r, y = 120 + Math.sin(a) * r * 0.9, s = rnd(5, 10);
        const p = el('path', { d: `M${x},${y - s} Q${x},${y} ${x + s},${y} Q${x},${y} ${x},${y + s} Q${x},${y} ${x - s},${y} Q${x},${y} ${x},${y - s}Z`, fill: cols[i % cols.length], class: 'mm-sp' }, this.fxG);
        p.style.animationDelay = `${i * 40}ms`; setTimeout(() => p.remove(), 1200);
      }
    }
    zzz(on) {
      this.fxG.querySelectorAll('.mm-zz').forEach((z) => z.remove()); if (!on) return;
      [0, 800, 1600].forEach((d, i) => { const t = el('text', { x: 178 + i * 6, y: 70 - i * 4, class: 'mm-zz' }, this.fxG); t.textContent = 'z'; t.style.animationDelay = `${d}ms`; });
    }
    async poke() {
      this.squash(0.22); this.s.rot.kick(rnd(-120, 120));
      if (this.state === 'sleepy') { await this.play('notice'); return; }
      const prev = { ...this.expr }; this.setExpr({ eyes: 'happy', mouth: 'grin', blush: true });
      await sleep(520); if (this.state === 'idle') this.setExpr(prev);
    }
    // Mouth movement for Listen and captions (lip-sync placeholder): flaps between open and smile.
    async say(ms = 1600) {
      const end = performance.now() + ms, prev = this.expr.mouth || 'smile'; let open = false;
      while (performance.now() < end) { open = !open; this.setExpr({ mouth: open ? 'o' : 'smile' }); await sleep(open ? 120 : 90 + Math.random() * 80); }
      this.setExpr({ mouth: prev });
    }
    async play(name) {
      this.state = name; this.zzz(false);
      switch (name) {
        case 'idle': this.neutral(); this.setExpr({ eyes: 'happy', mouth: 'smile', brows: 'none', blush: false }); break;
        case 'notice':
          this.neutral(); this.setExpr({ eyes: 'wide', mouth: 'o', brows: 'up', blush: false });
          this.squash(0.2); await sleep(80); this.s.y.t = -this.hopH(18); this.stretch(0.16); this.glintNow();
          await sleep(200); this.s.y.t = 0; await sleep(260); this.setExpr({ eyes: 'open', mouth: 'smile' }); break;
        case 'think': this.neutral(); this.setExpr({ eyes: 'up', mouth: 'o', brows: 'focus' }); this.pose({ armR: -58, armL: 14, rot: -4 }); this.orbMode = 'orbit'; break;
        case 'present': this.orbMode = 'rest'; this.setExpr({ eyes: 'happy', mouth: 'grin', brows: 'up', blush: true }); this.pose({ armL: 92, armR: -92, rot: 0 }); await this.hop(22); break;
        case 'delight':
          this.orbMode = 'rest'; this.setExpr({ eyes: 'happy', mouth: 'grin', brows: 'up', blush: true });
          this.pose({ armL: 108, armR: -108 }); this.squash(0.24); await sleep(110);
          this.s.y.t = -this.hopH(46); this.stretch(0.2); this.s.rot.kick(380); this.sparkle(9);
          await sleep(260); this.s.y.t = 0; await sleep(230); this.squash(0.18); await sleep(200);
          this.pose({ armL: 60, armR: -60 }); await sleep(260); this.pose({ armL: 104, armR: -104 }); await sleep(260); this.neutral(); break;
        case 'shrug':
          this.orbMode = 'rest'; this.setExpr({ eyes: 'open', mouth: 'wobble', brows: 'worried', blush: false });
          this.pose({ armL: 44, armR: -44, rot: 0 }); this.s.y.t = still() ? 0 : 4; this.s.sy.t = still() ? 1 : 0.96;
          await sleep(240); this.s.rot.t = still() ? 0 : -5; await sleep(220); this.s.rot.t = still() ? 0 : 5; await sleep(220); this.s.rot.t = 0;
          await sleep(300); this.neutral(); this.setExpr({ eyes: 'happy', mouth: 'smile', brows: 'none' }); break;
        case 'wave':
          this.setExpr({ eyes: 'happy', mouth: 'grin', brows: 'none', blush: true });
          for (let i = 0; i < 4; i++) { this.s.armR.t = i % 2 ? -72 : -100; await sleep(190); }
          this.s.armR.t = -88; await sleep(300); this.neutral(); this.setExpr({ mouth: 'smile', blush: false }); break;
        case 'sleepy': this.neutral(); this.setExpr({ eyes: 'closed', mouth: 'sleepy', brows: 'none', blush: false }); this.pose({ rot: 7, armL: -8, armR: 8 }); this.zzz(true); break;
        default: break;
      }
      return this;
    }
    tick(dt, now) {
      this.t += dt; const s = this.s;
      if (now > this.nextBlink && this.state !== 'sleepy') { s.blink.v = 0.08; s.blink.vel = 0; this.nextBlink = now + rnd(2200, 5200) * (Math.random() < 0.2 ? 0.25 : 1); }
      s.blink.t = 1;
      const box = this.svg.getBoundingClientRect();
      if (box.bottom < -50 || box.top > innerHeight + 50 || box.width === 0) return;
      const cx = box.left + box.width / 2, cy = box.top + box.height * 0.45;
      const near = Math.hypot(pointer.x - cx, pointer.y - cy) < 900 && now - pointer.t < 4000;
      if (this.state === 'sleepy') { s.lx.t = 0; s.ly.t = 2; }
      else if (this.state === 'think') { s.lx.t = 4; s.ly.t = -4; }
      else if (near) { s.lx.t = clamp((pointer.x - cx) / 45, -6, 6); s.ly.t = clamp((pointer.y - cy) / 55, -5, 5); }
      else { if (now > this.nextGlance) { this.glance = [rnd(-5, 5), rnd(-3, 3)]; this.nextGlance = now + rnd(1800, 4200); } s.lx.t = this.glance[0]; s.ly.t = this.glance[1]; }
      const br = still() ? 0 : Math.sin(this.t * (this.state === 'sleepy' ? 1.4 : 2.6)) * (this.state === 'sleepy' ? 0.03 : 0.014) * (calm() ? 0.6 : 1);
      if (this.swing && !still()) { const amp = calm() ? 10 : 22; s.legL.t = Math.sin(this.t * 3) * amp; s.legR.t = Math.sin(this.t * 3 + 1.4) * amp; }
      for (const k in s) s[k].step(dt);
      const sx = s.sx.v * (1 - br * 0.5), sy = s.sy.v * (1 + br);
      this.root.setAttribute('transform', `translate(0 ${s.y.v.toFixed(2)}) translate(120 224) rotate(${s.rot.v.toFixed(2)}) scale(${sx.toFixed(4)} ${sy.toFixed(4)}) translate(-120 -224)`);
      this.shadow.setAttribute('rx', (54 * clamp(1 + s.y.v / 140, 0.55, 1.2)).toFixed(1));
      this.shadow.setAttribute('opacity', (0.14 * clamp(1 + s.y.v / 120, 0.4, 1)).toFixed(3));
      this.face.setAttribute('transform', `translate(${s.lx.v.toFixed(2)} ${s.ly.v.toFixed(2)})`);
      for (const side of ['L', 'R']) this.eyes[side].g.setAttribute('transform', `translate(${EYE[side][0]} ${EYE[side][1]}) scale(1 ${clamp(s.blink.v, 0.05, 1.2).toFixed(3)}) translate(${-EYE[side][0]} ${-EYE[side][1]})`);
      this.mouth.setAttribute('transform', `translate(120 152) scale(${s.mouthS.v.toFixed(3)}) translate(-120 -152)`);
      this.armL.setAttribute('transform', `translate(62 146) rotate(${s.armL.v.toFixed(2)})`);
      this.armR.setAttribute('transform', `translate(178 146) rotate(${s.armR.v.toFixed(2)})`);
      this.legL.setAttribute('transform', `rotate(${s.legL.v.toFixed(2)} 105 186)`);
      this.legR.setAttribute('transform', `rotate(${s.legR.v.toFixed(2)} 135 186)`);
      let ox, oy;
      if (this.orbMode === 'orbit' && !still()) { s.orbA.t += dt * (calm() ? 1.6 : 3.2); const a = s.orbA.v; ox = 120 + Math.cos(a) * 128; oy = 120 + Math.sin(a) * 52 - 10; }
      else { s.orbA.t = s.orbA.v; ox = 214 + (still() ? 0 : Math.sin(this.t * 1.7) * 3); oy = 52 + (still() ? 0 : Math.cos(this.t * 2.1) * 4) + s.y.v * 0.6; }
      this.orb.setAttribute('cx', ox.toFixed(1)); this.orb.setAttribute('cy', oy.toFixed(1)); this.orb.setAttribute('opacity', this.opts.noOrb ? 0 : 1);
    }
  }
  let looping = false, last = 0;
  function ensureLoop() {
    if (looping) return; looping = true; last = performance.now();
    const loop = (now) => { const dt = Math.min(0.033, (now - last) / 1000); last = now; for (const st of STARS) if (st.svg.isConnected) st.tick(dt, now); requestAnimationFrame(loop); };
    requestAnimationFrame(loop);
  }

  /* ------------------------------------------------------------------ Lottie flourishes in palette */
  const hex2rgb = (h) => { h = (h || '#888').replace('#', ''); if (h.length === 3) h = h.split('').map((c) => c + c).join(''); const n = parseInt(h, 16); return [((n >> 16) & 255) / 255, ((n >> 8) & 255) / 255, (n & 255) / 255, 1]; };
  const kf = (t, s, e = [0.2, 0, 0.3, 1]) => ({ t, s, o: { x: [e[0]], y: [e[1]] }, i: { x: [e[2]], y: [e[3]] } });
  function shapeLayer(ind, { shape, color, size, pos, scale, opacity, rot }, op) {
    let it;
    if (shape === 'star') it = { ty: 'sr', sy: 1, d: 1, pt: { a: 0, k: 4 }, p: { a: 0, k: [0, 0] }, r: { a: 0, k: 0 }, ir: { a: 0, k: size * 0.38 }, is: { a: 0, k: 0 }, or: { a: 0, k: size }, os: { a: 0, k: 0 } };
    else if (shape === 'rect') it = { ty: 'rc', d: 1, s: { a: 0, k: [size, size * 0.55] }, p: { a: 0, k: [0, 0] }, r: { a: 0, k: 2 } };
    else it = { ty: 'el', d: 1, s: { a: 0, k: [size, size] }, p: { a: 0, k: [0, 0] } };
    const paint = shape === 'ring' ? { ty: 'st', c: { a: 0, k: color }, o: { a: 0, k: 100 }, w: { a: 0, k: 4 }, lc: 2, lj: 2 } : { ty: 'fl', c: { a: 0, k: color }, o: { a: 0, k: 100 }, r: 1 };
    return { ddd: 0, ind, ty: 4, nm: 'p' + ind, sr: 1, ao: 0, ip: 0, op, st: 0, bm: 0, ks: { o: { a: 1, k: opacity }, r: { a: 1, k: rot }, p: { a: 1, k: pos }, a: { a: 0, k: [0, 0, 0] }, s: { a: 1, k: scale } }, shapes: [{ ty: 'gr', nm: 'g', it: [it, paint, { ty: 'tr', p: { a: 0, k: [0, 0] }, a: { a: 0, k: [0, 0] }, s: { a: 0, k: [100, 100] }, r: { a: 0, k: 0 }, o: { a: 0, k: 100 }, sk: { a: 0, k: 0 }, sa: { a: 0, k: 0 } }] }] };
  }
  function lottieFX(kind) {
    const W = 400, C = W / 2, op = kind === 'confetti' ? 90 : 56, pal = PAL().map(hex2rgb), layers = [];
    const n = kind === 'confetti' ? 34 : kind === 'puff' ? 12 : kind === 'ring' ? 3 : 18;
    for (let i = 0; i < n; i++) {
      const color = pal[i % pal.length];
      if (kind === 'ring') { layers.push(shapeLayer(i + 1, { shape: 'ring', color, size: 40, pos: [kf(0, [C, C, 0]), kf(op, [C, C, 0])], scale: [kf(i * 6, [0, 0, 100]), kf(i * 6 + 40, [520, 520, 100])], opacity: [kf(i * 6, [100]), kf(i * 6 + 40, [0])], rot: [kf(0, [0]), kf(op, [0])] }, op)); continue; }
      const a = (i / n) * Math.PI * 2 + rnd(-0.3, 0.3), dist = kind === 'puff' ? rnd(30, 70) : rnd(90, 170), ex = C + Math.cos(a) * dist, ey = C + Math.sin(a) * dist;
      if (kind === 'confetti') { const up = C - rnd(80, 170), fx = C + Math.cos(a) * rnd(60, 190); layers.push(shapeLayer(i + 1, { shape: i % 3 ? 'rect' : 'star', color, size: rnd(9, 15), pos: [kf(0, [C, C + 20, 0]), kf(18, [(C + fx) / 2, up, 0], [0.3, 0, 0.6, 1]), kf(op, [fx, W + 40, 0], [0.4, 0, 0.9, 0.6])], scale: [kf(0, [40, 40, 100]), kf(10, [100, 100, 100])], opacity: [kf(0, [100]), kf(op - 20, [100]), kf(op, [0])], rot: [kf(0, [0]), kf(op, [rnd(-540, 540)])] }, op)); }
      else layers.push(shapeLayer(i + 1, { shape: kind === 'puff' ? 'dot' : i % 2 ? 'star' : 'dot', color: kind === 'puff' ? hex2rgb(col('--ink-2')) : color, size: kind === 'puff' ? rnd(14, 26) : rnd(6, 13), pos: [kf(0, [C, C, 0]), kf(Math.round(op * 0.8), [ex, ey, 0], [0.15, 0.8, 0.3, 1])], scale: [kf(0, [0, 0, 100]), kf(10, [110, 110, 100]), kf(op, [20, 20, 100])], opacity: [kf(0, [100]), kf(Math.round(op * 0.6), [90]), kf(op, [0])], rot: [kf(0, [0]), kf(op, [rnd(-200, 200)])] }, op));
    }
    return { v: '5.7.4', fr: 60, ip: 0, op, w: W, h: W, nm: kind, ddd: 0, assets: [], layers };
  }
  function burst(parent, x, y, kind = 'burst', size = 260) {
    if (level !== 'full') return; // flourishes are Full only
    installStyle();
    const box = document.createElement('div'); box.className = 'mm-fx';
    Object.assign(box.style, { left: `${x - size / 2}px`, top: `${y - size / 2}px`, width: `${size}px`, height: `${size}px` });
    parent.appendChild(box);
    if (window.lottie) {
      try { const anim = window.lottie.loadAnimation({ container: box, renderer: 'svg', loop: false, autoplay: true, animationData: lottieFX(kind) }); anim.addEventListener('complete', () => { anim.destroy(); box.remove(); }); setTimeout(() => box.isConnected && box.remove(), 4000); return; }
      catch (err) { console.warn('lottie failed', err); }
    }
    for (let i = 0; i < 14; i++) { const d = document.createElement('i'); Object.assign(d.style, { position: 'absolute', left: '50%', top: '50%', width: '8px', height: '8px', borderRadius: '50%', background: PAL()[i % 5] }); box.appendChild(d); const a = (i / 14) * Math.PI * 2; d.animate([{ transform: 'translate(0,0)', opacity: 1 }, { transform: `translate(${Math.cos(a) * 100}px,${Math.sin(a) * 100}px)`, opacity: 0 }], { duration: 800, easing: 'cubic-bezier(.2,.8,.3,1)', fill: 'forwards' }); }
    setTimeout(() => box.remove(), 900);
  }

  /* ------------------------------------------------------------------ family glyphs */
  const FAM = { deeper: { name: 'Deeper', c: '--c-deeper' }, what_if: { name: 'What if', c: '--c-whatif' }, make: { name: 'Make', c: '--c-make' }, do: { name: 'Do', c: '--c-do' }, connect: { name: 'Connect', c: '--c-connect' } };
  const GLYPH = {
    deeper: (c) => `<svg viewBox="0 0 24 24" width="62%" height="62%"><circle cx="10" cy="10" r="6" fill="none" stroke="${c}" stroke-width="2.6"/><path d="M14.5 14.5L20 20" stroke="${c}" stroke-width="2.8" stroke-linecap="round"/><path d="M10 6.5v2M10 11.5v2M6.5 10h2M11.5 10h2" stroke="${c}" stroke-width="1.6" stroke-linecap="round"><animateTransform attributeName="transform" type="rotate" from="0 10 10" to="90 10 10" dur="2.4s" repeatCount="indefinite"/></path></svg>`,
    what_if: (c) => `<svg viewBox="0 0 24 24" width="62%" height="62%"><path d="M12 21V13" stroke="${c}" stroke-width="2.6" stroke-linecap="round"/><path d="M12 13C12 9 6 9 6 5" stroke="${c}" stroke-width="2.6" fill="none" stroke-linecap="round" stroke-dasharray="14" stroke-dashoffset="14"><animate attributeName="stroke-dashoffset" values="14;0;0;14" dur="3s" repeatCount="indefinite"/></path><path d="M12 13C12 9 18 9 18 5" stroke="${c}" stroke-width="2.6" fill="none" stroke-linecap="round" stroke-dasharray="14" stroke-dashoffset="14"><animate attributeName="stroke-dashoffset" values="14;14;0;14" dur="3s" repeatCount="indefinite"/></path><circle cx="6" cy="4.5" r="2" fill="${c}"/><circle cx="18" cy="4.5" r="2" fill="${c}"/></svg>`,
    make: (c) => `<svg viewBox="0 0 24 24" width="62%" height="62%"><rect x="4" y="14" width="7" height="6" rx="1.6" fill="${c}"/><rect x="13" y="14" width="7" height="6" rx="1.6" fill="${c}" opacity=".7"/><rect x="8.5" y="6" width="7" height="6" rx="1.6" fill="${c}"><animateTransform attributeName="transform" type="translate" values="0 -6;0 0;0 0;0 -6" keyTimes="0;.25;.85;1" dur="2.4s" repeatCount="indefinite"/></rect></svg>`,
    do: (c) => `<svg viewBox="0 0 24 24" width="62%" height="62%"><g><path d="M3 11L21 4L15 20L11 13Z" fill="${c}"/><path d="M11 13L21 4" stroke="#fff" stroke-opacity=".8" stroke-width="1.4"/><animateTransform attributeName="transform" type="translate" values="0 0;2 -2;0 0" dur="1.8s" repeatCount="indefinite"/></g></svg>`,
    connect: (c) => `<svg viewBox="0 0 24 24" width="62%" height="62%"><path d="M5 12 Q12 4 19 12" stroke="${c}" stroke-width="2" fill="none" stroke-dasharray="2 2.4"><animate attributeName="d" values="M5 12 Q12 4 19 12;M5 12 Q12 12 19 12;M5 12 Q12 4 19 12" dur="2.6s" repeatCount="indefinite"/></path><circle cx="5" cy="12" r="3.2" fill="${c}"/><circle cx="19" cy="12" r="3.2" fill="${c}"/></svg>`,
  };
  function token(fam, size = 34) {
    installStyle();
    const w = document.createElement('span'); w.className = 'mm-tok'; w.dataset.fam = fam;
    w.style.width = w.style.height = `${size}px`; w.style.background = `color-mix(in srgb, ${col(FAM[fam].c)} 18%, var(--card, #fff))`;
    setMarkup(w, GLYPH[fam](col(FAM[fam].c)));
    if (level === 'still') w.querySelectorAll('animate, animateTransform').forEach((a) => a.remove());
    return w;
  }

  /* ------------------------------------------------------------------ abstract layer */
  function gooAt(parent, x, y) {
    installStyle();
    const g = document.createElement('div'); g.className = 'mm-goo'; g.style.left = `${x}px`; g.style.top = `${y}px`;
    if (level !== 'full') { parent.appendChild(g); return { el: g, done: () => Promise.resolve(g.remove()) }; }
    const cols = PAL();
    for (let i = 0; i < 5; i++) { const b = document.createElement('i'); b.style.background = cols[i % cols.length]; b.style.setProperty('--d', `${1.6 + i * 0.35}s`); b.style.setProperty('--r', `${22 + (i % 3) * 14}px`); b.style.animationDirection = i % 2 ? 'reverse' : 'normal'; g.appendChild(b); }
    parent.appendChild(g);
    g.animate([{ opacity: 0, transform: 'scale(.3)' }, { opacity: 0.9, transform: 'scale(1)' }], { duration: 420, easing: 'cubic-bezier(.34,1.56,.64,1)', fill: 'forwards' });
    return { el: g, done: () => g.animate([{ opacity: 0.9, transform: 'scale(1)' }, { opacity: 0, transform: 'scale(.2)' }], { duration: 300, fill: 'forwards' }).finished.then(() => g.remove()) };
  }
  function trail(parent, x1, y1, x2, y2, n = 18) {
    if (level !== 'full') return;
    installStyle();
    const cols = PAL(), cx = (x1 + x2) / 2 + (y2 - y1) * 0.25, cy = Math.min(y1, y2) - 90;
    const at = (t) => [(1 - t) * (1 - t) * x1 + 2 * (1 - t) * t * cx + t * t * x2, (1 - t) * (1 - t) * y1 + 2 * (1 - t) * t * cy + t * t * y2];
    for (let i = 0; i < n; i++) {
      const p = document.createElement('i'); p.className = 'mm-ptl'; p.style.background = cols[i % cols.length]; parent.appendChild(p);
      const frames = [0, 0.25, 0.5, 0.75, 1].map((t) => { const [x, y] = at(t); return { transform: `translate(${x}px, ${y}px) scale(${1 - t * 0.6})`, opacity: t > 0.85 ? 0 : 1 }; });
      p.animate(frames, { duration: 760, delay: i * 26, easing: 'cubic-bezier(.4,0,.2,1)', fill: 'forwards' }).finished.then(() => p.remove());
    }
  }
  function ambient(container, n = 10) {
    installStyle();
    const layer = document.createElement('div'); layer.className = 'mm-amb';
    const cols = ['--c-make', '--c-connect', '--c-deeper', '--c-whatif', '--c-do'];
    for (let i = 0; i < n; i++) {
      const sh = document.createElement('i'), size = rnd(16, 64), kind = i % 4, c = col(cols[i % cols.length]);
      Object.assign(sh.style, { width: `${size}px`, height: `${size}px`, left: `${rnd(0, 92)}%`, top: `${rnd(0, 88)}%`, background: c });
      if (kind === 0) sh.style.borderRadius = '50%';
      if (kind === 1) sh.style.borderRadius = '30%';
      if (kind === 2) sh.style.clipPath = 'polygon(50% 0, 100% 100%, 0 100%)';
      if (kind === 3) { sh.style.borderRadius = '50%'; sh.style.background = 'transparent'; sh.style.border = `${Math.max(4, size / 7)}px solid ${c}`; }
      sh.style.setProperty('--t', `${rnd(14, 30)}s`); sh.style.setProperty('--dx', `${rnd(-80, 80)}px`); sh.style.setProperty('--dy', `${rnd(-60, 60)}px`); sh.style.setProperty('--dr', `${rnd(-180, 180)}deg`); sh.style.setProperty('--ds', `${rnd(0.8, 1.4)}`);
      sh.style.animationDelay = `${-rnd(0, 20)}s`; layer.appendChild(sh);
    }
    if (getComputedStyle(container).position === 'static') container.style.position = 'relative';
    container.prepend(layer); return layer;
  }
  // press ripple on elements marked data-mm-ripple, .chipbtn, .pbtn (Full and Calm)
  document.addEventListener('pointerdown', (e) => {
    if (level === 'still') return;
    const t = e.target.closest && e.target.closest('[data-mm-ripple], .chipbtn, .pbtn'); if (!t) return;
    installStyle();
    const r = t.getBoundingClientRect(), d = Math.max(r.width, r.height) * 2.2, rp = document.createElement('span'); rp.className = 'mm-rip';
    Object.assign(rp.style, { width: `${d}px`, height: `${d}px`, left: `${e.clientX - r.left - d / 2}px`, top: `${e.clientY - r.top - d / 2}px` });
    if (getComputedStyle(t).position === 'static') t.style.position = 'relative';
    if (getComputedStyle(t).overflow === 'visible') t.style.overflow = 'hidden';
    t.appendChild(rp); setTimeout(() => rp.remove(), 650);
  }, true);


  /* ------------------------------------------------------------------ premium helpers (trust surfaces) */
  // Hold to confirm: fills over `ms` while held (pointer, Space or Enter); releasing early springs back.
  // Premium: settle easing, no bounce, no confetti. Returns a detach function.
  function holdToConfirm(button, { ms = 900, color = 'var(--you, #22c58b)', onConfirm = () => {}, onEarly = () => {} } = {}) {
    installStyle();
    if (getComputedStyle(button).position === 'static') button.style.position = 'relative';
    button.style.overflow = 'hidden';
    const fill = document.createElement('i');
    Object.assign(fill.style, { position: 'absolute', inset: '0', width: '0%', background: color, opacity: '.9', pointerEvents: 'none', zIndex: '0' });
    button.prepend(fill);
    let anim = null, done = false;
    const start = () => {
      if (done) return;
      const dur = level === 'still' ? 1 : ms; // Still keeps the hold but not the travel
      anim = fill.animate([{ width: '0%' }, { width: '100%' }], { duration: dur, easing: 'cubic-bezier(.4,0,.2,1)', fill: 'forwards' });
      anim.onfinish = () => { done = true; onConfirm(); setTimeout(() => { done = false; fill.animate([{ width: '100%' }, { width: '0%' }], { duration: level === 'still' ? 1 : 360, easing: 'cubic-bezier(.22,1,.36,1)', fill: 'forwards' }); }, 1600); };
    };
    const end = () => {
      if (done || !anim || anim.playState !== 'running') return;
      const w = getComputedStyle(fill).width; anim.cancel();
      fill.animate([{ width: w }, { width: '0%' }], { duration: level === 'still' ? 1 : 360, easing: 'cubic-bezier(.22,1,.36,1)', fill: 'forwards' });
      onEarly();
    };
    const kd = (e) => { if ((e.key === ' ' || e.key === 'Enter') && !e.repeat) { e.preventDefault(); start(); } };
    const ku = (e) => { if (e.key === ' ' || e.key === 'Enter') end(); };
    button.addEventListener('pointerdown', start); button.addEventListener('pointerup', end); button.addEventListener('pointerleave', end);
    button.addEventListener('keydown', kd); button.addEventListener('keyup', ku);
    return () => { fill.remove(); button.removeEventListener('pointerdown', start); button.removeEventListener('pointerup', end); button.removeEventListener('pointerleave', end); button.removeEventListener('keydown', kd); button.removeEventListener('keyup', ku); };
  }
  // Driver colour wipe: the new colour sweeps across in one 350 ms settle beat (never blends, never bounces).
  function wipe(el, color, { ms = 350, from = 'left' } = {}) {
    if (level === 'still') { el.style.background = color; return Promise.resolve(); }
    if (getComputedStyle(el).position === 'static') el.style.position = 'relative';
    const layer = document.createElement('i');
    Object.assign(layer.style, { position: 'absolute', inset: '0', background: color, pointerEvents: 'none', borderRadius: 'inherit', zIndex: '0' });
    el.prepend(layer);
    const clipFrom = from === 'left' ? 'inset(0 100% 0 0)' : 'inset(0 0 0 100%)';
    return layer.animate([{ clipPath: clipFrom }, { clipPath: 'inset(0 0 0 0)' }], { duration: ms, easing: 'cubic-bezier(.22,1,.36,1)', fill: 'forwards' }).finished.then(() => { el.style.background = color; layer.remove(); });
  }

  const MagicMotion = {
    version: '0.2', level: () => level, setLevel: (l, opts = {}) => apply(l, opts.persist !== false), /* { persist: false } for embedded previews */ onLevel: (fn) => { listeners.add(fn); return () => listeners.delete(fn); },
    Star, Spring, burst, lottieFX, token, FAM, gooAt, trail, ambient, holdToConfirm, wipe, setMarkup, css, sleep, clamp, rnd,
  };
  window.MagicMotion = MagicMotion;
  const boot = () => { installStyle(); apply(initialLevel(), false); };
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', boot); else boot();
})();
