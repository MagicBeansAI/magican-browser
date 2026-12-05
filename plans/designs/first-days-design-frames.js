/* Authoring-time excerpts of the approved design frames. A classic script
   include lets the design index open the preview from file://. Refresh the
   corresponding frame, styles, and links when the source designs change. */
const MagicanFirstDaysFrames = {
  // drop-lite.html: #win, the source styles, and stylesheet links.
  lite: {
    markup: String.raw`<div class="win" id="win" aria-label="Magican Browser prototype">
      <div class="topbar" id="topbar">
        <div class="lights" aria-hidden="true"><i></i><i></i><i></i></div>
        <div class="tabs" id="tabs" aria-label="Browser tabs"></div>
        <button type="button" class="newtab" data-action="home" aria-label="Open Magican new tab">+</button>
        <div class="circle" aria-label="Workspace circle"><span class="circle-label">Circle</span><div class="faces"><span class="face me">G</span><span class="face pri">V</span></div></div>
      </div>
      <div class="navbar" id="navbar">
        <button type="button" class="navbtn" data-action="back" aria-label="Previous scene">←</button>
        <button type="button" class="navbtn" data-action="forward" aria-label="Next scene">→</button>
        <div class="omni" id="omni">
          <div class="verbs" id="verbs" role="group" aria-label="Go, Do, Teach">
            <button type="button" data-verb="go">Go</button><button type="button" data-verb="do">Do</button><button type="button" data-verb="teach">Teach</button>
          </div>
          <form class="url" id="omniform"><input id="sentence" type="text" aria-label="Magican omnibar" autocomplete="off"></form>
          <span class="omni-chip echo" id="omniChip" hidden></span>
          <button type="button" class="mic" id="mic" aria-label="Simulate holding the mic to talk" title="Hold to talk · Left Option on Mac">●</button>
        </div>
        <button type="button" class="mbtn" id="orbButton" data-action="doors" aria-expanded="false" aria-controls="doors" aria-label="Open Magican doors"><span class="orb-mark" aria-hidden="true"></span><span class="lbl">Doors</span></button>
      </div>
      <div class="strip" id="wheelbar">
        <div class="msg" id="wheelmsg"></div>
        <div class="wheel" id="wheelctl" data-held="agent" role="group" aria-label="Who holds the wheel">
          <span class="knob" aria-hidden="true"></span>
          <button type="button" data-action="takeover" id="wheelYou">YOU</button>
          <button type="button" data-action="resume" id="wheelAgent">MAGICAN</button>
        </div>
      </div>
      <div class="body">
        <aside class="loom" id="loom" aria-label="Loom" hidden></aside>
        <section class="stage" id="stage" aria-label="Browser page"></section>
        <aside class="doors" id="doors" aria-label="Magican doors" hidden></aside>
      </div>
      <div class="tape" id="tapebar">
        <div class="tape-head"><span class="t" id="tapeTitle"></span><span class="cap" id="tapecap"></span></div>
        <div class="reel" id="reel" role="group" aria-label="Tape steps"></div>
      </div>
    </div>`,
    styles: String.raw`
  :root {
    --ink-0: #0c0d10; --ink-1: #121318; --ink-2: #181a21; --ink-3: #20232c; --ink-4: #2a2e39;
    --line: #2c303c; --line-soft: #1f222b;
    --fg: #eef0f4; --fg-2: #a3a9b8; --fg-3: #6b7284;

    /* driver semantics, carried over from Study 3 */
    --agent: #8f72ff; --agent-dim: rgb(143 114 255 / 16%);
    --needs: #f5a524; --needs-dim: rgb(245 165 36 / 15%);
    --you: #22c58b;   --you-dim: rgb(34 197 139 / 15%);
    --done: #5aa9ff;  --done-dim: rgb(90 169 255 / 15%);
    --peer: #ff6b6b;  --peer-dim: rgb(255 107 107 / 14%);
    --rec: #ff4d5e;

    /* Magican's own page tokens (ui/unified-ui app.css) */
    --mg-bg: #fff9f4; --mg-surface: #fff4ec; --mg-card: #ffffff; --mg-line: #f1e4dc; --mg-on-accent: #ffffff;
    --mg-ink: #2b2522; --mg-ink-2: #7a6e66; --mg-coral: #ff6b6b; --mg-coral-ink: #e8505b; --mg-teal: #4ecdc4; --mg-sun: #ffe66d; --mg-plum: #8b7ec8;

    --r-md: 10px; --r-lg: 14px; --r-xl: 20px;
    --ui: "Instrument Sans", "Avenir Next", system-ui, sans-serif;
    --display: "Instrument Serif", "Iowan Old Style", Georgia, serif;
    --mono: "JetBrains Mono", ui-monospace, Menlo, monospace;
    --read: "Newsreader", Georgia, serif;
    --mg-font: "Quicksand", "Avenir Next", system-ui, sans-serif;
    --mg-display: "Fredoka", "Quicksand", system-ui, sans-serif;
  }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  html, body { min-height: 100%; }
  body {
    background:
      radial-gradient(1200px 600px at 15% -10%, rgb(143 114 255 / 9%), transparent 60%),
      radial-gradient(900px 500px at 110% 10%, rgb(255 107 107 / 5%), transparent 60%),
      var(--ink-0);
    color: var(--fg); font: 400 14px/1.5 var(--ui); -webkit-font-smoothing: antialiased;
  }
  body::before {
    content: ""; position: fixed; inset: 0; pointer-events: none; opacity: .05; z-index: 100;
    background-image: url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='160' height='160'%3E%3Cfilter id='n'%3E%3CfeTurbulence type='fractalNoise' baseFrequency='.9' numOctaves='2' stitchTiles='stitch'/%3E%3C/filter%3E%3Crect width='100%25' height='100%25' filter='url(%23n)'/%3E%3C/svg%3E");
  }
  button { font: inherit; color: inherit; background: none; border: 0; cursor: pointer; }
  button:focus-visible { outline: 2px solid var(--agent); outline-offset: 2px; }
  code { font-family: var(--mono); font-size: .88em; background: var(--ink-3); padding: 1px 5px; border-radius: 4px; color: #cfd3dd; }
  .deck { max-width: 1560px; margin: 0 auto; padding: 36px 24px 96px; }

  /* ---------- header ---------- */
  .head { display: grid; grid-template-columns: minmax(0, 1fr) auto; gap: 24px; align-items: end; margin-bottom: 26px; }
  .kicker { font: 500 11px/1 var(--mono); letter-spacing: .14em; text-transform: uppercase; color: var(--fg-3); display: flex; gap: 10px; align-items: center; }
  .kicker i { width: 18px; height: 1px; background: var(--fg-3); display: inline-block; }
  h1 { font: 400 clamp(36px, 4.6vw, 60px)/1.02 var(--display); letter-spacing: -.01em; margin: 12px 0; }
  h1 em { font-style: italic; color: #cbbcff; }
  .lede { color: var(--fg-2); max-width: 780px; font-size: 15.5px; }
  .lede strong { color: var(--fg); font-weight: 600; }
  .legend { display: flex; flex-wrap: wrap; gap: 6px 14px; justify-content: flex-end; max-width: 430px; }
  .legend span { display: inline-flex; align-items: center; gap: 7px; font-size: 12px; color: var(--fg-2); }
  .legend b { width: 9px; height: 9px; border-radius: 50%; display: inline-block; }
  /* theme bench: pick any of the 24 themes; pages and frame both wear it, in its own mode */
  .themepick { flex-basis: 100%; display: grid; gap: 8px; justify-items: end; margin-top: 8px; padding-top: 10px; border-top: 1px solid var(--line-soft); font-size: 12px; color: var(--fg-2); }
  .tp-row { display: flex; align-items: center; gap: 10px; flex-wrap: wrap; justify-content: flex-end; }
  .tp-k { font-style: normal; font: 500 10px/1 var(--mono); letter-spacing: .12em; text-transform: uppercase; color: var(--fg-3); }
  .tp-row strong { font: 600 13px/1 var(--ui); color: var(--fg); }
  .swatches { display: grid; grid-template-columns: repeat(6, auto); gap: 6px; justify-content: end; }
  .sw { display: flex; border-radius: 999px; padding: 2px; border: 1px solid var(--line); background: var(--ink-1); }
  .sw button { width: 26px; height: 20px; position: relative; background: var(--bg); border: 1px solid rgb(127 127 127 / 25%); }
  .sw button:first-child { border-radius: 999px 0 0 999px; border-right: 0; }
  .sw button:last-child { border-radius: 0 999px 999px 0; }
  .sw button::after { content: ""; position: absolute; left: 50%; top: 50%; width: 7px; height: 7px; margin: -3.5px 0 0 -3.5px; border-radius: 50%; background: var(--ac); }
  .sw button[aria-pressed="true"] { outline: 2px solid var(--fg); outline-offset: 1px; z-index: 1; }
  .sw:hover { border-color: var(--fg-3); }
  .seg { display: inline-flex; padding: 2px; border-radius: 8px; background: var(--ink-2); border: 1px solid var(--line); }
  .seg button { font: 600 11.5px/1 var(--ui); padding: 6px 10px; border-radius: 6px; color: var(--fg-3); }
  .seg button[aria-pressed="true"] { background: var(--ink-4); color: var(--fg); }
  .themepick small { color: var(--fg-3); font-size: 11px; text-align: right; max-width: 400px; }
  .layout-set { display: grid; gap: 6px; justify-items: end; padding-top: 8px; border-top: 1px dashed var(--line-soft); }
  /* One app: desktop with no browser window */
  .desk { position: absolute; inset: 0; background: radial-gradient(900px 500px at 80% 0%, #4a3a86, transparent 60%), radial-gradient(800px 600px at 0% 100%, #14584a, transparent 60%), #17181f; overflow: hidden; }
  #win.lf .desk { background: radial-gradient(900px 500px at 80% 0%, #d9cff8, transparent 60%), radial-gradient(800px 600px at 0% 100%, #cdebdf, transparent 60%), #e9e6df; }
  .desk .mb { height: 26px; display: flex; align-items: center; gap: 16px; padding: 0 14px; font-size: 12px; color: #eee; background: rgb(0 0 0 / 30%); backdrop-filter: blur(12px); }
  #win.lf .desk .mb { color: #111; background: rgb(255 255 255 / 40%); }
  .desk .mb .sp { flex: 1; }
  .desk .ear { position: absolute; right: 0; top: 64px; width: 38px; height: 52px; border-radius: 16px 0 0 16px; background: #08090c; display: grid; place-items: center; z-index: 2; }
  .desk .orb { width: 22px; height: 22px; border-radius: 50%; background: radial-gradient(circle at 35% 30%, #c9fff0, #22c58b 55%, #0c5a7a); box-shadow: 0 0 16px #22c58b; animation: breathe 1.6s ease-in-out infinite; }
  @keyframes breathe { 50% { transform: scale(1.12); } }
  .desk .drawer { position: absolute; right: 24px; top: 64px; width: 300px; padding: 11px 26px 11px 14px; border-radius: 16px 0 0 16px; background: #08090c; color: #e8eaf0; font: 500 12.5px/1.45 var(--mg-font); }
  .desk .drawer .st { font: 600 10px/1 var(--mono); letter-spacing: .12em; text-transform: uppercase; color: #7de3bd; margin-bottom: 6px; }
  .desk .drawer .route { margin-top: 8px; font-size: 11px; color: #9aa1b1; display: flex; gap: 6px; align-items: center; }
  .desk .drawer .route b { padding: 3px 8px; border-radius: 999px; background: var(--agent); color: #fff; }
  .desk .hud { position: absolute; left: 50%; top: 44%; width: min(520px, 70%); transform: translate(-50%, -50%); background: var(--mg-bg); color: var(--mg-ink); font-family: var(--mg-font); border: 1px solid var(--mg-line); border-radius: 20px; padding: 12px; box-shadow: 0 30px 70px -26px rgb(0 0 0 / 60%); }
  .desk .hud .row { display: flex; gap: 10px; align-items: center; padding: 11px 14px; border-radius: 14px; background: var(--mg-surface); border: 1px solid var(--mg-line); font-size: 13.5px; color: var(--mg-ink-2); }
  .desk .hud .chips { display: flex; gap: 6px; margin-top: 10px; flex-wrap: wrap; }
  .desk .hud .k { font: 700 10px/1 var(--mg-font); letter-spacing: .08em; text-transform: uppercase; color: var(--mg-ink-2); margin: 12px 4px 6px; }
  .desk .dock { position: absolute; left: 50%; bottom: 10px; transform: translateX(-50%); display: flex; gap: 9px; padding: 7px 11px; border-radius: 16px; background: rgb(255 255 255 / 22%); backdrop-filter: blur(10px); }
  .desk .dock i { width: 30px; height: 30px; border-radius: 8px; background: rgb(255 255 255 / 45%); position: relative; }
  .desk .dock i.mgd { background: var(--mg-coral, #ff6b6b); display: grid; place-items: center; color: #fff; font: 700 14px/1 var(--mg-display); font-style: normal; }
  .desk .dock i.mgd::after { content: ""; position: absolute; bottom: -6px; left: 50%; width: 4px; height: 4px; border-radius: 50%; background: #fff; transform: translateX(-50%); }
  .desk .opt-ctx { position: absolute; left: 7%; bottom: 74px; width: 250px; background: var(--mg-bg); color: var(--mg-ink); font: 500 12px/1.4 var(--mg-font); border: 1px solid var(--mg-line); border-radius: 14px; padding: 10px 12px; }
  .desk .opt-ctx b { display: block; font: 700 10px/1 var(--mg-font); letter-spacing: .08em; text-transform: uppercase; color: var(--mg-ink-2); margin-bottom: 6px; }

  /* the page around the prototype, light: used whenever the chosen theme is light */
  html[data-ui="light"] {
    --ink-0: #f5f3ee; --ink-1: #ffffff; --ink-2: #f0ede7; --ink-3: #e8e4dc; --ink-4: #dcd7cd;
    --line: #d6d0c5; --line-soft: #e6e1d8;
    --fg: #1b1a17; --fg-2: #55524b; --fg-3: #8a857b;
  }
  html[data-ui="light"] body { background: radial-gradient(1200px 600px at 15% -10%, rgb(143 114 255 / 7%), transparent 60%), radial-gradient(900px 500px at 110% 10%, rgb(255 107 107 / 5%), transparent 60%), var(--ink-0); }
  html[data-ui="light"] body::before { opacity: .03; }
  html[data-ui="light"] code { color: var(--fg-2); }
  html[data-ui="light"] :is(h1 em, .narr h2 em) { color: #6b4fe0; }
  html[data-ui="light"] .today .n-k { color: #cf3f3f; }
  html[data-ui="light"] .w-frame { color: #5a3fd0; }
  html[data-ui="light"] .w-tab { color: #c43a3a; }
  html[data-ui="light"] .w-panel { color: #1a7f78; }
  html[data-ui="light"] .w-overlay { color: #157a55; }
  html[data-ui="light"] .scene-btn[aria-current="step"] { border-color: rgb(107 79 224 / 50%); background: linear-gradient(180deg, rgb(143 114 255 / 10%), var(--ink-1)); }
  html[data-ui="light"] .win { box-shadow: 0 40px 80px -36px rgb(40 30 60 / 30%); }

  /* the frame, light: whenever the theme is light (light theme → light frame, dark theme → dark frame) */
  #win.lf .strip { --d: var(--fg-3); background: linear-gradient(90deg, color-mix(in srgb, var(--d) 16%, var(--ink-1)), var(--ink-1)); border-color: color-mix(in srgb, var(--d) 40%, transparent); color: color-mix(in srgb, var(--d) 45%, var(--fg)); }
  #win.lf .strip.needs { --d: var(--needs); } #win.lf .strip.you { --d: var(--you); } #win.lf .strip.agent { --d: var(--agent); }
  #win.lf .strip.done { --d: var(--done); } #win.lf .strip.peer { --d: var(--peer); } #win.lf .strip.rec { --d: var(--rec); }
  #win.lf .strip .sbtn { border-color: rgb(0 0 0 / 14%); background: rgb(255 255 255 / 70%); }
  #win.lf .wheel { background: rgb(0 0 0 / 6%); border-color: rgb(0 0 0 / 10%); }
  #win.lf .wheel button { color: rgb(0 0 0 / 50%); }
  #win.lf .wheel button.held { color: #0c0d10; }
  #win.lf .wheel[data-held="agent"] button.held { color: #fff; }
  #win.lf .drv.app { color: var(--fg-2); }
  #win.lf .face.me { background: #dfe4ee; color: #2b3242; }
  #win.lf :is(.face.mini, .ring .where) { background: #ffe3e3; }
  #win.lf .face.pri { background: #d3f3e5; color: #17694c; }
  #win.lf .verbs span.on.ask { background: var(--agent); color: #fff; }
  #win.lf .pill.no { background: rgb(0 0 0 / 5%); }
  #win.lf .param { color: #5a3fd0; }
  #win.lf .coach { background: #f1fbf6; color: #0f3a2a; box-shadow: 0 20px 40px -14px rgb(15 58 42 / 30%); }
  #win.lf .coach p { color: #3d6b58; }
  #win.lf .coach .bar i { background: rgb(0 0 0 / 10%); }
  #win.lf .coach .acts .btn { background: #fff; border-color: rgb(0 0 0 / 12%); }
  #win.lf .toast { background: #fff5f5; color: #5c1d1d; box-shadow: 0 20px 50px -14px rgb(92 29 29 / 30%); }
  #win.lf .toast .msg small { color: #a35b5b; }
  #win.lf :is(.plan, .pop, .sheet) { box-shadow: 0 30px 60px -22px rgb(30 25 50 / 30%); }
  /* driver chips on a light frame: opaque tint + darkened text, so they read on any theme surface */
  #win.lf :is(.drv.you, .pill.ok) { --d: var(--you); } #win.lf .drv.agent { --d: var(--agent); }
  #win.lf :is(.drv.needs, .pill.ask, .steps-preview i.ask) { --d: var(--needs); } #win.lf .drv.done { --d: var(--done); }
  #win.lf .drv.peer { --d: var(--peer); } #win.lf .drv.rec { --d: var(--rec); }
  #win.lf :is(.drv.you, .drv.agent, .drv.needs, .drv.done, .drv.peer, .drv.rec, .pill.ok, .pill.ask, .steps-preview i.ask) { background: color-mix(in srgb, var(--d) 20%, #fff); color: color-mix(in srgb, var(--d) 58%, #000); }

  /* ---------- scene rail ---------- */
  .scenes { display: grid; grid-template-columns: repeat(12, minmax(0, 1fr)); gap: 5px; margin-bottom: 16px; counter-reset: sc; }
  .scene-btn { text-align: left; padding: 9px 10px 10px; border-radius: var(--r-md); border: 1px solid var(--line-soft); background: var(--ink-1); display: grid; gap: 2px; transition: border-color .18s, background .18s; position: relative; overflow: hidden; min-width: 0; }
  .scene-btn::before { counter-increment: sc; content: counter(sc, decimal-leading-zero); font: 500 10px/1 var(--mono); color: var(--fg-3); }
  .scene-btn strong { font-size: 12.5px; font-weight: 600; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
  .scene-btn small { font-size: 11px; color: var(--fg-3); line-height: 1.25; }
  .scene-btn:hover { border-color: var(--line); background: var(--ink-2); }
  .scene-btn[aria-current="step"] { border-color: rgb(143 114 255 / 55%); background: linear-gradient(180deg, rgb(143 114 255 / 12%), var(--ink-1)); }
  .scene-btn[aria-current="step"]::after { content: ""; position: absolute; left: 0; right: 0; bottom: 0; height: 2px; background: var(--agent); }

  .studio { display: grid; grid-template-columns: minmax(0, 1fr) 340px; gap: 18px; align-items: start; }

  /* ---------- browser window ---------- */
  .win { position: relative; border-radius: var(--r-xl); overflow: hidden; background: var(--ink-1); border: 1px solid var(--line); box-shadow: 0 40px 80px -30px rgb(0 0 0 / 70%); display: flex; flex-direction: column; height: 780px; }
  #overlay { position: absolute; inset: 0; pointer-events: none; z-index: 25; }
  #overlay > * { pointer-events: auto; }
  .topbar { display: flex; align-items: flex-end; gap: 10px; padding: 9px 12px 0; background: var(--ink-2); border-bottom: 1px solid var(--line-soft); }
  .lights { display: flex; gap: 7px; padding: 0 4px 11px; }
  .lights i { width: 12px; height: 12px; border-radius: 50%; display: block; }
  .lights i:nth-child(1) { background: #ff5f57; } .lights i:nth-child(2) { background: #febc2e; } .lights i:nth-child(3) { background: #28c840; }
  .tabs { display: flex; gap: 3px; flex: 1; min-width: 0; overflow: hidden; }
  .tab { display: flex; align-items: center; gap: 7px; height: 35px; padding: 0 10px; border-radius: 10px 10px 0 0; color: var(--fg-2); font-size: 12.5px; font-weight: 500; min-width: 0; max-width: 220px; flex: 0 1 220px; white-space: nowrap; border: 1px solid transparent; border-bottom: 0; animation: tabIn .35s cubic-bezier(.2,.9,.3,1.2) both; }
  .tab.pin { flex: 0 0 auto; max-width: none; padding: 0 10px; }
  @keyframes tabIn { from { transform: translateY(8px); opacity: 0; } }
  .tab .t { overflow: hidden; text-overflow: ellipsis; flex: 1; }
  .tab.active { background: var(--ink-1); color: var(--fg); border-color: var(--line-soft); }
  .tab .fav { width: 16px; text-align: center; font-size: 12px; flex: none; }
  .mglogo { width: 16px; height: 16px; border-radius: 5px; background: var(--mg-coral); display: grid; place-items: center; color: var(--mg-on-accent); font: 700 9.5px/1 var(--mg-display); flex: none; }
  .drv { flex: none; height: 18px; padding: 0 6px 0 4px; border-radius: 999px; display: inline-flex; align-items: center; gap: 4px; font: 600 10px/1 var(--ui); background: var(--ink-3); color: var(--fg-2); }
  .drv::before { content: ""; width: 7px; height: 7px; border-radius: 50%; background: currentColor; }
  .drv.you { color: var(--you); background: var(--you-dim); }
  .drv.agent { color: var(--agent); background: var(--agent-dim); }
  .drv.needs { color: var(--needs); background: var(--needs-dim); animation: pulse 1.6s infinite; }
  .drv.done { color: var(--done); background: var(--done-dim); }
  .drv.peer { color: var(--peer); background: var(--peer-dim); }
  .drv.app { color: #cbd1dc; background: var(--ink-4); }
  .drv.rec { color: var(--rec); background: rgb(255 77 94 / 15%); }
  .drv.rec::before { animation: blink 1.2s steps(1) infinite; }
  @keyframes pulse { 50% { box-shadow: 0 0 12px rgb(245 165 36 / 45%); } }
  .tab.run { border-style: dashed; border-color: rgb(143 114 255 / 35%); }
  .tab.run.active { border-style: solid; }
  .tab.needs-state { border-color: rgb(245 165 36 / 55%); }
  .newtab { width: 28px; height: 28px; border-radius: 7px; color: var(--fg-3); margin-bottom: 4px; flex: none; }
  .newtab:hover { background: var(--ink-3); }
  .circle { display: flex; align-items: center; gap: 8px; padding-bottom: 7px; }
  .faces { display: flex; }
  .face { width: 24px; height: 24px; border-radius: 50%; display: grid; place-items: center; font: 700 10px/1 var(--ui); border: 2px solid var(--ink-2); margin-left: -6px; position: relative; }
  .face:first-child { margin-left: 0; }
  .face.me { background: #2b3242; color: #dfe4ee; }
  .face.mini { background: #3a2026; color: var(--peer); }
  .face.pri { background: #233a33; color: #8ff0c9; }
  .face .on { position: absolute; right: -2px; bottom: -2px; width: 8px; height: 8px; border-radius: 50%; background: var(--you); border: 2px solid var(--ink-2); }
  .face .on.sleep { background: var(--fg-3); }
  .circle-label { font-size: 11px; color: var(--fg-3); }

  .navbar { display: flex; align-items: center; gap: 8px; padding: 7px 12px; background: var(--ink-1); border-bottom: 1px solid var(--line-soft); position: relative; z-index: 5; }
  .navbtn { width: 28px; height: 28px; border-radius: 7px; color: var(--fg-2); display: grid; place-items: center; }
  .navbtn:hover { background: var(--ink-3); }
  .omni { flex: 1; height: 34px; display: flex; align-items: center; gap: 8px; padding: 0 6px; background: var(--ink-2); border: 1px solid var(--line); border-radius: 10px; font-size: 13px; min-width: 0; transition: border-color .2s, box-shadow .2s; }
  .omni.focus { border-color: var(--agent); box-shadow: 0 0 0 3px var(--agent-dim); background: var(--ink-1); }
  .verbs { display: flex; gap: 2px; background: var(--ink-0); padding: 2px; border-radius: 7px; flex: none; }
  .verbs span { font: 600 10.5px/1 var(--ui); padding: 5px 7px; border-radius: 5px; color: var(--fg-3); }
  .verbs span.on { background: var(--ink-4); color: var(--fg); }
  .verbs span.on.do { background: var(--agent); color: var(--mg-on-accent); }
  .verbs span.on.teach { background: var(--you); color: #04241a; }
  .verbs span.on.ask { background: #e9e6ff; color: #2a1d6b; }
  .url { flex: 1; min-width: 0; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; color: var(--fg-3); }
  .url b { color: var(--fg); font-weight: 600; }
  .url .typed { color: var(--fg); }
  .url .caret { display: inline-block; width: 1.5px; height: 15px; background: var(--agent); vertical-align: -3px; animation: blink 1s steps(1) infinite; margin-left: 1px; }
  @keyframes blink { 50% { opacity: 0; } }
  .omni-chip { flex: none; font: 600 10.5px/1 var(--ui); padding: 5px 8px; border-radius: 6px; background: var(--ink-3); color: var(--fg-2); white-space: nowrap; }
  .mbtn { height: 30px; display: inline-flex; align-items: center; gap: 7px; padding: 0 10px; border-radius: 8px; border: 1px solid var(--line); background: var(--ink-2); font-size: 12px; font-weight: 600; color: var(--fg-2); position: relative; }
  .mbtn.on { border-color: var(--agent); color: var(--fg); background: var(--agent-dim); }
  .badge { position: absolute; top: -5px; right: -5px; min-width: 16px; height: 16px; border-radius: 999px; background: var(--needs); color: #2a1a00; font: 700 9.5px/16px var(--ui); text-align: center; padding: 0 4px; }

  /* frame strips: wheel and capture */
  .strip { display: none; align-items: center; gap: 14px; padding: 7px 14px; font-size: 12.5px; border-bottom: 1px solid; min-height: 42px; }
  .strip.show { display: flex; }
  .strip .msg { flex: 1; min-width: 0; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
  .strip .msg b { font-weight: 600; }
  .strip .msg span { opacity: .75; margin-left: 6px; }
  .strip.needs { background: linear-gradient(90deg, #2a1d07, #1a150c); border-color: rgb(245 165 36 / 40%); color: #fde7b8; }
  .strip.you { background: linear-gradient(90deg, #072a1e, #0d1a16); border-color: rgb(34 197 139 / 40%); color: #c9f7e3; }
  .strip.agent { background: linear-gradient(90deg, #1d1538, #15131f); border-color: rgb(143 114 255 / 40%); color: #e3dcff; }
  .strip.done { background: linear-gradient(90deg, #0a2140, #0f161f); border-color: rgb(90 169 255 / 40%); color: #d3e7ff; }
  .strip.peer { background: linear-gradient(90deg, #33141a, #1c1214); border-color: rgb(255 107 107 / 40%); color: #ffd9d9; }
  .strip.rec { background: linear-gradient(90deg, #2e0f14, #1a1113); border-color: rgb(255 77 94 / 35%); color: #ffd8dc; }
  .recdot { width: 9px; height: 9px; border-radius: 50%; background: var(--rec); box-shadow: 0 0 0 4px rgb(255 77 94 / 20%); animation: blink 1.2s steps(1) infinite; flex: none; }
  .strip .sbtn { height: 26px; padding: 0 10px; border-radius: 7px; font-size: 11.5px; font-weight: 600; border: 1px solid rgb(255 255 255 / 16%); background: rgb(255 255 255 / 6%); }
  .wheel { display: inline-grid; grid-template-columns: 1fr 1fr; position: relative; background: rgb(0 0 0 / 35%); border-radius: 999px; padding: 3px; border: 1px solid rgb(255 255 255 / 10%); flex: none; }
  .wheel button { position: relative; z-index: 1; padding: 5px 13px; font-size: 11.5px; font-weight: 700; border-radius: 999px; letter-spacing: .03em; color: rgb(255 255 255 / 60%); }
  .wheel button.held { color: #0c0d10; }
  .wheel .knob { position: absolute; top: 3px; bottom: 3px; left: 3px; width: calc(50% - 3px); border-radius: 999px; transition: transform .35s cubic-bezier(.3,1.3,.5,1), background .3s, width .3s, left .3s; }
  .wheel[data-held="you"] .knob { background: var(--you); transform: translateX(0); }
  .wheel[data-held="agent"] .knob { background: var(--agent); transform: translateX(100%); }
  .wheel[data-held="none"] .knob { background: var(--needs); width: 14px; left: calc(50% - 7px); }
  .wheel[data-held="agent"] button.held { color: #fff; }

  /* ---------- body: loom + stage + thread ---------- */
  .body { flex: 1; display: grid; grid-template-columns: auto minmax(0, 1fr) auto; min-height: 0; position: relative; }
  .loom { width: 58px; background: var(--ink-2); border-right: 1px solid var(--line-soft); display: flex; flex-direction: column; gap: 4px; padding: 10px 8px; overflow: hidden; transition: width .35s cubic-bezier(.2,.9,.3,1); }
  .loom.open { width: 262px; }
  .lsect { font: 500 9.5px/1 var(--mono); letter-spacing: .12em; text-transform: uppercase; color: var(--fg-3); padding: 10px 6px 4px; white-space: nowrap; height: 24px; }
  #win:not(.tabs-left) .loom .lsect:first-child { display: none; }
  .loom:not(.open) .lsect { color: transparent; border-top: 1px solid var(--line-soft); height: 10px; padding: 0; margin: 6px 4px 2px; }
  .room { text-align: left; display: grid; grid-template-columns: 26px minmax(0, 1fr) auto; gap: 10px; align-items: center; height: 34px; padding: 0 8px 0 7px; border-radius: 9px; color: var(--fg-2); font-size: 13px; white-space: nowrap; position: relative; }
  .room:hover { background: var(--ink-3); color: var(--fg); }
  .room.on { background: var(--ink-3); color: var(--fg); }
  .room .ic { width: 26px; height: 26px; display: grid; place-items: center; font-size: 14px; }
  .room .lab, .room .cnt { opacity: 0; transition: opacity .2s; }
  .loom.open .room .lab, .loom.open .room .cnt { opacity: 1; }
  .room .cnt { font: 600 10.5px/1 var(--ui); padding: 3px 6px; border-radius: 999px; background: var(--ink-4); color: var(--fg-2); }
  .room .cnt.warn { background: var(--needs); color: #2a1a00; }
  .room .cnt.rec { background: var(--rec); color: #fff; }
  .loom:not(.open) .room .dotc { position: absolute; left: 27px; top: 5px; width: 8px; height: 8px; border-radius: 50%; border: 2px solid var(--ink-2); }
  .loom.open .room .dotc { display: none; }
  .lane { display: grid; grid-template-columns: 34px minmax(0, 1fr); gap: 10px; align-items: center; padding: 3px 4px; border-radius: 10px; white-space: nowrap; animation: tabIn .35s cubic-bezier(.2,.9,.3,1.2) both; }
  .loom.open .lane { background: var(--ink-1); border: 1px solid var(--line-soft); padding: 7px; align-items: start; }
  .ring { width: 34px; height: 34px; border-radius: 50%; display: grid; place-items: center; position: relative; font: 700 11px/1 var(--ui); flex: none; }
  .ring svg { position: absolute; inset: 0; transform: rotate(-90deg); }
  .ring .track { stroke: var(--ink-4); }
  .ring .arc { stroke-linecap: round; transition: stroke-dashoffset .6s; }
  .ring.agent { color: var(--agent); } .ring.agent .arc { stroke: var(--agent); }
  .ring.needs { color: var(--needs); } .ring.needs .arc { stroke: var(--needs); }
  .ring.needs::after { content: ""; position: absolute; inset: -3px; border-radius: 50%; border: 1.5px solid var(--needs); animation: halo 1.6s infinite; }
  @keyframes halo { from { transform: scale(.9); opacity: .9; } to { transform: scale(1.25); opacity: 0; } }
  .ring.done { color: var(--done); } .ring.done .arc { stroke: var(--done); }
  .ring.sleep { color: var(--fg-3); } .ring.sleep .arc { stroke: var(--fg-3); stroke-dasharray: 2 4 !important; }
  .ring.you { color: var(--you); } .ring.you .arc { stroke: var(--you); }
  .ring.rec { color: var(--rec); } .ring.rec .arc { stroke: var(--rec); }
  .ring .where { position: absolute; right: -3px; bottom: -3px; width: 14px; height: 14px; border-radius: 50%; background: #3a2026; color: var(--peer); font: 700 7.5px/10px var(--ui); text-align: center; border: 2px solid var(--ink-2); }
  .lane-info { opacity: 0; transition: opacity .2s; min-width: 0; }
  .loom.open .lane-info { opacity: 1; }
  .lane-info strong { display: block; font-size: 12.5px; overflow: hidden; text-overflow: ellipsis; }
  .lane-info span { display: block; font-size: 11.5px; color: var(--fg-3); overflow: hidden; text-overflow: ellipsis; }
  .thumb { margin-top: 8px; height: 70px; border-radius: 7px; background: #f6f8fb; position: relative; overflow: hidden; border: 1px solid var(--line); }
  .thumb .tb { position: absolute; left: 8px; right: 8px; height: 6px; border-radius: 3px; background: #dfe5ee; }
  .thumb .cur { position: absolute; width: 9px; height: 9px; border-radius: 50%; background: var(--agent); box-shadow: 0 0 0 4px rgb(143 114 255 / 25%); animation: wander 3s ease-in-out infinite; }
  @keyframes wander { 0%,100% { left: 20%; top: 30%; } 40% { left: 62%; top: 52%; } 70% { left: 40%; top: 70%; } }
  .loom-toggle { margin-top: auto; height: 26px; border-radius: 7px; color: var(--fg-3); font-size: 12px; text-align: left; padding: 0 10px; white-space: nowrap; flex: none; }
  .loom-toggle:hover { background: var(--ink-3); color: var(--fg); }
  .appicon { width: 26px; height: 26px; border-radius: 8px; display: grid; place-items: center; font-size: 12px; background: var(--ink-4); }
  .loom { overflow-y: auto; scrollbar-width: none; }
  .loom::-webkit-scrollbar { display: none; }
  /* ---------- page: new tab = feed ---------- */
  .nt { min-height: 100%; background: var(--mg-bg); color: var(--mg-ink); font-family: var(--mg-font); padding: 30px 22px 48px; }
  .nt-col { max-width: 640px; margin: 0 auto; }
  .nt-greet { font: 600 26px/1.15 var(--mg-display); text-align: center; letter-spacing: -.01em; }
  .nt-sub { text-align: center; color: var(--mg-ink-2); font-size: 13px; margin: 4px 0 16px; }
  .fakebox { background: var(--mg-card); border: 1px solid var(--mg-line); border-radius: 20px; padding: 10px 12px 12px; box-shadow: 0 10px 30px -18px rgb(120 80 40 / 35%); }
  .fb-verbs { display: flex; gap: 4px; }
  .fb-verbs span { font: 700 11px/1 var(--mg-font); padding: 6px 10px; border-radius: 999px; color: var(--mg-ink-2); background: var(--mg-surface); }
  .fb-verbs span.on { background: var(--mg-ink); color: var(--mg-bg); }
  .fakebox .ph { color: var(--mg-ink-2); font-size: 15px; padding: 10px 4px 12px; }
  .fb-sugg { display: flex; flex-wrap: wrap; gap: 6px; }
  .fb-sugg button { font: 600 12px/1 var(--mg-font); padding: 7px 10px; border-radius: 999px; border: 1px solid var(--mg-line); background: var(--mg-bg); color: var(--mg-ink); text-align: left; }
  .fb-sugg button b { font-weight: 700; color: var(--mg-coral-ink); margin-right: 4px; }
  .feed-h { display: flex; align-items: center; gap: 6px; margin: 22px 0 10px; flex-wrap: wrap; }
  .feed-h span { font: 700 12px/1 var(--mg-font); padding: 6px 10px; border-radius: 999px; color: var(--mg-ink-2); }
  .feed-h span.on { background: var(--mg-ink); color: var(--mg-bg); }
  .feed-h span em { font-style: normal; background: color-mix(in srgb, #f5a524 30%, var(--mg-card)); color: color-mix(in srgb, #c27400 75%, var(--mg-ink)); border-radius: 999px; padding: 1px 6px; margin-left: 4px; font-size: 10.5px; }
  .post { background: var(--mg-card); border: 1px solid var(--mg-line); border-radius: 16px; padding: 14px 16px; display: grid; grid-template-columns: 34px minmax(0, 1fr); gap: 12px; margin-bottom: 10px; position: relative; }
  .post.needs { box-shadow: inset 3px 0 0 var(--needs); }
  .post .pav { width: 34px; height: 34px; border-radius: 50%; display: grid; place-items: center; font: 700 12px/1 var(--mg-display); color: var(--mg-on-accent); }
  .post .who { font-size: 12px; color: var(--mg-ink-2); margin-bottom: 3px; }
  .post .who b { color: var(--mg-ink); font-weight: 700; }
  .post strong { display: block; font: 600 15px/1.3 var(--mg-display); margin-bottom: 3px; }
  .post p { font-size: 13px; color: var(--mg-ink-2); }
  .post blockquote { margin-top: 8px; padding: 9px 12px; border-radius: 10px; background: var(--mg-surface); font-size: 12.5px; color: var(--mg-ink-2); }
  .post .acts { margin-top: 10px; }
  .post .spark { margin-top: 8px; width: 100%; height: 44px; display: block; }
  .post .head { display: flex; align-items: center; gap: 8px; font-size: 12px; color: var(--mg-ink-2); margin-bottom: 4px; }
  .post .head b { color: var(--mg-ink); font-weight: 700; }
  .post .head .sp { flex: 1; }
  .stp { font: 700 10.5px/1 var(--mg-font); padding: 4px 8px; border-radius: 999px; display: inline-flex; align-items: center; gap: 5px; white-space: nowrap; }
  .stp.discuss { background: color-mix(in srgb, var(--mg-plum) 18%, var(--mg-card)); color: color-mix(in srgb, var(--mg-plum) 70%, var(--mg-ink)); }
  .stp.working { background: color-mix(in srgb, var(--mg-teal) 18%, var(--mg-card)); color: color-mix(in srgb, var(--mg-teal) 70%, var(--mg-ink)); }
  .stp.working::before { content: ""; width: 6px; height: 6px; border-radius: 50%; background: #2bb3a8; animation: blink 1.4s steps(1) infinite; }
  .stp.waiting { background: color-mix(in srgb, #f5a524 22%, var(--mg-card)); color: color-mix(in srgb, #c27400 75%, var(--mg-ink)); }
  .stp.delivered { background: color-mix(in srgb, #5aa9ff 20%, var(--mg-card)); color: color-mix(in srgb, #2f7fe0 75%, var(--mg-ink)); }
  .stp.look { background: var(--mg-surface); color: var(--mg-ink-2); }
  .xch { display: grid; gap: 4px; margin-top: 6px; font-size: 12.5px; }
  .xch div { color: var(--mg-ink-2); }
  .xch div b { color: var(--mg-ink); font-weight: 700; margin-right: 4px; }
  .work { margin-top: 10px; border-top: 1px dashed var(--mg-line); padding-top: 8px; display: grid; gap: 2px; }
  .work .sum { font: 700 11.5px/1 var(--mg-font); color: var(--mg-ink-2); margin-bottom: 4px; }
  .wrow { display: grid; grid-template-columns: 16px minmax(0, 1fr) auto; gap: 8px; align-items: center; font-size: 12.5px; padding: 3px 0 3px 10px; border-left: 2px solid var(--mg-line); }
  .wrow .s { font-size: 12px; text-align: center; }
  .wrow .m { font: 600 10.5px/1 var(--mg-font); color: var(--mg-ink-2); white-space: nowrap; }
  .wrow .lanechip { font: 700 10px/1 var(--ui); padding: 3px 6px; border-radius: 999px; background: color-mix(in srgb, #8f72ff 18%, var(--mg-card)); color: color-mix(in srgb, #6b4fe0 75%, var(--mg-ink)); }
  .foot { display: flex; align-items: center; gap: 10px; margin-top: 10px; flex-wrap: wrap; }
  .foot .avs { display: flex; }
  .foot .avs i { width: 20px; height: 20px; border-radius: 50%; display: grid; place-items: center; font: 700 9px/1 var(--mg-display); font-style: normal; color: var(--mg-on-accent); border: 2px solid var(--mg-card); margin-left: -5px; }
  .foot .avs i:first-child { margin-left: 0; }
  .foot .meta { font: 600 11px/1 var(--mg-font); color: var(--mg-ink-2); }
  .foot .sp { flex: 1; }
  .updates { display: flex; justify-content: center; margin: -2px 0 10px; }
  .updates button { font: 700 12px/1 var(--mg-font); padding: 7px 12px; border-radius: 999px; background: var(--mg-ink); color: var(--mg-bg); box-shadow: 0 6px 16px -8px rgb(0 0 0 / 40%); }
  .post .why { font: 600 10.5px/1 var(--mg-font); color: var(--mg-ink-2); background: var(--mg-surface); border-radius: 999px; padding: 4px 8px; display: inline-block; margin-top: 8px; }

  .stage { position: relative; min-width: 0; overflow: hidden; background: #fff; }
  .stage-inner { position: absolute; inset: 0; overflow: auto; animation: fade .3s ease both; }
  @keyframes fade { from { opacity: 0; } }
  .dim { filter: saturate(.6) brightness(.55); }
  /* tape */
  .tape { display: none; background: var(--ink-2); border-top: 1px solid var(--line-soft); padding: 10px 14px 12px; }
  .tape.show { display: block; }
  .tape-head { display: flex; align-items: center; gap: 12px; margin-bottom: 9px; font-size: 12px; }
  .tape-head .t { font: 500 10px/1 var(--mono); letter-spacing: .12em; text-transform: uppercase; color: var(--fg-3); white-space: nowrap; }
  .tape-head .cap { flex: 1; color: var(--fg-2); min-width: 0; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
  .tape-head .cap b { color: var(--fg); font-weight: 600; }
  .reel { display: grid; grid-auto-flow: column; grid-auto-columns: minmax(0, 1fr); gap: 4px; }
  .frame { height: 46px; border-radius: 7px; background: var(--ink-1); border: 1px solid var(--line-soft); display: grid; align-content: space-between; padding: 6px 8px 6px 10px; text-align: left; position: relative; overflow: hidden; }
  .frame::before { content: ""; position: absolute; left: 0; top: 0; bottom: 0; width: 3px; background: var(--agent); }
  .frame.h::before { background: var(--you); }
  .frame.f::before { background: var(--done); }
  .frame small { font: 500 9.5px/1 var(--mono); color: var(--fg-3); }
  .frame span { font-size: 11.5px; color: var(--fg-2); white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
  .frame.sel { border-color: var(--fg-2); background: var(--ink-3); }
  .frame.sel span { color: var(--fg); }

  /* narration */
  .narr { position: sticky; top: 16px; display: grid; gap: 12px; }
  .card { background: var(--ink-1); border: 1px solid var(--line-soft); border-radius: var(--r-lg); padding: 18px; }
  .n-k { font: 500 10.5px/1 var(--mono); letter-spacing: .14em; text-transform: uppercase; color: var(--fg-3); }
  .narr h2 { font: 400 30px/1.05 var(--display); margin: 8px 0 10px; }
  .narr h2 em { color: #cbbcff; }
  .narr p { color: var(--fg-2); font-size: 13.5px; }
  .narr p + p { margin-top: 9px; }
  .narr strong { color: var(--fg); font-weight: 600; }
  .today { border-color: rgb(255 107 107 / 25%); background: linear-gradient(180deg, rgb(255 107 107 / 6%), var(--ink-1)); }
  .today .n-k { color: #ff9a9a; }
  .today p { font-size: 12.5px; margin-top: 8px; }
  .under { border-style: dashed; }
  .under p { font-size: 12.5px; margin-top: 8px; }
  .navrow { display: flex; gap: 8px; }
  .navrow .btn { flex: 1; justify-content: center; }

  /* ---------- sections ---------- */
  .section { margin-top: 64px; }
  .section > .kicker { margin-bottom: 10px; }
  .section h3 { font: 400 38px/1.05 var(--display); margin-bottom: 10px; }
  .section .lede { margin-bottom: 24px; }
  .model { display: grid; grid-template-columns: 1.05fr 1fr; gap: 18px; }
  .flow { padding: 24px; }
  .flow svg { width: 100%; height: auto; display: block; }
  .prims { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 12px; }
  .prim { padding: 16px; }
  .prim h4 { font-size: 14.5px; font-weight: 600; display: flex; align-items: center; gap: 8px; margin-bottom: 5px; }
  .prim h4 i { width: 8px; height: 8px; border-radius: 50%; display: inline-block; }
  .prim p { color: var(--fg-2); font-size: 13px; }
  .prim p em { color: var(--fg); font-style: normal; font-weight: 500; }

  .placement { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 12px; margin-bottom: 18px; }
  .place { padding: 16px; }
  .place h4 { font-size: 14px; font-weight: 600; margin: 6px 0 4px; }
  .place p { color: var(--fg-2); font-size: 12.5px; }
  .map-table { width: 100%; border-collapse: collapse; font-size: 13px; background: var(--ink-1); border: 1px solid var(--line-soft); border-radius: var(--r-lg); overflow: hidden; }
  .map-table th, .map-table td { text-align: left; padding: 11px 14px; border-top: 1px solid var(--line-soft); vertical-align: top; }
  .map-table th { font: 500 10.5px/1 var(--mono); letter-spacing: .1em; text-transform: uppercase; color: var(--fg-3); background: var(--ink-2); border-top: 0; }
  .map-table td:first-child { font-weight: 600; white-space: nowrap; }
  .map-table td:first-child small { display: block; font: 400 11px/1.3 var(--mono); color: var(--fg-3); margin-top: 3px; }
  .map-table td { color: var(--fg-2); }
  .map-table td b { color: var(--fg); font-weight: 600; }
  .where-tag { display: inline-block; font: 600 10.5px/1 var(--ui); padding: 4px 7px; border-radius: 5px; white-space: nowrap; }
  .w-frame { background: var(--agent-dim); color: #cbbcff; }
  .w-tab { background: rgb(255 107 107 / 13%); color: #ffb3b3; }
  .w-panel { background: rgb(78 205 196 / 13%); color: #8fe6df; }
  .w-overlay { background: var(--you-dim); color: #8ff0c9; }
  .w-keep { background: var(--ink-3); color: var(--fg-2); }

  .map { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 12px; }
  .map .card h4 { font-size: 14px; font-weight: 600; margin-bottom: 8px; }
  .map .card ul { list-style: none; display: grid; gap: 7px; }
  .map .card li { font-size: 12.5px; color: var(--fg-2); padding-left: 14px; position: relative; }
  .map .card li::before { content: ""; position: absolute; left: 0; top: 8px; width: 5px; height: 5px; border-radius: 50%; background: var(--fg-3); }
  .tagline { font: 500 10px/1 var(--mono); letter-spacing: .1em; text-transform: uppercase; padding: 4px 7px; border-radius: 5px; background: var(--ink-3); color: var(--fg-3); display: inline-block; margin-bottom: 10px; }
  .qs { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 12px; }
  .qs .card strong { display: block; font-size: 14px; margin-bottom: 6px; }
  .qs .card p { color: var(--fg-2); font-size: 13px; }

  @media (max-width: 1240px) {
    .studio { grid-template-columns: 1fr; }
    .narr { position: static; grid-template-columns: 1fr 1fr; }
    .narr .navrow { grid-column: 1 / -1; }
    .scenes { grid-template-columns: repeat(6, minmax(0, 1fr)); }
    .model, .map, .qs { grid-template-columns: 1fr; }
    .placement { grid-template-columns: repeat(2, minmax(0, 1fr)); }
  }
  @media (max-width: 760px) {
    .deck { padding: 24px 16px 64px; }
    .head { grid-template-columns: 1fr; }
    .legend { justify-content: flex-start; }
    .scenes { grid-template-columns: repeat(3, minmax(0, 1fr)); }
    .narr { grid-template-columns: 1fr; }
    .win { height: 660px; }
    .circle-label, .mbtn .lbl, .verbs { display: none; }
    .thread.open { width: 0; }
    .prims, .placement, .mg-feed { grid-template-columns: 1fr; }
    .appview { grid-template-columns: 1fr; }
    .app-side { display: none; }
    .plan { left: 12px; right: 12px; }
    .map-table-wrap { overflow-x: auto; }
  }
  @media (prefers-reduced-motion: reduce) { *, *::before, *::after { animation: none !important; transition: none !important; } }
  /* Drop study additions. Chrome, driver hues, narration and theme bench follow Study 4. */
  :root { --fg-3: #9198aa; --accent-button: #6547d1; }
  html[data-ui="light"] { --fg-3: #625e55; }
  [hidden] { display: none !important; }
  a { color: inherit; text-underline-offset: .18em; }
  :is(button, a, input):focus-visible { outline: 2px solid var(--focus, #6547d1); outline-offset: 3px; }
  html[data-ui="dark"] { --focus: #b8a5ff; }
  .head { grid-template-columns: minmax(0, 1fr) minmax(300px, 348px); align-items: end; }
  .head h1 { font-size: clamp(40px, 5vw, 68px); }
  .modebench { display: grid; gap: 8px; align-content: end; }
  .modepick { display: grid; grid-template-columns: repeat(3, 1fr); padding: 4px; gap: 3px; background: var(--ink-2); border: 1px solid var(--line); border-radius: 12px; }
  .modepick button { padding: 8px 5px; border-radius: 8px; font-weight: 700; color: var(--fg-2); }
  .modepick button[aria-pressed="true"] { color: var(--fg); background: var(--ink-1); box-shadow: 0 1px 3px #0002; }
  .modepick button:hover { color: var(--fg); }
  .modebench, .modebench .themepick { min-width: 0; }
  .modebench .themepick { justify-self: stretch; width: 100%; }
  .modebench .swatches { grid-template-columns: repeat(6, minmax(0,1fr)); gap: 5px; width: 100%; }
  .modebench .sw { min-width: 0; }
  .modebench .sw button { width: 50%; min-width: 0; }
  .tp-row strong { margin-left: 0; }
  .scenes { grid-template-columns: repeat(7, minmax(0, 1fr)); }
  .scene-btn { grid-template-columns: auto minmax(0, 1fr); column-gap: 7px; align-items: center; padding: 8px 9px; }
  .scene-btn::before { grid-row: 1; }
  .scene-btn strong { white-space: normal; line-height: 1.12; }
  .studio { grid-template-columns: minmax(0, 1fr) 298px; }
  .win { height: 694px; --mg-ui-accent: #a72c46; --mg-ui-on: #fff; }
  #win:not(.lf) { --mg-ui-accent: #ffa7ad; --mg-ui-on: #2a1420; }
  #win { --paper-edge: color-mix(in srgb, var(--mg-ink) 15%, var(--mg-card)); }
  .win :is(.url,.tab .t) { color: var(--fg); }
  .navbtn { flex: none; }
  .url { display: flex; align-items: center; }
  .url input { flex: 1; min-width: 0; width: 100%; color: var(--fg); background: transparent; border: 0; padding: 3px 5px; font: inherit; }
  .url input::placeholder { color: var(--fg-2); opacity: 1; }
  .omni:focus-within { border-color: var(--focus, #6547d1); }
  .omni-chip.echo { color: var(--fg); }
  .mic { flex: none; width: 25px; height: 25px; color: var(--fg); border-radius: 7px; font-size: 13px; touch-action: manipulation; }
  .mic:hover, .mic[data-recording="true"] { background: var(--ink-3); }
  .mic[data-recording="true"] { box-shadow: inset 0 0 0 2px var(--rec); }
  .verbs button { font: 650 11px/1 var(--ui); padding: 5px 7px; border-radius: 5px; color: var(--fg-2); }
  .verbs button[aria-pressed="true"] { background: var(--ink-4); color: var(--fg); }
  .verbs button[data-verb="do"][aria-pressed="true"] { background: #5d43c0; color: #fff; }
  .verbs button[data-verb="teach"][aria-pressed="true"] { background: #16875f; color: #fff; }
  .orb-mark { width: 17px; height: 17px; border-radius: 50%; display: inline-block; flex: none; background: radial-gradient(circle at 38% 29%, #ecfff4 0 8%, #71f2ba 21%, #309e80 58%, #2f285b 90%); box-shadow: 0 0 0 1px #16a77455; }
  .cook-rim { flex: none; width: 16px; height: 16px; border-radius: 50%; background: conic-gradient(var(--agent) 68%, var(--line) 0); display: grid; place-items: center; }
  .cook-rim::after { content: ""; width: 11px; height: 11px; border-radius: 50%; background: var(--ink-1); }
  .drv.agent { color: #d4c6ff; }
  #win.lf .drv.agent { color: #5334a9; }
  .tab .step-line { display: block; font-size: 10px; color: var(--fg-2); overflow: hidden; text-overflow: ellipsis; }
  .body { grid-template-columns: auto minmax(0, 1fr) auto; }
  .body .loom { grid-area: 1 / 1; }
  .body .stage { grid-area: 1 / 2; }
  .body .doors { grid-area: 1 / 3; }
  .tab { text-align: left; }
  .loom.open { width: 172px; }
  .loom:not(.open) { width: 49px; }
  .loom:not(.open) .room { padding: 0 2px; }
  .loom.open .room { padding: 0 6px; gap: 5px; }
  .room .ic { font-size: 16px; }
  .room .lab { overflow: hidden; text-overflow: ellipsis; }
  .stage { background: var(--mg-bg); color: var(--mg-ink); }
  .stage-inner { scrollbar-width: thin; overscroll-behavior: auto; }
  .stage-inner:focus { outline-offset: -4px; }
  .nt { padding: 24px 24px 30px; }
  .nt-col { max-width: 704px; }
  .panel-head { display: flex; justify-content: space-between; align-items: end; flex-wrap: wrap; gap: 6px 14px; margin-bottom: 13px; }
  .panel-head h3 { font: 550 clamp(24px, 2.6vw, 34px)/1.1 var(--mg-display); }
  .panel-head p { color: var(--mg-ink-2); font-size: 13px; }
  .eyebrow { font: 600 10.5px/1.25 var(--mono); letter-spacing: .1em; text-transform: uppercase; color: var(--mg-ink-2); }
  .sheetlet { display: grid; gap: 13px; background: var(--mg-card); border: 1px solid var(--paper-edge); border-radius: 16px; padding: 16px; min-width: 0; }
  .sheetlet p { color: var(--mg-ink-2); font-size: 13px; }
  .sheetlet h4 { font: 550 19px/1.17 var(--mg-display); }
  .sheetlet + .sheetlet { margin-top: 10px; }
  .grid-pair { display: grid; grid-template-columns: minmax(0, 1fr) minmax(0, 1fr); align-items: start; gap: 12px; }
  .grid-pair .sheetlet { margin: 0; }
  .surface-frame { display: grid; gap: 12px; background: var(--mg-card); border: 1px solid var(--paper-edge); border-radius: 19px; padding: 15px 16px; box-shadow: 0 18px 42px -29px #40304c66; }
  .surface-frame > header { display: grid; gap: 3px; }
  .surface-frame h4 { font: 550 clamp(20px, 2vw, 26px)/1.15 var(--mg-display); }
  .surface-frame p { color: var(--mg-ink-2); font-size: 13px; }
  .surface-frame details { font-size: 13px; color: var(--mg-ink-2); }
  .surface-frame summary { width: fit-content; cursor: pointer; font-weight: 750; }
  .surface-frame details p { margin-top: 4px; }
  .byline { display: flex; align-items: center; flex-wrap: wrap; gap: 6px 9px; color: var(--mg-ink-2); font-size: 12px; }
  .byline b { color: var(--mg-ink); }
  .avatar { display: inline-grid; place-items: center; width: 26px; height: 26px; border-radius: 50%; background: var(--avatar,#695292); color: #fff; font: 750 12px/1 var(--mg-font); flex: none; }
  .actions, .inline { display: flex; align-items: center; flex-wrap: wrap; gap: 7px 9px; }
  kbd { font: 600 10.5px/1 var(--mono); padding: 3px 5px; border: 1px solid currentColor; border-radius: 5px; color: inherit; }
  .pill, .paper-btn { border: 1px solid var(--paper-edge); background: var(--mg-card); color: var(--mg-ink); border-radius: 8px; padding: 6px 9px; font-size: 12px; font-weight: 750; }
  .pill { display: inline-block; border-radius: 999px; padding: 4px 8px; }
  .paper-btn.primary { background: var(--mg-ui-accent); color: var(--mg-ui-on); border-color: transparent; }
  .paper-btn:is(:hover, [aria-pressed="true"]):not(:disabled):not(.primary) { background: var(--mg-surface); border-color: var(--mg-ink-2); }
  button:disabled { opacity: .57; cursor: default; }
  .decision { padding-top: 8px; border-top: 1px solid var(--paper-edge); }
  .decision .status { color: var(--mg-ink-2); font-size: 12px; margin-top: 5px; }
  .surface-middle { min-width: 0; display: grid; gap: 8px; }
  .price-control { display: grid; grid-template-columns: auto minmax(80px,1fr) auto; gap: 10px; align-items: center; font-weight: 750; font-size: 12px; }
  .price-control input { width: 100%; accent-color: var(--mg-ui-accent); }
  .products { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 7px; }
  .product { display: grid; align-content: start; text-align: left; gap: 4px; padding: 7px; color: var(--mg-ink); border: 1px solid var(--paper-edge); border-radius: 11px; min-width: 0; font-size: 12px; font-weight: 750; }
  .product[aria-pressed="true"] { box-shadow: inset 0 0 0 1px var(--mg-ui-accent); border-color: var(--mg-ui-accent); background: var(--mg-surface); }
  .product small { color: var(--mg-ink-2); font-size: 11px; font-weight: 650; }
  .product-art { position: relative; isolation: isolate; width: 100%; height: 55px; background: radial-gradient(ellipse at 48% 80%, #f0c6b1, #fdf0e6 68%); border-radius: 7px; overflow: hidden; }
  .product-art::before, .product-art::after { content: ""; position: absolute; left: 50%; top: 50%; transform: translate(-50%,-50%); }
  .product-art.tea::before { width: 32px; height: 33px; border-radius: 4px 4px 6px 6px; background: linear-gradient(90deg,#21473d,#5e8d69 42%,#32594c); box-shadow: 5px 7px 9px #6d484a48; }
  .product-art.tea::after { width: 25px; height: 10px; border: 1px solid #a7bc91; border-left: 0; border-right: 0; }
  .product-art.mug { background: radial-gradient(ellipse at 48% 80%, #d1bddb, #f3eafa 70%); }
  .product-art.mug::before { width: 26px; height: 25px; border-radius: 3px 3px 11px 11px; background: linear-gradient(100deg,#553b79,#a58bc1 50%,#745b96); box-shadow: 4px 6px 8px #58436260; }
  .product-art.mug::after { width: 9px; height: 13px; border: 3px solid #805caa; border-radius: 0 100% 100% 0; margin-left: 16px; }
  .product-art.notes { background: radial-gradient(ellipse at 48% 80%, #b0c9b2, #eaf3e8 72%); }
  .product-art.notes::before { width: 24px; height: 35px; border-radius: 3px; background: linear-gradient(90deg,#a1453b 15%,#cd7962 16%); transform: translate(-50%,-50%) rotate(-17deg); box-shadow: 5px 4px 0 #e8cbb4, 8px 8px 8px #65494455; }
  .cook-list { margin-top: 11px; display: grid; gap: 7px; }
  .cook-line { display: flex; gap: 9px; align-items: center; background: var(--mg-surface); border-radius: 10px; padding: 8px 9px; }
  .cook-line .paper-btn { margin-left: auto; }
  .cook-line span b { display: block; }
  .cook-line span small { color: var(--mg-ink-2); }
  .steps { padding-left: 1.4em; display: grid; gap: 6px; }
  .steps li { font-size: 13px; color: var(--mg-ink-2); padding-left: 3px; }
  .steps li[aria-current] { color: var(--mg-ink); font-weight: 800; }
  .metric-grid { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 8px; margin: 8px 0 12px; }
  .metric-grid > div { display: grid; background: var(--mg-card); border: 1px solid var(--paper-edge); border-radius: 10px; padding: 9px; }
  .metric-grid b { font-size: 18px; }
  .metric-grid small { color: var(--mg-ink-2); font-size: 11px; }
  .paper-data { display: grid; grid-template-columns: max-content minmax(0,1fr); gap: 5px 12px; font-size: 12px; }
  .paper-data dt { color: var(--mg-ink-2); }
  .paper-data dd { overflow-wrap: anywhere; font-weight: 700; }
  .panel-grid { display: grid; grid-template-columns: minmax(0, 1.4fr) minmax(0, 1fr); gap: 10px; align-items: start; }
  .panel-grid .surface-frame { padding: 12px; gap: 9px; }
  .surface-side { display: grid; gap: 8px; }
  .surface-side .sheetlet + .sheetlet { margin-top: 0; }
  .surface-side .sandbox { height: 83px; }
  .panel-grid .sheetlet { padding: 11px; gap: 8px; }
  .code-box { font: 500 10.5px/1.4 var(--mono); color: var(--mg-ink); background: var(--mg-surface); padding: 9px; border-radius: 8px; white-space: pre-wrap; overflow-wrap: anywhere; }
  .sandbox { display: block; width: 100%; height: 98px; border-radius: 8px; border: 1px solid var(--paper-edge); background: #fbf5f0; }
  .shop { padding: 24px; color: #28272b; background: #fcfaf7; min-height: 100%; font-family: var(--ui); }
  .shop-brand { display: flex; align-items: center; justify-content: space-between; gap: 8px; margin-bottom: 15px; padding-bottom: 12px; border-bottom: 1px solid #dfdad3; }
  .shop-brand b { font: 600 25px/1 var(--display); }
  .shop-brand span, .shop .shop-dim { color: #5d5754; font-size: 13px; }
  .shoe-layout { display: grid; grid-template-columns: 1.25fr 1fr; align-items: center; gap: 18px; }
  .shoe-art { height: 224px; border-radius: 13px; position: relative; background: radial-gradient(ellipse at 50% 62%, #b8bbcf, #e5e5ef 70%); overflow: hidden; }
  .shoe-art::before { content: ""; position: absolute; left: 12%; right: 10%; top: 32%; height: 41%; border-radius: 58% 61% 32% 13% / 85% 95% 16% 20%; background: repeating-linear-gradient(153deg,#33405a 0 2px,#2a374e 2px 4px); transform: rotate(-9deg); border-bottom: 9px solid #ede9e2; box-shadow: 3px 11px 22px #34375460; }
  .shoe-art::after { content: ""; position: absolute; left: 37%; top: 42%; width: 26%; height: 11%; background: repeating-linear-gradient(0deg,#b9bebf 0 2px,transparent 2px 5px); transform: rotate(-23deg); border-radius: 20%; }
  .shop h4 { font: 500 26px/1.06 var(--display); margin: 6px 0; }
  .shop-callout { border: 1px solid #d4c9de; padding: 11px; border-radius: 10px; margin-top: 14px; background: #f2ebf9; color: #3d2a4a; }
  .shop .paper-btn { color: #302434; background: #fff; border-color: #d4c9de; }
  .form-page { background: #f7f8fc; color: #222841; font: 550 13px/1.35 var(--ui); padding: 14px; border: 1px solid #d7dcec; border-radius: 12px; }
  .form-page h4 { font: 600 19px/1.15 var(--ui); margin: 5px 0; }
  .form-page small { color: #4b5571; }
  .fieldrow { margin-top: 6px; padding: 6px 8px; background: #fff; border: 1px solid #d7dcec; border-radius: 7px; }
  .fieldrow b { display: block; font-size: 10px; color: #475171; }
  .guard { display: flex; align-items: center; justify-content: space-between; flex-wrap: wrap; gap: 6px; padding: 8px; margin-top: 8px; border: 1px solid #e3ac56; background: #ffedcb; border-radius: 7px; color: #532c09; }
  .auth { padding: 12px; margin-top: 9px; border: 1px solid var(--paper-edge); border-radius: 11px; background: var(--mg-surface); }
  .auth p { margin: 3px 0 8px; }
  .teach-sheet { min-height: 270px; position: relative; background: #fbfaf7; color: #262940; border: 1px solid #e1dcd2; border-radius: 12px; padding: 16px; display: grid; align-content: start; gap: 11px; }
  .teach-sheet p { color: #454a60; }
  .triangle { position: relative; margin: 18px 0 7px 19px; width: 124px; height: 94px; border-left: 3px solid #148262; border-bottom: 3px solid #148262; overflow: visible; }
  .triangle::before { content: ""; position: absolute; width: 152px; height: 3px; top: 0; left: 0; background: #6a52c6; transform-origin: left; transform: rotate(36.9deg); }
  .triangle span { position: absolute; font: 650 13px/1 var(--mono); }
  .triangle .a { left: -19px; top: 42px; }.triangle .b { left: 55px; bottom: -19px; }.triangle .c { left: 66px; top: 28px; }
  .marks { border-left: 3px solid #148262; padding-left: 9px; }
  .timeline { display: flex; align-items: start; justify-content: space-between; gap: 5px; padding: 12px 3px 0; border-top: 2px solid var(--paper-edge); }
  .timeline span { position: relative; min-width: 0; text-align: center; flex: 1; font-size: 11px; color: var(--mg-ink-2); }
  .timeline span::before { content: ""; width: 9px; height: 9px; position: absolute; left: 50%; top: -18px; transform: translateX(-50%); border: 2px solid var(--mg-card); border-radius: 50%; background: var(--mg-ink-2); }
  .timeline span.done::before { background: #328562; }.timeline span.current::before { background: var(--mg-ui-accent); width: 13px; height: 13px; top: -20px; }
  .doors { width: 236px; align-self: stretch; background: var(--ink-1); color: var(--fg); padding: 13px; overflow-y: auto; border-left: 1px solid var(--line); z-index: 4; }
  .doors h3 { margin: 6px 0; font: 400 25px/1 var(--display); }
  .door-list { display: grid; gap: 3px; margin: 10px 0; }
  .door-list button { padding: 6px 8px; text-align: left; border-radius: 7px; font-size: 13px; }
  .door-list button[aria-pressed="true"], .door-list button:hover { background: var(--ink-3); }
  .win[data-scene="doors"] .door-copy p { margin: 4px 0; }
  .door-copy { border-top: 1px solid var(--line); padding-top: 8px; color: var(--fg-2); font-size: 12px; }
  .desk-content { display: grid; gap: 12px; align-content: start; width: min(560px, calc(100% - 84px)); margin: 22px 52px 0 auto; }
  .desk-content .sheetlet { margin: 0; }
  .desk .mb { font-size: 13px; }
  .desk .ear { width: 40px; }
  .desk .desktop-note { margin: 18px 18px 8px; color: #f6f2ff; font: 650 12px/1.3 var(--ui); }
  #win.lf .desk .desktop-note { color: #251b35; }
  .linux-tray { display: flex; align-items: center; gap: 8px; padding: 6px 12px; background: #25243a; color: #f1eef8; font-size: 12px; }
  .linux-tray span:last-child { margin-left: auto; }
  .replay { margin-top: 9px; background: var(--mg-surface); border: 1px solid var(--paper-edge); border-radius: 9px; padding: 7px 9px; font-size: 12px; }
  .navrow .btn { display: flex; border: 1px solid var(--line); border-radius: 9px; padding: 8px 10px; gap: 7px; align-items: center; font-weight: 700; }
  .navrow .btn.primary { background: var(--accent-button); border-color: transparent; color: #fff; }
  .section h3 { margin-bottom: 9px; }
  .section .subline { color: var(--fg-2); max-width: 820px; margin-bottom: 15px; }
  .diagram { display: flex; gap: 9px; align-items: center; flex-wrap: wrap; padding: 12px; background: var(--ink-1); border: 1px solid var(--line); border-radius: 12px; margin-bottom: 12px; }
  .diagram span { padding: 7px 9px; background: var(--ink-2); border-radius: 7px; }
  .diagram b { color: var(--fg-2); }
  .map-table code { white-space: normal; overflow-wrap: anywhere; }
  .map-table td:first-child { white-space: normal; min-width: 130px; }
  .extra-notes { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 10px; margin-top: 10px; }
  .extra-notes h4 { margin-bottom: 5px; }
  .extra-notes p { color: var(--fg-2); }
  .section .original { margin-top: 12px; }
  .scene-live { position: absolute; width: 1px; height: 1px; overflow: hidden; clip-path: inset(50%); white-space: nowrap; }

  @media (max-width: 1170px) {
    .studio { grid-template-columns: minmax(0,1fr); }
    .narr { position: static; grid-template-columns: repeat(2,minmax(0,1fr)); }
  }
  @media (max-width: 760px) {
    .head, .narr { grid-template-columns: minmax(0,1fr); }
    .scenes { grid-template-columns: repeat(3,minmax(0,1fr)); }
    .win { height: 725px; }
    .nt, .shop { padding: 14px; }
    .circle-label, .omni-chip, .lights, .navbtn { display: none; }
    .tabs .drv, .mbtn .lbl { display: none; }
    .navbar { gap: 5px; padding-inline: 6px; }
    .loom, .loom.open { display: none; }
    .doors { position: absolute; right: 0; top: 0; bottom: 0; max-width: 78%; }
    .grid-pair, .panel-grid, .shoe-layout { grid-template-columns: minmax(0,1fr); }
    .shoe-art { height: 150px; }
    .tape-head .cap { display: none; }
    .tape { padding-inline: 6px; }
    .desk-content { width: calc(100% - 66px); margin: 18px 47px 0 auto; }
    .desk .mb { padding-inline: 8px; gap: 6px; font-size: 11px; }
    .extra-notes { grid-template-columns: minmax(0,1fr); }
  }
  @media (prefers-reduced-motion: reduce) { *, *::before, *::after { animation: none !important; transition: none !important; scroll-behavior: auto !important; } }
  .stp.working { color: #236650; }
  .stp.waiting { color: #82500a; }
  :root[data-ui="dark"] .stp.working { color: #8cdaba; }
  :root[data-ui="dark"] .stp.waiting { color: #ffc37b; }
  :root[data-ui="dark"] .stp.delivered { color: #a6caff; }

  /* The drop stack scrolls in the browser stage and chains to the design page. */
  .stage-inner.drop-stage {
    scroll-snap-type: y proximity;
  }
  .live-drops {
    display: grid;
    font: 14px/1.35 var(--mg-font);
    grid-template-columns: minmax(0, 694px);
    justify-content: center;
    gap: 24px;
    padding: 0 24px 24px;
  }
  .live-drops.with-phone { grid-template-columns: minmax(0, 694px) 156px; }
  .drop-column { min-width: 0; }
  .live-drops.drop-toolbar { position: absolute; inset: 0 0 auto; z-index: 8; padding-bottom: 0; background: var(--mg-bg); }
  .drop-head {
    display: grid;
    align-content: center;
    gap: 7px;
    min-height: 81px;
    padding-block: 8px;
    background: var(--mg-bg);
    border-bottom: 1px solid var(--paper-edge);
  }
  .drop-head-row, .drop-name, .drop-controls, .drop-meta, .drop-cooking {
    display: flex;
    min-width: 0;
    align-items: center;
    flex-wrap: wrap;
    gap: 6px 10px;
  }
  .drop-head-row, .drop-meta { justify-content: space-between; }
  .drop-name h3 { font: 560 30px/1.1 var(--mg-display); }
  .drop-count { display: inline-flex; gap: 5px; align-items: center; font-size: 12px; color: var(--mg-ink-2); }
  .drop-head .drop-controls { gap: 6px; }
  .drop-count i { width: 6px; height: 6px; border-radius: 50%; background: #2d966f; }
  .drop-head .paper-btn, .drop-cooking .paper-btn { min-height: 28px; gap: 6px; padding-block: 3px; }
  .drop-cooking .cook-rim { width: 13px; height: 13px; }
  .drop-cooking .cook-rim::after { width: 7px; height: 7px; background: var(--mg-card); }
  .drop-cooking .muse-ring { background: conic-gradient(#be5080 66%, var(--paper-edge) 0); }
  .drop-keys { display: flex; gap: 4px; align-items: center; color: var(--mg-ink-2); font-size: 11px; }
  .drop-keys kbd { font-size: 10px; }
  .drop-live { flex: 1 1 240px; font-size: 12px; color: var(--mg-ink); }
  .drop-stack { display: grid; gap: 19px; padding-top: 13px; }
  .drop-unit { min-width: 0; position: relative; scroll-snap-align: start; scroll-margin-block-start: 13px; }
  .drop-unit .surface-frame { padding: 15px; gap: 8px; }
  .drop-unit .surface-frame h4 { font-size: clamp(23px, 3vw, 37px); line-height: 1.02; }
  .drop-unit .surface-frame > header > p:not(.byline) { max-width: 60ch; }
  .drop-unit .surface-middle { min-width: 0; }
  .drop-unit .surface-middle > p { margin-block: 0; }
  .drop-unit .product { min-width: 0; gap: 2px; padding: 5px; }
  .drop-unit .product > small { display: none; }
  .drop-unit .price-control { font-size: 12px; }
  .drop-unit .surface-frame > header { gap: 2px; }
  .drop-unit .surface-frame .byline { margin: 0; }
  .drop-unit .paper-btn { padding-block: 5px; }
  .drop-unit .product-art { height: clamp(94px, 8.2vw, 114px); }
  .drop-unit .product-art::before, .drop-unit .product-art::after { transform: translate(-50%, -50%) scale(2.25); }
  .drop-unit .product-art.mug::after { margin-left: 27px; }
  .drop-unit .product-art.notes::before { transform: translate(-50%, -50%) rotate(-17deg) scale(2.25); }
  .drop-finale {
    scroll-snap-align: end;
    scroll-margin-block: 0 24px;
    min-height: max(240px, calc(var(--drop-viewport, 600px) - 34px));
    display: grid;
    align-content: center;
    justify-items: start;
    gap: 7px;
    padding: 20px;
    border-radius: 19px;
    background: radial-gradient(ellipse at 95% 100%, #44386b, #242037 67%);
    color: #fff4ff;
  }
  .drop-finale h4 { font: 550 clamp(24px, 4vw, 38px)/1.05 var(--mg-display); }
  .drop-finale p { margin: 0 0 6px; color: #e0d4e8; }
  .finale-orb { width: 31px; height: 31px; border-radius: 50%; background: radial-gradient(circle at 30% 20%, #fff9fb, #ffadb6 32%, #f36c96 53%, #9763ce 97%); }
  .drop-art { display: grid; gap: 11px; padding: 18px; border-radius: 14px; min-height: 149px; }
  .receipt-art { grid-template-columns: 1fr 1.25fr; align-items: center; background: radial-gradient(at 26% 82%, #4356ad, #242052 72%); }
  .receipt-slip, .receipt-letter { min-width: 0; display: grid; gap: 4px; background: #f5f2ff; color: #271f48; padding: 11px; border-radius: 8px; }
  .receipt-slip { transform: rotate(-4deg); box-shadow: 0 8px 18px #100b3b78; }
  .receipt-slip b { font-size: clamp(16px, 3vw, 30px); }
  .receipt-slip small, .receipt-letter small { color: #5b4a78; font-size: 11px; }
  .receipt-art .receipt-letter p { color: #433355; font-size: 12px; }
  .receipt-letter span { font-size: 10px; font-weight: 750; }
  .inbox-art { background: radial-gradient(at 90% 100%, #32634a, #143f39 68%); }
  .inbox-paper { display: flex; align-items: center; padding: 8px; gap: 9px; color: #16382b; background: #eff8ef; border-radius: 8px; }
  .inbox-paper div { flex: 1; }
  .inbox-paper small { display: block; color: #385748; }
  .inbox-icon { display: grid; place-items: center; width: 29px; height: 29px; border-radius: 7px; background: #d1e9d6; color: #143e30; }
  .drop-phone-peek { align-self: start; position: sticky; top: 13px; margin-top: 13px; color: var(--mg-ink-2); font-size: 11px; text-align: center; }
  .drop-phone-peek a { display: block; text-decoration: none; }
  .drop-phone-peek p { margin-top: 6px; }
  .drop-phone { display: grid; gap: 5px; text-align: left; border: 5px solid #292330; border-radius: 25px; padding: 8px 7px 6px; background: #fdf1e9; color: #352535; box-shadow: 0 18px 34px -24px #332047b3; }
  .drop-phone-status { display: flex; justify-content: space-between; font-size: 9px; }
  .drop-phone-status i { width: 39px; height: 8px; margin-right: 34px; background: #292330; border-radius: 12px; }
  .drop-phone-head { display: flex; justify-content: space-between; align-items: center; }
  .drop-phone-head small { font-size: 8px; }
  .drop-phone-card { display: grid; gap: 6px; border-radius: 11px; padding: 8px; background: linear-gradient(160deg,#4e2b65,#8660a1); color: #fff; }
  .drop-phone-card > b { font: 550 19px/.98 var(--mg-display); }
  .drop-phone-card small { font-size: 9px; }
  .drop-phone-card .product-art { height: 50px; }
  .drop-phone-card b.phone-yes { padding: 4px; border-radius: 4px; text-align: center; font: 750 10px/1.2 var(--mg-font); background: #fff1f3; color: #55254a; }
  .drop-phone-next { padding: 6px; border-radius: 6px 6px 0 0; color: #fff; background: #383163; font-size: 8px; }
  .drop-phone-handle { width: 39px; height: 3px; margin: 0 auto; border-radius: 8px; background: #554857; }
  @media (max-width: 1050px) {
    .live-drops.with-phone { grid-template-columns: minmax(0, 694px) 130px; gap: 13px; }
    .drop-phone-status i { margin-right: 26px; }
  }
  @media (max-width: 680px) {
    .live-drops, .live-drops.with-phone { grid-template-columns: minmax(0, 1fr); padding-inline: 9px; }
    .drop-unit .surface-frame { padding: 11px; }
    .drop-unit .product-art { height: 91px; }
    .drop-unit .product-art::before, .drop-unit .product-art::after { transform: translate(-50%, -50%) scale(1.38); }
    .drop-unit .product-art.mug::after { margin-left: 17px; }
    .drop-unit .product-art.notes::before { transform: translate(-50%, -50%) rotate(-17deg) scale(1.38); }
    .drop-phone-peek { display: none; }
    .drop-art { padding: 8px; gap: 6px; }
    .receipt-slip, .receipt-letter { padding: 6px; transform: none; }
  }
`,
    links: String.raw`<link href="https://fonts.googleapis.com/css2?family=Instrument+Sans:wght@400;500;600;700&family=Instrument+Serif:ital@0;1&family=JetBrains+Mono:wght@400;500&family=Newsreader:opsz,wght@6..72,400;6..72,500&family=Quicksand:wght@400;500;600;700&family=Fredoka:wght@500;600&family=Nunito:wght@400..800&family=Outfit:wght@400..700&family=Baloo+2:wght@400..800&family=Fira+Code:wght@400;500;600&family=IBM+Plex+Mono:wght@400;500;600&family=Press+Start+2P&family=Pixelify+Sans:wght@400..700&family=Bricolage+Grotesque:opsz,wght@12..96,400..800&family=Permanent+Marker&family=Special+Elite&family=Space+Grotesk:wght@400..700&family=Lilita+One&family=Rajdhani:wght@400..700&family=Manrope:wght@400..800&family=Geist+Mono:wght@400;500&display=swap" rel="stylesheet">`,
  },
  // study4-wheel-and-tape.html: #win, the source styles, and stylesheet links.
  work: {
    markup: String.raw`<div class="win" id="win">
      <div class="topbar">
        <div class="lights" aria-hidden="true"><i></i><i></i><i></i></div>
        <div class="modesw" id="modesw" aria-label="Go, Do, Teach"><span data-v="go">Go</span><span data-v="do" class="do">Do</span><span data-v="teach" class="teach">Teach</span></div>
        <div class="tabs" id="tabs"></div>
        <button class="newtab" id="newtab" aria-label="New tab opens Magican Home">+</button>
        <div class="circle">
          <span class="circle-label">Circle</span>
          <button class="faces" id="faces" aria-label="Your circle of peers">
            <span class="face me">GD<span class="on"></span></span>
            <span class="face mini">MM<span class="on"></span></span>
            <span class="face pri">PR<span class="on sleep"></span></span>
          </button>
        </div>
      </div>

      <div class="navbar">
        <button class="navbtn" aria-label="Back">←</button>
        <button class="navbtn" aria-label="Forward">→</button>
        <button class="navbtn" aria-label="Reload">↻</button>
        <div class="omni" id="omni">
          <div class="verbs" id="verbs"><span data-v="go">Go</span><span data-v="do" class="do">Do</span><span data-v="teach" class="teach">Teach</span></div>
          <span class="infer" id="infer"></span>
          <div class="url" id="url"></div>
          <span class="omni-chip" id="omniChip"></span>
        </div>
        <button class="mbtn" id="threadBtn" title="Thread panel (Chat) · ⌘\"><span class="mglogo">M</span><span class="lbl">Thread</span></button>
      </div>

      <div class="strip" id="wheelbar">
        <div class="msg" id="wheelmsg"></div>
        <div class="wheel" id="wheelctl" data-held="agent" role="group" aria-label="Who holds the wheel">
          <span class="knob"></span>
          <button data-who="you">YOU</button>
          <button data-who="agent" id="wheelAgent">MAGICAN</button>
        </div>
      </div>
      <div class="strip rec" id="capbar">
        <span class="recdot"></span>
        <div class="msg"><b>Listening · Weekly finance sync</b><span>this tab's audio only · notes go to the thread, then to Notes</span></div>
        <button class="sbtn">Pause</button><button class="sbtn">Stop</button>
      </div>

      <div class="body">
        <aside class="loom" id="loom" aria-label="Loom: rooms, lanes and apps"></aside>
        <section class="stage" id="stage"></section>
        <aside class="thread" id="thread" aria-label="Thread"></aside>
      </div>

      <div class="tape" id="tapebar">
        <div class="tape-head">
          <span class="t">Tape · Collect November invoices</span>
          <span class="cap" id="tapecap"></span>
          <button class="btn" id="branchBtn">⑂ Branch from here</button>
          <button class="btn primary" id="keepBtn">Keep as routine</button>
        </div>
        <div class="reel" id="reel"></div>
      </div>

      <div id="overlay"></div>
    </div>`,
    styles: String.raw`
  :root {
    --ink-0: #0c0d10; --ink-1: #121318; --ink-2: #181a21; --ink-3: #20232c; --ink-4: #2a2e39;
    --line: #2c303c; --line-soft: #1f222b;
    --fg: #eef0f4; --fg-2: #a3a9b8; --fg-3: #6b7284;

    /* driver semantics, carried over from Study 3 */
    --agent: #8f72ff; --agent-dim: rgb(143 114 255 / 16%);
    --needs: #f5a524; --needs-dim: rgb(245 165 36 / 15%);
    --you: #22c58b;   --you-dim: rgb(34 197 139 / 15%);
    --done: #5aa9ff;  --done-dim: rgb(90 169 255 / 15%);
    --peer: #ff6b6b;  --peer-dim: rgb(255 107 107 / 14%);
    --rec: #ff4d5e;

    /* Magican's own page tokens (ui/unified-ui app.css) */
    --mg-bg: #fff9f4; --mg-surface: #fff4ec; --mg-card: #ffffff; --mg-line: #f1e4dc; --mg-on-accent: #ffffff;
    --mg-ink: #2b2522; --mg-ink-2: #7a6e66; --mg-coral: #ff6b6b; --mg-coral-ink: #e8505b; --mg-teal: #4ecdc4; --mg-sun: #ffe66d; --mg-plum: #8b7ec8;

    --r-md: 10px; --r-lg: 14px; --r-xl: 20px;
    --ui: "Instrument Sans", "Avenir Next", system-ui, sans-serif;
    --display: "Instrument Serif", "Iowan Old Style", Georgia, serif;
    --mono: "JetBrains Mono", ui-monospace, Menlo, monospace;
    --read: "Newsreader", Georgia, serif;
    --mg-font: "Quicksand", "Avenir Next", system-ui, sans-serif;
    --mg-display: "Fredoka", "Quicksand", system-ui, sans-serif;
  }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  html, body { min-height: 100%; }
  body {
    background:
      radial-gradient(1200px 600px at 15% -10%, rgb(143 114 255 / 9%), transparent 60%),
      radial-gradient(900px 500px at 110% 10%, rgb(255 107 107 / 5%), transparent 60%),
      var(--ink-0);
    color: var(--fg); font: 400 14px/1.5 var(--ui); -webkit-font-smoothing: antialiased;
  }
  body::before {
    content: ""; position: fixed; inset: 0; pointer-events: none; opacity: .05; z-index: 100;
    background-image: url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='160' height='160'%3E%3Cfilter id='n'%3E%3CfeTurbulence type='fractalNoise' baseFrequency='.9' numOctaves='2' stitchTiles='stitch'/%3E%3C/filter%3E%3Crect width='100%25' height='100%25' filter='url(%23n)'/%3E%3C/svg%3E");
  }
  button { font: inherit; color: inherit; background: none; border: 0; cursor: pointer; }
  button:focus-visible { outline: 2px solid var(--agent); outline-offset: 2px; }
  code { font-family: var(--mono); font-size: .88em; background: var(--ink-3); padding: 1px 5px; border-radius: 4px; color: #cfd3dd; }
  .deck { max-width: 1560px; margin: 0 auto; padding: 36px 24px 96px; }

  /* ---------- header ---------- */
  .head { display: grid; grid-template-columns: minmax(0, 1fr) auto; gap: 24px; align-items: end; margin-bottom: 26px; }
  .kicker { font: 500 11px/1 var(--mono); letter-spacing: .14em; text-transform: uppercase; color: var(--fg-3); display: flex; gap: 10px; align-items: center; }
  .kicker i { width: 18px; height: 1px; background: var(--fg-3); display: inline-block; }
  h1 { font: 400 clamp(36px, 4.6vw, 60px)/1.02 var(--display); letter-spacing: -.01em; margin: 12px 0; }
  h1 em { font-style: italic; color: #cbbcff; }
  .lede { color: var(--fg-2); max-width: 780px; font-size: 15.5px; }
  .lede strong { color: var(--fg); font-weight: 600; }
  .legend { display: flex; flex-wrap: wrap; gap: 6px 14px; justify-content: flex-end; max-width: 430px; }
  .legend span { display: inline-flex; align-items: center; gap: 7px; font-size: 12px; color: var(--fg-2); }
  .legend b { width: 9px; height: 9px; border-radius: 50%; display: inline-block; }
  /* theme bench: pick any of the 24 themes; pages and frame both wear it, in its own mode */
  .themepick { flex-basis: 100%; display: grid; gap: 8px; justify-items: end; margin-top: 8px; padding-top: 10px; border-top: 1px solid var(--line-soft); font-size: 12px; color: var(--fg-2); }
  .tp-row { display: flex; align-items: center; gap: 10px; flex-wrap: wrap; justify-content: flex-end; }
  .tp-k { font-style: normal; font: 500 10px/1 var(--mono); letter-spacing: .12em; text-transform: uppercase; color: var(--fg-3); }
  .tp-row strong { font: 600 13px/1 var(--ui); color: var(--fg); }
  .swatches { display: grid; grid-template-columns: repeat(6, auto); gap: 6px; justify-content: end; }
  .sw { display: flex; border-radius: 999px; padding: 2px; border: 1px solid var(--line); background: var(--ink-1); }
  .sw button { width: 26px; height: 20px; position: relative; background: var(--bg); border: 1px solid rgb(127 127 127 / 25%); }
  .sw button:first-child { border-radius: 999px 0 0 999px; border-right: 0; }
  .sw button:last-child { border-radius: 0 999px 999px 0; }
  .sw button::after { content: ""; position: absolute; left: 50%; top: 50%; width: 7px; height: 7px; margin: -3.5px 0 0 -3.5px; border-radius: 50%; background: var(--ac); }
  .sw button[aria-pressed="true"] { outline: 2px solid var(--fg); outline-offset: 1px; z-index: 1; }
  .sw:hover { border-color: var(--fg-3); }
  .seg { display: inline-flex; padding: 2px; border-radius: 8px; background: var(--ink-2); border: 1px solid var(--line); }
  .seg button { font: 600 11.5px/1 var(--ui); padding: 6px 10px; border-radius: 6px; color: var(--fg-3); }
  .seg button[aria-pressed="true"] { background: var(--ink-4); color: var(--fg); }
  .themepick small { color: var(--fg-3); font-size: 11px; text-align: right; max-width: 400px; }
  .layout-set { display: grid; gap: 6px; justify-items: end; padding-top: 8px; border-top: 1px dashed var(--line-soft); }
  /* layout settings: where Go · Do · Teach live, where tabs live */
  .modesw { display: none; padding: 2px; border-radius: 8px; background: var(--ink-0); margin: 0 2px 7px; flex: none; align-self: center; }
  .modesw span { font: 600 11px/1 var(--ui); padding: 6px 10px; border-radius: 6px; color: var(--fg-3); }
  .modesw span.on { background: var(--ink-4); color: var(--fg); }
  .modesw span.on.do { background: var(--agent); color: var(--mg-on-accent); } .modesw span.on.teach { background: var(--you); color: #04241a; }
  #win.v-title .modesw { display: inline-flex; }
  #win:not(.v-omni) .verbs { display: none; }
  .infer { display: none; flex: none; font: 600 10.5px/1 var(--mono); padding: 5px 8px; border-radius: 6px; }
  #win.v-infer .infer.show { display: inline-block; }
  .infer.do { background: var(--agent-dim); color: var(--agent); } .infer.teach { background: var(--you-dim); color: var(--you); }
  #win.tabs-left .topbar .tabs { visibility: hidden; }
  #win.tabs-left .topbar { padding-bottom: 6px; align-items: center; }
  #win.tabs-left .lights { padding-bottom: 0; }
  #win.tabs-left .newtab { margin-bottom: 0; }
  .ltabs { display: none; }
  #win.tabs-left .ltabs { display: grid; gap: 2px; }
  .ltabs .tab { height: 30px; border-radius: 8px; max-width: none; flex: none; width: 100%; border: 1px solid transparent; }
  .ltabs .tab.active { border-color: var(--line); }
  .loom:not(.open) .ltabs .tab { padding: 0; justify-content: center; }
  .loom:not(.open) .ltabs .tab :is(.t, .drv) { display: none; }
  /* right-click menu (native, not drawn by the page) */
  .ctxmenu { position: absolute; width: 268px; background: var(--ink-1); color: var(--fg); border: 1px solid var(--line); border-radius: 10px; padding: 5px; font: 400 12.5px/1 var(--ui); box-shadow: 0 22px 50px -18px rgb(0 0 0 / 55%); }
  .ctxmenu > div, .ctxmenu > button { width: 100%; padding: 7px 10px; border-radius: 6px; display: flex; justify-content: space-between; gap: 10px; align-items: center; text-align: left; }
  .ctxmenu .dim { color: var(--fg-3); }
  .ctxmenu .mgi { color: var(--fg); }
  .ctxmenu .mgi:hover, .ctxmenu .mgi.first { background: var(--agent-dim); }
  .ctxmenu .mgi .l { display: flex; gap: 8px; align-items: center; }
  .ctxmenu .mglogo { width: 15px; height: 15px; font-size: 9px; }
  .ctxmenu hr { border: 0; border-top: 1px solid var(--line-soft); margin: 4px 2px; }
  /* many tabs: purpose chips in the strip + tab overview */
  .tab.pchip { flex: 0 0 auto; max-width: none; height: 26px; margin-bottom: 5px; padding: 0 9px; border-radius: 999px; border: 1px solid var(--line); gap: 6px; font-size: 11.5px; font-weight: 600; }
  .tabs:has(.pchip) .tab:not(.pchip):not(.pin) { flex: 0 1 140px; min-width: 80px; }
  .tabs:has(.pchip) .tab .drv { display: none; }
  .tab.pchip i { width: 8px; height: 8px; border-radius: 3px; flex: none; }
  .tab.pchip b { font: 600 10px/1 var(--mono); color: var(--fg-3); }
  .tab.pchip.cur { background: var(--ink-1); border-color: var(--fg-3); color: var(--fg); }
  .tov { position: absolute; inset: 104px 14px 14px; z-index: 10; background: var(--ink-1); color: var(--fg); border: 1px solid var(--line); border-radius: var(--r-lg); box-shadow: 0 40px 90px -30px rgb(0 0 0 / 60%); display: grid; grid-template-rows: auto minmax(0, 1fr); overflow: hidden; }
  .tov-h { display: flex; align-items: center; gap: 12px; padding: 14px 18px; border-bottom: 1px solid var(--line-soft); }
  .tov-h h4 { font: 400 24px/1 var(--display); }
  .tov-h .sum { font-size: 12px; color: var(--fg-3); }
  .tov-h .sum b { color: var(--fg); }
  .tov-h .sp { flex: 1; }
  .tov-h .find { width: 260px; padding: 7px 11px; border-radius: 9px; border: 1px solid var(--line); background: var(--ink-2); font-size: 12px; color: var(--fg-3); }
  .tov-b { overflow: auto; padding: 12px 14px 16px; display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 10px; align-content: start; scrollbar-width: thin; }
  .pg { border: 1px solid var(--line-soft); border-radius: 12px; background: var(--ink-2); padding: 10px; display: grid; gap: 5px; align-content: start; }
  .pg.cur { border-color: var(--fg-3); }
  .pg-h { display: flex; align-items: center; gap: 7px; font-size: 12.5px; font-weight: 600; }
  .pg-h i { width: 10px; height: 10px; border-radius: 3px; flex: none; }
  .pg-h .k { font: 500 9.5px/1 var(--mono); letter-spacing: .08em; text-transform: uppercase; color: var(--fg-3); margin-left: auto; white-space: nowrap; }
  .pg-why { font-size: 11px; color: var(--fg-3); margin-bottom: 2px; }
  .pt { display: grid; grid-template-columns: 16px minmax(0, 1fr) auto; gap: 7px; align-items: center; padding: 5px 7px; border-radius: 7px; background: var(--ink-1); font-size: 11.5px; }
  .pt .t { white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
  .pt small { display: block; font-size: 10px; color: var(--fg-3); white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
  .pt .drv { font-size: 9.5px; }
  .pg .more { font-size: 11px; color: var(--fg-3); padding: 2px 7px; }
  .pg .acts { display: flex; gap: 5px; flex-wrap: wrap; margin-top: 3px; }
  .pg .acts button { font: 600 10.5px/1 var(--ui); padding: 5px 8px; border-radius: 6px; background: var(--ink-3); color: var(--fg-2); }
  .pg .acts button.p { background: var(--agent); color: var(--mg-on-accent); }
  .pg.loose { border-style: dashed; }
  .pg.rest { opacity: .75; }
  .pg .src { display: flex; flex-wrap: wrap; gap: 4px; }
  .pg .src span { font-size: 10.5px; padding: 3px 7px; border-radius: 999px; background: var(--ink-1); border: 1px solid var(--line-soft); color: var(--fg-2); }
  /* thread binding row */
  .th-bind { display: flex; gap: 5px; flex-wrap: wrap; padding: 7px 12px; border-bottom: 1px solid var(--mg-line); background: var(--mg-bg); font: 600 10.5px/1 var(--mg-font); color: var(--mg-ink-2); align-items: center; }
  .th-bind span { padding: 4px 8px; border-radius: 999px; border: 1px solid var(--mg-line); }
  .th-bind span.on { background: var(--mg-ink); color: var(--mg-bg); border-color: var(--mg-ink); }
  /* One app: desktop with no browser window */
  .desk { position: absolute; inset: 0; background: radial-gradient(900px 500px at 80% 0%, #4a3a86, transparent 60%), radial-gradient(800px 600px at 0% 100%, #14584a, transparent 60%), #17181f; overflow: hidden; }
  #win.lf .desk { background: radial-gradient(900px 500px at 80% 0%, #d9cff8, transparent 60%), radial-gradient(800px 600px at 0% 100%, #cdebdf, transparent 60%), #e9e6df; }
  .desk .mb { height: 26px; display: flex; align-items: center; gap: 16px; padding: 0 14px; font-size: 12px; color: #eee; background: rgb(0 0 0 / 30%); backdrop-filter: blur(12px); }
  #win.lf .desk .mb { color: #111; background: rgb(255 255 255 / 40%); }
  .desk .mb .sp { flex: 1; }
  .desk .ear { position: absolute; right: 0; top: 64px; width: 38px; height: 52px; border-radius: 16px 0 0 16px; background: #08090c; display: grid; place-items: center; z-index: 2; }
  .desk .orb { width: 22px; height: 22px; border-radius: 50%; background: radial-gradient(circle at 35% 30%, #c9fff0, #22c58b 55%, #0c5a7a); box-shadow: 0 0 16px #22c58b; animation: breathe 1.6s ease-in-out infinite; }
  @keyframes breathe { 50% { transform: scale(1.12); } }
  .desk .drawer { position: absolute; right: 24px; top: 64px; width: 300px; padding: 11px 26px 11px 14px; border-radius: 16px 0 0 16px; background: #08090c; color: #e8eaf0; font: 500 12.5px/1.45 var(--mg-font); }
  .desk .drawer .st { font: 600 10px/1 var(--mono); letter-spacing: .12em; text-transform: uppercase; color: #7de3bd; margin-bottom: 6px; }
  .desk .drawer .route { margin-top: 8px; font-size: 11px; color: #9aa1b1; display: flex; gap: 6px; align-items: center; }
  .desk .drawer .route b { padding: 3px 8px; border-radius: 999px; background: var(--agent); color: #fff; }
  .desk .hud { position: absolute; left: 50%; top: 44%; width: min(520px, 70%); transform: translate(-50%, -50%); background: var(--mg-bg); color: var(--mg-ink); font-family: var(--mg-font); border: 1px solid var(--mg-line); border-radius: 20px; padding: 12px; box-shadow: 0 30px 70px -26px rgb(0 0 0 / 60%); }
  .desk .hud .row { display: flex; gap: 10px; align-items: center; padding: 11px 14px; border-radius: 14px; background: var(--mg-surface); border: 1px solid var(--mg-line); font-size: 13.5px; color: var(--mg-ink-2); }
  .desk .hud .chips { display: flex; gap: 6px; margin-top: 10px; flex-wrap: wrap; }
  .desk .hud .k { font: 700 10px/1 var(--mg-font); letter-spacing: .08em; text-transform: uppercase; color: var(--mg-ink-2); margin: 12px 4px 6px; }
  .desk .dock { position: absolute; left: 50%; bottom: 10px; transform: translateX(-50%); display: flex; gap: 9px; padding: 7px 11px; border-radius: 16px; background: rgb(255 255 255 / 22%); backdrop-filter: blur(10px); }
  .desk .dock i { width: 30px; height: 30px; border-radius: 8px; background: rgb(255 255 255 / 45%); position: relative; }
  .desk .dock i.mgd { background: var(--mg-coral, #ff6b6b); display: grid; place-items: center; color: #fff; font: 700 14px/1 var(--mg-display); font-style: normal; }
  .desk .dock i.mgd::after { content: ""; position: absolute; bottom: -6px; left: 50%; width: 4px; height: 4px; border-radius: 50%; background: #fff; transform: translateX(-50%); }
  .desk .opt-ctx { position: absolute; left: 7%; bottom: 74px; width: 250px; background: var(--mg-bg); color: var(--mg-ink); font: 500 12px/1.4 var(--mg-font); border: 1px solid var(--mg-line); border-radius: 14px; padding: 10px 12px; }
  .desk .opt-ctx b { display: block; font: 700 10px/1 var(--mg-font); letter-spacing: .08em; text-transform: uppercase; color: var(--mg-ink-2); margin-bottom: 6px; }

  /* the page around the prototype, light: used whenever the chosen theme is light */
  html[data-ui="light"] {
    --ink-0: #f5f3ee; --ink-1: #ffffff; --ink-2: #f0ede7; --ink-3: #e8e4dc; --ink-4: #dcd7cd;
    --line: #d6d0c5; --line-soft: #e6e1d8;
    --fg: #1b1a17; --fg-2: #55524b; --fg-3: #8a857b;
  }
  html[data-ui="light"] body { background: radial-gradient(1200px 600px at 15% -10%, rgb(143 114 255 / 7%), transparent 60%), radial-gradient(900px 500px at 110% 10%, rgb(255 107 107 / 5%), transparent 60%), var(--ink-0); }
  html[data-ui="light"] body::before { opacity: .03; }
  html[data-ui="light"] code { color: var(--fg-2); }
  html[data-ui="light"] :is(h1 em, .narr h2 em) { color: #6b4fe0; }
  html[data-ui="light"] .today .n-k { color: #cf3f3f; }
  html[data-ui="light"] .w-frame { color: #5a3fd0; }
  html[data-ui="light"] .w-tab { color: #c43a3a; }
  html[data-ui="light"] .w-panel { color: #1a7f78; }
  html[data-ui="light"] .w-overlay { color: #157a55; }
  html[data-ui="light"] .scene-btn[aria-current="step"] { border-color: rgb(107 79 224 / 50%); background: linear-gradient(180deg, rgb(143 114 255 / 10%), var(--ink-1)); }
  html[data-ui="light"] .win { box-shadow: 0 40px 80px -36px rgb(40 30 60 / 30%); }

  /* the frame, light: whenever the theme is light (light theme → light frame, dark theme → dark frame) */
  #win.lf .strip { --d: var(--fg-3); background: linear-gradient(90deg, color-mix(in srgb, var(--d) 16%, var(--ink-1)), var(--ink-1)); border-color: color-mix(in srgb, var(--d) 40%, transparent); color: color-mix(in srgb, var(--d) 45%, var(--fg)); }
  #win.lf .strip.needs { --d: var(--needs); } #win.lf .strip.you { --d: var(--you); } #win.lf .strip.agent { --d: var(--agent); }
  #win.lf .strip.done { --d: var(--done); } #win.lf .strip.peer { --d: var(--peer); } #win.lf .strip.rec { --d: var(--rec); }
  #win.lf .strip .sbtn { border-color: rgb(0 0 0 / 14%); background: rgb(255 255 255 / 70%); }
  #win.lf .wheel { background: rgb(0 0 0 / 6%); border-color: rgb(0 0 0 / 10%); }
  #win.lf .wheel button { color: rgb(0 0 0 / 50%); }
  #win.lf .wheel button.held { color: #0c0d10; }
  #win.lf .wheel[data-held="agent"] button.held { color: #fff; }
  #win.lf .drv.app { color: var(--fg-2); }
  #win.lf .face.me { background: #dfe4ee; color: #2b3242; }
  #win.lf :is(.face.mini, .ring .where) { background: #ffe3e3; }
  #win.lf .face.pri { background: #d3f3e5; color: #17694c; }
  #win.lf .verbs span.on.ask { background: var(--agent); color: #fff; }
  #win.lf .pill.no { background: rgb(0 0 0 / 5%); }
  #win.lf .param { color: #5a3fd0; }
  #win.lf .coach { background: #f1fbf6; color: #0f3a2a; box-shadow: 0 20px 40px -14px rgb(15 58 42 / 30%); }
  #win.lf .coach p { color: #3d6b58; }
  #win.lf .coach .bar i { background: rgb(0 0 0 / 10%); }
  #win.lf .coach .acts .btn { background: #fff; border-color: rgb(0 0 0 / 12%); }
  #win.lf .toast { background: #fff5f5; color: #5c1d1d; box-shadow: 0 20px 50px -14px rgb(92 29 29 / 30%); }
  #win.lf .toast .msg small { color: #a35b5b; }
  #win.lf :is(.plan, .pop, .sheet) { box-shadow: 0 30px 60px -22px rgb(30 25 50 / 30%); }
  /* driver chips on a light frame: opaque tint + darkened text, so they read on any theme surface */
  #win.lf :is(.drv.you, .pill.ok) { --d: var(--you); } #win.lf .drv.agent { --d: var(--agent); }
  #win.lf :is(.drv.needs, .pill.ask, .steps-preview i.ask) { --d: var(--needs); } #win.lf .drv.done { --d: var(--done); }
  #win.lf .drv.peer { --d: var(--peer); } #win.lf .drv.rec { --d: var(--rec); }
  #win.lf :is(.drv.you, .drv.agent, .drv.needs, .drv.done, .drv.peer, .drv.rec, .pill.ok, .pill.ask, .steps-preview i.ask) { background: color-mix(in srgb, var(--d) 20%, #fff); color: color-mix(in srgb, var(--d) 58%, #000); }

  /* ---------- scene rail ---------- */
  .scenes { display: grid; grid-template-columns: repeat(12, minmax(0, 1fr)); gap: 5px; margin-bottom: 16px; counter-reset: sc; }
  .scene-btn { text-align: left; padding: 9px 10px 10px; border-radius: var(--r-md); border: 1px solid var(--line-soft); background: var(--ink-1); display: grid; gap: 2px; transition: border-color .18s, background .18s; position: relative; overflow: hidden; min-width: 0; }
  .scene-btn::before { counter-increment: sc; content: counter(sc, decimal-leading-zero); font: 500 10px/1 var(--mono); color: var(--fg-3); }
  .scene-btn strong { font-size: 12.5px; font-weight: 600; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
  .scene-btn small { font-size: 11px; color: var(--fg-3); line-height: 1.25; }
  .scene-btn:hover { border-color: var(--line); background: var(--ink-2); }
  .scene-btn[aria-current="step"] { border-color: rgb(143 114 255 / 55%); background: linear-gradient(180deg, rgb(143 114 255 / 12%), var(--ink-1)); }
  .scene-btn[aria-current="step"]::after { content: ""; position: absolute; left: 0; right: 0; bottom: 0; height: 2px; background: var(--agent); }

  .studio { display: grid; grid-template-columns: minmax(0, 1fr) 340px; gap: 18px; align-items: start; }

  /* ---------- browser window ---------- */
  .win { position: relative; border-radius: var(--r-xl); overflow: hidden; background: var(--ink-1); border: 1px solid var(--line); box-shadow: 0 40px 80px -30px rgb(0 0 0 / 70%); display: flex; flex-direction: column; height: 780px; }
  #overlay { position: absolute; inset: 0; pointer-events: none; z-index: 25; }
  #overlay > * { pointer-events: auto; }
  .topbar { display: flex; align-items: flex-end; gap: 10px; padding: 9px 12px 0; background: var(--ink-2); border-bottom: 1px solid var(--line-soft); }
  .lights { display: flex; gap: 7px; padding: 0 4px 11px; }
  .lights i { width: 12px; height: 12px; border-radius: 50%; display: block; }
  .lights i:nth-child(1) { background: #ff5f57; } .lights i:nth-child(2) { background: #febc2e; } .lights i:nth-child(3) { background: #28c840; }
  .tabs { display: flex; gap: 3px; flex: 1; min-width: 0; overflow: hidden; }
  .tab { display: flex; align-items: center; gap: 7px; height: 35px; padding: 0 10px; border-radius: 10px 10px 0 0; color: var(--fg-2); font-size: 12.5px; font-weight: 500; min-width: 0; max-width: 220px; flex: 0 1 220px; white-space: nowrap; border: 1px solid transparent; border-bottom: 0; animation: tabIn .35s cubic-bezier(.2,.9,.3,1.2) both; }
  .tab.pin { flex: 0 0 auto; max-width: none; padding: 0 10px; }
  @keyframes tabIn { from { transform: translateY(8px); opacity: 0; } }
  .tab .t { overflow: hidden; text-overflow: ellipsis; flex: 1; }
  .tab.active { background: var(--ink-1); color: var(--fg); border-color: var(--line-soft); }
  .tab .fav { width: 16px; text-align: center; font-size: 12px; flex: none; }
  .mglogo { width: 16px; height: 16px; border-radius: 5px; background: var(--mg-coral); display: grid; place-items: center; color: var(--mg-on-accent); font: 700 9.5px/1 var(--mg-display); flex: none; }
  .drv { flex: none; height: 18px; padding: 0 6px 0 4px; border-radius: 999px; display: inline-flex; align-items: center; gap: 4px; font: 600 10px/1 var(--ui); background: var(--ink-3); color: var(--fg-2); }
  .drv::before { content: ""; width: 7px; height: 7px; border-radius: 50%; background: currentColor; }
  .drv.you { color: var(--you); background: var(--you-dim); }
  .drv.agent { color: var(--agent); background: var(--agent-dim); }
  .drv.needs { color: var(--needs); background: var(--needs-dim); animation: pulse 1.6s infinite; }
  .drv.done { color: var(--done); background: var(--done-dim); }
  .drv.peer { color: var(--peer); background: var(--peer-dim); }
  .drv.app { color: #cbd1dc; background: var(--ink-4); }
  .drv.rec { color: var(--rec); background: rgb(255 77 94 / 15%); }
  .drv.rec::before { animation: blink 1.2s steps(1) infinite; }
  @keyframes pulse { 50% { box-shadow: 0 0 12px rgb(245 165 36 / 45%); } }
  .tab.run { border-style: dashed; border-color: rgb(143 114 255 / 35%); }
  .tab.run.active { border-style: solid; }
  .tab.needs-state { border-color: rgb(245 165 36 / 55%); }
  .newtab { width: 28px; height: 28px; border-radius: 7px; color: var(--fg-3); margin-bottom: 4px; flex: none; }
  .newtab:hover { background: var(--ink-3); }
  .circle { display: flex; align-items: center; gap: 8px; padding-bottom: 7px; }
  .faces { display: flex; }
  .face { width: 24px; height: 24px; border-radius: 50%; display: grid; place-items: center; font: 700 10px/1 var(--ui); border: 2px solid var(--ink-2); margin-left: -6px; position: relative; }
  .face:first-child { margin-left: 0; }
  .face.me { background: #2b3242; color: #dfe4ee; }
  .face.mini { background: #3a2026; color: var(--peer); }
  .face.pri { background: #233a33; color: #8ff0c9; }
  .face .on { position: absolute; right: -2px; bottom: -2px; width: 8px; height: 8px; border-radius: 50%; background: var(--you); border: 2px solid var(--ink-2); }
  .face .on.sleep { background: var(--fg-3); }
  .circle-label { font-size: 11px; color: var(--fg-3); }

  .navbar { display: flex; align-items: center; gap: 8px; padding: 7px 12px; background: var(--ink-1); border-bottom: 1px solid var(--line-soft); position: relative; z-index: 5; }
  .navbtn { width: 28px; height: 28px; border-radius: 7px; color: var(--fg-2); display: grid; place-items: center; }
  .navbtn:hover { background: var(--ink-3); }
  .omni { flex: 1; height: 34px; display: flex; align-items: center; gap: 8px; padding: 0 6px; background: var(--ink-2); border: 1px solid var(--line); border-radius: 10px; font-size: 13px; min-width: 0; transition: border-color .2s, box-shadow .2s; }
  .omni.focus { border-color: var(--agent); box-shadow: 0 0 0 3px var(--agent-dim); background: var(--ink-1); }
  .verbs { display: flex; gap: 2px; background: var(--ink-0); padding: 2px; border-radius: 7px; flex: none; }
  .verbs span { font: 600 10.5px/1 var(--ui); padding: 5px 7px; border-radius: 5px; color: var(--fg-3); }
  .verbs span.on { background: var(--ink-4); color: var(--fg); }
  .verbs span.on.do { background: var(--agent); color: var(--mg-on-accent); }
  .verbs span.on.teach { background: var(--you); color: #04241a; }
  .verbs span.on.ask { background: #e9e6ff; color: #2a1d6b; }
  .url { flex: 1; min-width: 0; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; color: var(--fg-3); }
  .url b { color: var(--fg); font-weight: 600; }
  .url .typed { color: var(--fg); }
  .url .caret { display: inline-block; width: 1.5px; height: 15px; background: var(--agent); vertical-align: -3px; animation: blink 1s steps(1) infinite; margin-left: 1px; }
  @keyframes blink { 50% { opacity: 0; } }
  .omni-chip { flex: none; font: 600 10.5px/1 var(--ui); padding: 5px 8px; border-radius: 6px; background: var(--ink-3); color: var(--fg-2); white-space: nowrap; }
  .mbtn { height: 30px; display: inline-flex; align-items: center; gap: 7px; padding: 0 10px; border-radius: 8px; border: 1px solid var(--line); background: var(--ink-2); font-size: 12px; font-weight: 600; color: var(--fg-2); position: relative; }
  .mbtn.on { border-color: var(--agent); color: var(--fg); background: var(--agent-dim); }
  .badge { position: absolute; top: -5px; right: -5px; min-width: 16px; height: 16px; border-radius: 999px; background: var(--needs); color: #2a1a00; font: 700 9.5px/16px var(--ui); text-align: center; padding: 0 4px; }

  /* frame strips: wheel and capture */
  .strip { display: none; align-items: center; gap: 14px; padding: 7px 14px; font-size: 12.5px; border-bottom: 1px solid; min-height: 42px; }
  .strip.show { display: flex; }
  .strip .msg { flex: 1; min-width: 0; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
  .strip .msg b { font-weight: 600; }
  .strip .msg span { opacity: .75; margin-left: 6px; }
  .strip.needs { background: linear-gradient(90deg, #2a1d07, #1a150c); border-color: rgb(245 165 36 / 40%); color: #fde7b8; }
  .strip.you { background: linear-gradient(90deg, #072a1e, #0d1a16); border-color: rgb(34 197 139 / 40%); color: #c9f7e3; }
  .strip.agent { background: linear-gradient(90deg, #1d1538, #15131f); border-color: rgb(143 114 255 / 40%); color: #e3dcff; }
  .strip.done { background: linear-gradient(90deg, #0a2140, #0f161f); border-color: rgb(90 169 255 / 40%); color: #d3e7ff; }
  .strip.peer { background: linear-gradient(90deg, #33141a, #1c1214); border-color: rgb(255 107 107 / 40%); color: #ffd9d9; }
  .strip.rec { background: linear-gradient(90deg, #2e0f14, #1a1113); border-color: rgb(255 77 94 / 35%); color: #ffd8dc; }
  .recdot { width: 9px; height: 9px; border-radius: 50%; background: var(--rec); box-shadow: 0 0 0 4px rgb(255 77 94 / 20%); animation: blink 1.2s steps(1) infinite; flex: none; }
  .strip .sbtn { height: 26px; padding: 0 10px; border-radius: 7px; font-size: 11.5px; font-weight: 600; border: 1px solid rgb(255 255 255 / 16%); background: rgb(255 255 255 / 6%); }
  .wheel { display: inline-grid; grid-template-columns: 1fr 1fr; position: relative; background: rgb(0 0 0 / 35%); border-radius: 999px; padding: 3px; border: 1px solid rgb(255 255 255 / 10%); flex: none; }
  .wheel button { position: relative; z-index: 1; padding: 5px 13px; font-size: 11.5px; font-weight: 700; border-radius: 999px; letter-spacing: .03em; color: rgb(255 255 255 / 60%); }
  .wheel button.held { color: #0c0d10; }
  .wheel .knob { position: absolute; top: 3px; bottom: 3px; left: 3px; width: calc(50% - 3px); border-radius: 999px; transition: transform .35s cubic-bezier(.3,1.3,.5,1), background .3s, width .3s, left .3s; }
  .wheel[data-held="you"] .knob { background: var(--you); transform: translateX(0); }
  .wheel[data-held="agent"] .knob { background: var(--agent); transform: translateX(100%); }
  .wheel[data-held="none"] .knob { background: var(--needs); width: 14px; left: calc(50% - 7px); }
  .wheel[data-held="agent"] button.held { color: #fff; }

  /* ---------- body: loom + stage + thread ---------- */
  .body { flex: 1; display: grid; grid-template-columns: auto minmax(0, 1fr) auto; min-height: 0; position: relative; }
  .loom { width: 58px; background: var(--ink-2); border-right: 1px solid var(--line-soft); display: flex; flex-direction: column; gap: 4px; padding: 10px 8px; overflow: hidden; transition: width .35s cubic-bezier(.2,.9,.3,1); }
  .loom.open { width: 262px; }
  .lsect { font: 500 9.5px/1 var(--mono); letter-spacing: .12em; text-transform: uppercase; color: var(--fg-3); padding: 10px 6px 4px; white-space: nowrap; height: 24px; }
  #win:not(.tabs-left) .loom .lsect:first-child { display: none; }
  .loom:not(.open) .lsect { color: transparent; border-top: 1px solid var(--line-soft); height: 10px; padding: 0; margin: 6px 4px 2px; }
  .room { text-align: left; display: grid; grid-template-columns: 26px minmax(0, 1fr) auto; gap: 10px; align-items: center; height: 34px; padding: 0 8px 0 7px; border-radius: 9px; color: var(--fg-2); font-size: 13px; white-space: nowrap; position: relative; }
  .room:hover { background: var(--ink-3); color: var(--fg); }
  .room.on { background: var(--ink-3); color: var(--fg); }
  .room .ic { width: 26px; height: 26px; display: grid; place-items: center; font-size: 14px; }
  .room .lab, .room .cnt { opacity: 0; transition: opacity .2s; }
  .loom.open .room .lab, .loom.open .room .cnt { opacity: 1; }
  .room .cnt { font: 600 10.5px/1 var(--ui); padding: 3px 6px; border-radius: 999px; background: var(--ink-4); color: var(--fg-2); }
  .room .cnt.warn { background: var(--needs); color: #2a1a00; }
  .room .cnt.rec { background: var(--rec); color: #fff; }
  .loom:not(.open) .room .dotc { position: absolute; left: 27px; top: 5px; width: 8px; height: 8px; border-radius: 50%; border: 2px solid var(--ink-2); }
  .loom.open .room .dotc { display: none; }
  .lane { display: grid; grid-template-columns: 34px minmax(0, 1fr); gap: 10px; align-items: center; padding: 3px 4px; border-radius: 10px; white-space: nowrap; animation: tabIn .35s cubic-bezier(.2,.9,.3,1.2) both; }
  .loom.open .lane { background: var(--ink-1); border: 1px solid var(--line-soft); padding: 7px; align-items: start; }
  .ring { width: 34px; height: 34px; border-radius: 50%; display: grid; place-items: center; position: relative; font: 700 11px/1 var(--ui); flex: none; }
  .ring svg { position: absolute; inset: 0; transform: rotate(-90deg); }
  .ring .track { stroke: var(--ink-4); }
  .ring .arc { stroke-linecap: round; transition: stroke-dashoffset .6s; }
  .ring.agent { color: var(--agent); } .ring.agent .arc { stroke: var(--agent); }
  .ring.needs { color: var(--needs); } .ring.needs .arc { stroke: var(--needs); }
  .ring.needs::after { content: ""; position: absolute; inset: -3px; border-radius: 50%; border: 1.5px solid var(--needs); animation: halo 1.6s infinite; }
  @keyframes halo { from { transform: scale(.9); opacity: .9; } to { transform: scale(1.25); opacity: 0; } }
  .ring.done { color: var(--done); } .ring.done .arc { stroke: var(--done); }
  .ring.sleep { color: var(--fg-3); } .ring.sleep .arc { stroke: var(--fg-3); stroke-dasharray: 2 4 !important; }
  .ring.you { color: var(--you); } .ring.you .arc { stroke: var(--you); }
  .ring.rec { color: var(--rec); } .ring.rec .arc { stroke: var(--rec); }
  .ring .where { position: absolute; right: -3px; bottom: -3px; width: 14px; height: 14px; border-radius: 50%; background: #3a2026; color: var(--peer); font: 700 7.5px/10px var(--ui); text-align: center; border: 2px solid var(--ink-2); }
  .lane-info { opacity: 0; transition: opacity .2s; min-width: 0; }
  .loom.open .lane-info { opacity: 1; }
  .lane-info strong { display: block; font-size: 12.5px; overflow: hidden; text-overflow: ellipsis; }
  .lane-info span { display: block; font-size: 11.5px; color: var(--fg-3); overflow: hidden; text-overflow: ellipsis; }
  .thumb { margin-top: 8px; height: 70px; border-radius: 7px; background: #f6f8fb; position: relative; overflow: hidden; border: 1px solid var(--line); }
  .thumb .tb { position: absolute; left: 8px; right: 8px; height: 6px; border-radius: 3px; background: #dfe5ee; }
  .thumb .cur { position: absolute; width: 9px; height: 9px; border-radius: 50%; background: var(--agent); box-shadow: 0 0 0 4px rgb(143 114 255 / 25%); animation: wander 3s ease-in-out infinite; }
  @keyframes wander { 0%,100% { left: 20%; top: 30%; } 40% { left: 62%; top: 52%; } 70% { left: 40%; top: 70%; } }
  .loom-toggle { margin-top: auto; height: 26px; border-radius: 7px; color: var(--fg-3); font-size: 12px; text-align: left; padding: 0 10px; white-space: nowrap; flex: none; }
  .loom-toggle:hover { background: var(--ink-3); color: var(--fg); }
  .appicon { width: 26px; height: 26px; border-radius: 8px; display: grid; place-items: center; font-size: 12px; background: var(--ink-4); }
  .loom { overflow-y: auto; scrollbar-width: none; }
  .loom::-webkit-scrollbar { display: none; }
  /* rooms: a vertical icon stack when folded, four tiles when open */
  .rooms { display: grid; gap: 4px; flex: none; }
  .loom.open .rooms { grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 4px; margin-bottom: 4px; }
  .loom.open .room.rm { grid-template-columns: 1fr; height: 52px; padding: 6px 0 5px; justify-items: center; align-content: center; gap: 1px; font-size: 10.5px; background: var(--ink-1); border: 1px solid var(--line-soft); }
  .loom.open .room.rm.on { border-color: var(--line); background: var(--ink-3); }
  .loom.open .room.rm .ic { height: 20px; }
  .loom.open .room.rm .cnt { position: absolute; top: 3px; right: 4px; padding: 2px 5px; font-size: 9px; }
  /* crew: Grok-style agent list (today's sidebar roster) */
  .agentrow { display: grid; grid-template-columns: 26px minmax(0, 1fr) auto; gap: 10px; align-items: center; height: 34px; padding: 0 6px 0 7px; border-radius: 9px; white-space: nowrap; text-align: left; flex: none; }
  .agentrow:hover { background: var(--ink-3); }
  .agentrow.on { background: var(--ink-3); }
  .av { width: 26px; height: 26px; border-radius: 50%; display: grid; place-items: center; font: 700 11px/1 var(--ui); position: relative; flex: none; }
  .av .wk { position: absolute; right: -2px; bottom: -2px; width: 9px; height: 9px; border-radius: 50%; border: 2px solid var(--ink-2); }
  .agentrow .nm { font-size: 13px; color: var(--fg); overflow: hidden; text-overflow: ellipsis; }
  .agentrow .nm small { display: block; font-size: 11px; color: var(--fg-3); line-height: 1.2; overflow: hidden; text-overflow: ellipsis; }
  .agentrow .st { font: 600 10px/1 var(--ui); padding: 3px 6px; border-radius: 999px; }
  .agentrow .nm, .agentrow .st { opacity: 0; transition: opacity .2s; }
  .loom.open .agentrow .nm, .loom.open .agentrow .st { opacity: 1; }
  /* conversations: today's sidebar "Conversations" + history drawer */
  .convs { display: none; flex: none; }
  .loom.open .convs { display: grid; gap: 1px; }
  .conv { display: grid; grid-template-columns: minmax(0, 1fr) auto; gap: 8px; align-items: center; height: 30px; padding: 0 8px; border-radius: 8px; font-size: 12.5px; color: var(--fg-2); text-align: left; white-space: nowrap; }
  .conv:hover { background: var(--ink-3); color: var(--fg); }
  .conv.on { background: var(--ink-3); color: var(--fg); }
  .conv .ct { overflow: hidden; text-overflow: ellipsis; }
  .conv .ct i { font-style: normal; margin-right: 6px; }
  .conv .cm { font: 500 10.5px/1 var(--mono); color: var(--fg-3); }
  .conv .cm.live { color: var(--rec); }
  .conv.search { color: var(--fg-3); }
  .convicon { display: grid; }
  .loom.open .convicon { display: none; }
  .lsect.row { display: flex; justify-content: space-between; align-items: center; }
  .lsect.row b { font: 600 13px/1 var(--ui); color: var(--fg-3); letter-spacing: 0; }
  .loom:not(.open) .lsect.row b { display: none; }
  .appsrow { display: grid; gap: 4px; flex: none; }
  .loom.open .appsrow { grid-template-columns: repeat(5, 30px); padding: 0 4px; }
  .appsrow .appicon { width: 30px; height: 30px; margin: 0 auto; }
  .loom:not(.open) .appsrow .appicon { width: 26px; height: 26px; }

  /* ---------- page: new tab = feed ---------- */
  .nt { min-height: 100%; background: var(--mg-bg); color: var(--mg-ink); font-family: var(--mg-font); padding: 30px 22px 48px; }
  .nt-col { max-width: 640px; margin: 0 auto; }
  .nt-greet { font: 600 26px/1.15 var(--mg-display); text-align: center; letter-spacing: -.01em; }
  .nt-sub { text-align: center; color: var(--mg-ink-2); font-size: 13px; margin: 4px 0 16px; }
  .fakebox { background: var(--mg-card); border: 1px solid var(--mg-line); border-radius: 20px; padding: 10px 12px 12px; box-shadow: 0 10px 30px -18px rgb(120 80 40 / 35%); }
  .fb-verbs { display: flex; gap: 4px; }
  .fb-verbs span { font: 700 11px/1 var(--mg-font); padding: 6px 10px; border-radius: 999px; color: var(--mg-ink-2); background: var(--mg-surface); }
  .fb-verbs span.on { background: var(--mg-ink); color: var(--mg-bg); }
  .fakebox .ph { color: var(--mg-ink-2); font-size: 15px; padding: 10px 4px 12px; }
  .fb-sugg { display: flex; flex-wrap: wrap; gap: 6px; }
  .fb-sugg button { font: 600 12px/1 var(--mg-font); padding: 7px 10px; border-radius: 999px; border: 1px solid var(--mg-line); background: var(--mg-bg); color: var(--mg-ink); text-align: left; }
  .fb-sugg button b { font-weight: 700; color: var(--mg-coral-ink); margin-right: 4px; }
  .feed-h { display: flex; align-items: center; gap: 6px; margin: 22px 0 10px; flex-wrap: wrap; }
  .feed-h span { font: 700 12px/1 var(--mg-font); padding: 6px 10px; border-radius: 999px; color: var(--mg-ink-2); }
  .feed-h span.on { background: var(--mg-ink); color: var(--mg-bg); }
  .feed-h span em { font-style: normal; background: color-mix(in srgb, #f5a524 30%, var(--mg-card)); color: color-mix(in srgb, #c27400 75%, var(--mg-ink)); border-radius: 999px; padding: 1px 6px; margin-left: 4px; font-size: 10.5px; }
  .post { background: var(--mg-card); border: 1px solid var(--mg-line); border-radius: 16px; padding: 14px 16px; display: grid; grid-template-columns: 34px minmax(0, 1fr); gap: 12px; margin-bottom: 10px; position: relative; }
  .post.needs { box-shadow: inset 3px 0 0 var(--needs); }
  .post .pav { width: 34px; height: 34px; border-radius: 50%; display: grid; place-items: center; font: 700 12px/1 var(--mg-display); color: var(--mg-on-accent); }
  .post .who { font-size: 12px; color: var(--mg-ink-2); margin-bottom: 3px; }
  .post .who b { color: var(--mg-ink); font-weight: 700; }
  .post strong { display: block; font: 600 15px/1.3 var(--mg-display); margin-bottom: 3px; }
  .post p { font-size: 13px; color: var(--mg-ink-2); }
  .post blockquote { margin-top: 8px; padding: 9px 12px; border-radius: 10px; background: var(--mg-surface); font-size: 12.5px; color: var(--mg-ink-2); }
  .post .acts { margin-top: 10px; }
  .post .spark { margin-top: 8px; width: 100%; height: 44px; display: block; }
  .post .head { display: flex; align-items: center; gap: 8px; font-size: 12px; color: var(--mg-ink-2); margin-bottom: 4px; }
  .post .head b { color: var(--mg-ink); font-weight: 700; }
  .post .head .sp { flex: 1; }
  .stp { font: 700 10.5px/1 var(--mg-font); padding: 4px 8px; border-radius: 999px; display: inline-flex; align-items: center; gap: 5px; white-space: nowrap; }
  .stp.discuss { background: color-mix(in srgb, var(--mg-plum) 18%, var(--mg-card)); color: color-mix(in srgb, var(--mg-plum) 70%, var(--mg-ink)); }
  .stp.working { background: color-mix(in srgb, var(--mg-teal) 18%, var(--mg-card)); color: color-mix(in srgb, var(--mg-teal) 70%, var(--mg-ink)); }
  .stp.working::before { content: ""; width: 6px; height: 6px; border-radius: 50%; background: #2bb3a8; animation: blink 1.4s steps(1) infinite; }
  .stp.waiting { background: color-mix(in srgb, #f5a524 22%, var(--mg-card)); color: color-mix(in srgb, #c27400 75%, var(--mg-ink)); }
  .stp.delivered { background: color-mix(in srgb, #5aa9ff 20%, var(--mg-card)); color: color-mix(in srgb, #2f7fe0 75%, var(--mg-ink)); }
  .stp.look { background: var(--mg-surface); color: var(--mg-ink-2); }
  .xch { display: grid; gap: 4px; margin-top: 6px; font-size: 12.5px; }
  .xch div { color: var(--mg-ink-2); }
  .xch div b { color: var(--mg-ink); font-weight: 700; margin-right: 4px; }
  .work { margin-top: 10px; border-top: 1px dashed var(--mg-line); padding-top: 8px; display: grid; gap: 2px; }
  .work .sum { font: 700 11.5px/1 var(--mg-font); color: var(--mg-ink-2); margin-bottom: 4px; }
  .wrow { display: grid; grid-template-columns: 16px minmax(0, 1fr) auto; gap: 8px; align-items: center; font-size: 12.5px; padding: 3px 0 3px 10px; border-left: 2px solid var(--mg-line); }
  .wrow .s { font-size: 12px; text-align: center; }
  .wrow .m { font: 600 10.5px/1 var(--mg-font); color: var(--mg-ink-2); white-space: nowrap; }
  .wrow .lanechip { font: 700 10px/1 var(--ui); padding: 3px 6px; border-radius: 999px; background: color-mix(in srgb, #8f72ff 18%, var(--mg-card)); color: color-mix(in srgb, #6b4fe0 75%, var(--mg-ink)); }
  .foot { display: flex; align-items: center; gap: 10px; margin-top: 10px; flex-wrap: wrap; }
  .foot .avs { display: flex; }
  .foot .avs i { width: 20px; height: 20px; border-radius: 50%; display: grid; place-items: center; font: 700 9px/1 var(--mg-display); font-style: normal; color: var(--mg-on-accent); border: 2px solid var(--mg-card); margin-left: -5px; }
  .foot .avs i:first-child { margin-left: 0; }
  .foot .meta { font: 600 11px/1 var(--mg-font); color: var(--mg-ink-2); }
  .foot .sp { flex: 1; }
  .updates { display: flex; justify-content: center; margin: -2px 0 10px; }
  .updates button { font: 700 12px/1 var(--mg-font); padding: 7px 12px; border-radius: 999px; background: var(--mg-ink); color: var(--mg-bg); box-shadow: 0 6px 16px -8px rgb(0 0 0 / 40%); }
  .post .why { font: 600 10.5px/1 var(--mg-font); color: var(--mg-ink-2); background: var(--mg-surface); border-radius: 999px; padding: 4px 8px; display: inline-block; margin-top: 8px; }

  .stage { position: relative; min-width: 0; overflow: hidden; background: #fff; }
  .stage-inner { position: absolute; inset: 0; overflow: auto; animation: fade .3s ease both; }
  @keyframes fade { from { opacity: 0; } }
  .dim { filter: saturate(.6) brightness(.55); }

  /* thread panel (today's Chat + HUD, docked to the tab) */
  .thread { width: 0; overflow: hidden; background: var(--mg-bg); border-left: 1px solid var(--line-soft); transition: width .35s cubic-bezier(.2,.9,.3,1); color: var(--mg-ink); font-family: var(--mg-font); }
  .thread.open { width: 330px; }
  .th-wrap { width: 330px; height: 100%; display: grid; grid-template-rows: auto auto minmax(0, 1fr) auto; }
  .th-head { display: flex; align-items: center; gap: 8px; padding: 10px 12px; border-bottom: 1px solid var(--mg-line); background: var(--mg-surface); }
  .ctx { display: inline-flex; align-items: center; gap: 6px; padding: 4px 9px; border-radius: 999px; background: var(--mg-card); border: 1px solid var(--mg-line); font-size: 11.5px; font-weight: 600; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; max-width: 210px; }
  .th-head .sp { flex: 1; }
  .th-head .ib { width: 26px; height: 26px; border-radius: 7px; color: var(--mg-ink-2); }
  .th-body { overflow: auto; padding: 14px 12px; display: grid; gap: 10px; align-content: start; font-size: 13px; line-height: 1.5; }
  .bub { padding: 9px 12px; border-radius: 14px; max-width: 92%; }
  .bub.me { justify-self: end; background: var(--mg-coral); color: var(--mg-on-accent); border-bottom-right-radius: 5px; font-weight: 500; }
  .bub.ai { background: var(--mg-card); border: 1px solid var(--mg-line); border-bottom-left-radius: 5px; }
  .bub.ai b { font-weight: 700; }
  .bub ol { padding-left: 18px; margin-top: 4px; }
  .acts { display: flex; flex-wrap: wrap; gap: 6px; }
  .mgbtn { height: 28px; padding: 0 11px; border-radius: 999px; font: 600 12px/1 var(--mg-font); border: 1px solid var(--mg-line); background: var(--mg-card); color: var(--mg-ink); }
  .mgbtn.primary { background: var(--mg-coral-ink); border-color: var(--mg-coral-ink); color: var(--mg-on-accent); }
  .mgbtn.teal { background: color-mix(in srgb, var(--mg-teal) 16%, var(--mg-card)); border-color: color-mix(in srgb, var(--mg-teal) 40%, var(--mg-card)); color: color-mix(in srgb, var(--mg-teal) 70%, var(--mg-ink)); }
  .note-live { background: var(--mg-card); border: 1px solid var(--mg-line); border-radius: 12px; padding: 10px 12px; }
  .note-live .k { font: 700 10px/1 var(--mg-font); letter-spacing: .08em; text-transform: uppercase; color: var(--mg-ink-2); margin-bottom: 6px; }
  .note-live p { font-size: 12.5px; }
  .note-live p + p { margin-top: 5px; }
  .todo { display: flex; gap: 8px; align-items: center; padding: 7px 0; border-top: 1px dashed var(--mg-line); font-size: 12.5px; }
  .todo:first-of-type { border-top: 0; }
  .todo i { width: 14px; height: 14px; border-radius: 4px; border: 1.5px solid var(--mg-ink-2); flex: none; }
  .todo span { flex: 1; }
  .th-comp { padding: 10px 12px 12px; border-top: 1px solid var(--mg-line); background: var(--mg-surface); }
  .th-comp .box { background: var(--mg-card); border: 1px solid var(--mg-line); border-radius: 14px; padding: 9px 12px; font-size: 12.5px; color: var(--mg-ink-2); display: flex; align-items: center; gap: 8px; }
  .th-comp .box span { flex: 1; }
  .th-comp .tc { display: inline-flex; background: var(--mg-surface); border-radius: 999px; padding: 2px; font-size: 10.5px; font-weight: 700; }
  .th-comp .tc i { font-style: normal; padding: 3px 8px; border-radius: 999px; color: var(--mg-ink-2); }
  .th-comp .tc i.on { background: var(--mg-card); color: var(--mg-ink); box-shadow: 0 1px 2px rgb(0 0 0 / 12%); }

  /* plan dropdown */
  .plan { position: absolute; left: 130px; right: 150px; top: 88px; z-index: 30; background: var(--ink-1); border: 1px solid var(--line); border-radius: var(--r-lg); box-shadow: 0 30px 60px -20px rgb(0 0 0 / 80%); overflow: hidden; animation: drop .28s cubic-bezier(.2,.9,.3,1) both; }
  @keyframes drop { from { transform: translateY(-6px); opacity: 0; } }
  .plan-row { display: flex; align-items: center; gap: 8px; padding: 9px 14px; font-size: 12.5px; color: var(--fg-2); flex-wrap: wrap; }
  .plan-row + .plan-row { border-top: 1px solid var(--line-soft); }
  .plan-row .k { font: 500 10.5px/1 var(--mono); color: var(--fg-3); width: 62px; flex: none; text-transform: uppercase; letter-spacing: .06em; }
  .plan-main { padding: 14px; background: linear-gradient(180deg, rgb(143 114 255 / 10%), transparent); }
  .plan-main strong { font-size: 14px; display: block; }
  .plan-main span { color: var(--fg-2); font-size: 12.5px; }
  .steps-preview { display: flex; flex-wrap: wrap; gap: 6px; margin-top: 10px; }
  .steps-preview i { font: 500 11px/1 var(--mono); font-style: normal; padding: 5px 7px; border-radius: 6px; background: var(--ink-3); color: var(--fg-2); }
  .steps-preview i.ask { background: var(--needs-dim); color: var(--needs); }
  .pill { display: inline-flex; align-items: center; gap: 6px; padding: 3px 8px; border-radius: 999px; font-size: 11px; font-weight: 600; }
  .pill.ok { background: var(--you-dim); color: var(--you); }
  .pill.no { background: rgb(255 255 255 / 5%); color: var(--fg-3); text-decoration: line-through; }
  .pill.ask { background: var(--needs-dim); color: var(--needs); }
  .plan-foot { display: flex; justify-content: space-between; align-items: center; gap: 10px; padding: 10px 14px; background: var(--ink-2); border-top: 1px solid var(--line-soft); }
  .btn { height: 30px; padding: 0 13px; border-radius: 8px; font-size: 12.5px; font-weight: 600; display: inline-flex; align-items: center; gap: 6px; border: 1px solid var(--line); background: var(--ink-3); white-space: nowrap; }
  .btn:hover { background: var(--ink-4); }
  .btn.primary { background: var(--agent); border-color: var(--agent); color: #fff; }
  .btn.amber { background: var(--needs); border-color: var(--needs); color: #2a1a00; }
  .btn:disabled { opacity: .35; cursor: default; }
  kbd { font: 500 10.5px/1 var(--mono); padding: 3px 5px; border-radius: 4px; border: 1px solid var(--line); color: var(--fg-3); }

  /* tape */
  .tape { display: none; background: var(--ink-2); border-top: 1px solid var(--line-soft); padding: 10px 14px 12px; }
  .tape.show { display: block; }
  .tape-head { display: flex; align-items: center; gap: 12px; margin-bottom: 9px; font-size: 12px; }
  .tape-head .t { font: 500 10px/1 var(--mono); letter-spacing: .12em; text-transform: uppercase; color: var(--fg-3); white-space: nowrap; }
  .tape-head .cap { flex: 1; color: var(--fg-2); min-width: 0; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
  .tape-head .cap b { color: var(--fg); font-weight: 600; }
  .reel { display: grid; grid-auto-flow: column; grid-auto-columns: minmax(0, 1fr); gap: 4px; }
  .frame { height: 46px; border-radius: 7px; background: var(--ink-1); border: 1px solid var(--line-soft); display: grid; align-content: space-between; padding: 6px 8px 6px 10px; text-align: left; position: relative; overflow: hidden; }
  .frame::before { content: ""; position: absolute; left: 0; top: 0; bottom: 0; width: 3px; background: var(--agent); }
  .frame.h::before { background: var(--you); }
  .frame.f::before { background: var(--done); }
  .frame small { font: 500 9.5px/1 var(--mono); color: var(--fg-3); }
  .frame span { font-size: 11.5px; color: var(--fg-2); white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
  .frame.sel { border-color: var(--fg-2); background: var(--ink-3); }
  .frame.sel span { color: var(--fg); }

  /* narration */
  .narr { position: sticky; top: 16px; display: grid; gap: 12px; }
  .card { background: var(--ink-1); border: 1px solid var(--line-soft); border-radius: var(--r-lg); padding: 18px; }
  .n-k { font: 500 10.5px/1 var(--mono); letter-spacing: .14em; text-transform: uppercase; color: var(--fg-3); }
  .narr h2 { font: 400 30px/1.05 var(--display); margin: 8px 0 10px; }
  .narr h2 em { color: #cbbcff; }
  .narr p { color: var(--fg-2); font-size: 13.5px; }
  .narr p + p { margin-top: 9px; }
  .narr strong { color: var(--fg); font-weight: 600; }
  .today { border-color: rgb(255 107 107 / 25%); background: linear-gradient(180deg, rgb(255 107 107 / 6%), var(--ink-1)); }
  .today .n-k { color: #ff9a9a; }
  .today p { font-size: 12.5px; margin-top: 8px; }
  .under { border-style: dashed; }
  .under p { font-size: 12.5px; margin-top: 8px; }
  .navrow { display: flex; gap: 8px; }
  .navrow .btn { flex: 1; justify-content: center; }

  /* ---------- page: Kyoto ---------- */
  .kyoto { max-width: 700px; margin: 36px auto 60px; padding: 0 28px; font-family: var(--read); color: #2b2721; }
  .kyoto .cat { font: 700 11px/1 var(--ui); letter-spacing: .1em; text-transform: uppercase; color: #8d4e22; margin-bottom: 10px; }
  .kyoto h3 { font: 500 38px/1.1 var(--read); color: #1a1815; letter-spacing: -.02em; margin-bottom: 12px; }
  .kyoto .by { font: 400 12.5px/1 var(--ui); color: #716b61; padding-bottom: 16px; border-bottom: 1px solid #e9e3d7; margin-bottom: 20px; }
  .kyoto p { font-size: 17.5px; line-height: 1.65; margin-bottom: 18px; }
  .kyoto .hero { height: 210px; border-radius: 12px; margin: 20px 0 24px; background: linear-gradient(160deg, #cdb894 0%, #9a8770 55%, #6f6150 100%); position: relative; overflow: hidden; }
  .kyoto .hero::after { content: ""; position: absolute; inset: 0; background: repeating-linear-gradient(90deg, transparent 0 46px, rgb(255 255 255 / 7%) 46px 52px); }
  .kyoto .src { background: linear-gradient(transparent 55%, rgb(143 114 255 / 22%) 55%); }

  /* ---------- page: Magican Home (today's /home, in a tab) ---------- */
  .mg { min-height: 100%; background: var(--mg-bg); color: var(--mg-ink); font-family: var(--mg-font); padding: 28px 34px 40px; }
  .mg-top { display: flex; align-items: baseline; gap: 12px; margin-bottom: 4px; }
  .mg-h { font: 600 28px/1.1 var(--mg-display); letter-spacing: -.01em; }
  .rt { font-size: 11.5px; font-weight: 600; color: #3c9a73; }
  .mg-sub { color: var(--mg-ink-2); font-size: 13px; margin-bottom: 16px; }
  .mg-comp { background: var(--mg-card); border: 1px solid var(--mg-line); border-radius: 18px; padding: 12px 14px; box-shadow: 0 6px 20px -12px rgb(120 80 40 / 25%); margin-bottom: 20px; }
  .mg-comp .ph { color: var(--mg-ink-2); font-size: 14px; margin-bottom: 10px; }
  .mg-chips { display: flex; flex-wrap: wrap; gap: 6px; }
  .mg-chips span { font-size: 12px; font-weight: 600; padding: 5px 11px; border-radius: 999px; background: var(--mg-surface); border: 1px solid var(--mg-line); }
  .mg-feed { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 12px; }
  .mg-card { background: var(--mg-card); border: 1px solid var(--mg-line); border-radius: 16px; padding: 14px 16px; display: grid; gap: 6px; align-content: start; }
  .mg-card .k { font: 700 10px/1 var(--mg-font); letter-spacing: .08em; text-transform: uppercase; color: var(--mg-ink-2); display: flex; gap: 6px; align-items: center; }
  .mg-card .k i { width: 7px; height: 7px; border-radius: 50%; display: inline-block; }
  .mg-card strong { font: 600 15px/1.3 var(--mg-display); }
  .mg-card p { font-size: 12.5px; color: var(--mg-ink-2); }
  .mg-card .acts { margin-top: 4px; }
  .mg-card.wide { grid-column: 1 / -1; }
  .prog { height: 6px; border-radius: 3px; background: var(--mg-surface); overflow: hidden; margin-top: 4px; }
  .prog i { display: block; height: 100%; background: var(--mg-teal); border-radius: 3px; }

  /* ---------- page: Northstar portal ---------- */
  .portal { min-height: 100%; background: #f6f8fb; color: #0f172a; font-family: var(--ui); padding: 24px 32px; position: relative; }
  .p-head { display: flex; justify-content: space-between; align-items: center; padding-bottom: 16px; border-bottom: 1px solid #e2e8f0; margin-bottom: 22px; }
  .p-brand { font-weight: 700; font-size: 16px; }
  .p-nav { display: flex; gap: 18px; font-size: 13px; color: #64748b; }
  .p-nav .on { color: #0f172a; font-weight: 600; }
  .p-card { background: #fff; border: 1px solid #e2e8f0; border-radius: 12px; padding: 22px; max-width: 700px; margin: 0 auto; box-shadow: 0 1px 2px rgb(0 0 0 / 4%); position: relative; }
  .p-card h4 { font-size: 18px; margin-bottom: 4px; }
  .p-card > p { font-size: 13px; color: #64748b; margin-bottom: 16px; }
  .sso { padding: 16px; border-radius: 10px; background: #fffbeb; border: 1px solid #fde68a; }
  .sso b { display: block; color: #92400e; font-size: 13px; }
  .sso span { font-size: 12px; color: #b45309; }
  .sso .field { margin-top: 10px; height: 34px; border-radius: 7px; border: 1px solid #e5d3a1; background: #fff; display: flex; align-items: center; padding: 0 10px; font: 400 13px/1 var(--mono); color: #475569; }
  .sso .go { margin-top: 10px; padding: 8px 14px; border-radius: 7px; background: #1e293b; color: #fff; font-size: 12.5px; font-weight: 600; }
  table.inv { width: 100%; border-collapse: collapse; font-size: 13px; }
  .inv th { text-align: left; font-size: 10.5px; text-transform: uppercase; letter-spacing: .05em; color: #94a3b8; padding: 9px 10px; background: #f8fafc; }
  .inv td { padding: 11px 10px; border-top: 1px solid #f1f5f9; }
  .inv .dl { color: #4f46e5; font-weight: 600; font-size: 12px; }
  .inv tr.got td { background: #f0f7ff; }
  .inv tr.got .dl { color: #2563eb; }
  .cursor { position: absolute; width: 20px; height: 20px; pointer-events: none; z-index: 4; filter: drop-shadow(0 3px 6px rgb(0 0 0 / 30%)); }
  .cursor .tag { position: absolute; left: 16px; top: 16px; font: 700 10px/1 var(--ui); padding: 4px 7px; border-radius: 999px; background: var(--agent); color: #fff; white-space: nowrap; }
  .cursor.ghost .tag { background: var(--you); color: #04241a; }
  .locked { position: absolute; inset: 0; background: repeating-linear-gradient(135deg, transparent 0 14px, rgb(15 23 42 / 3%) 14px 28px); pointer-events: none; }
  .tut-target { position: relative; display: inline-block; }
  .tut-target > button { padding: 9px 14px; border-radius: 8px; background: #1e293b; color: #fff; font-size: 12.5px; font-weight: 600; box-shadow: 0 0 0 3px #fff, 0 0 0 5px var(--you), 0 0 0 11px rgb(34 197 139 / 18%); }
  .tut-target .cursor { left: 96px; top: 20px; }
  .coach { position: absolute; left: 0; top: 58px; z-index: 6; width: 300px; background: #0f1a16; color: #dff8ee; border: 1px solid rgb(34 197 139 / 50%); border-radius: 14px; padding: 14px; font-family: var(--ui); box-shadow: 0 20px 40px -12px rgb(0 0 0 / 50%); animation: drop .35s cubic-bezier(.2,.9,.3,1) both; text-align: left; }
  .coach .k { font: 500 10px/1 var(--mono); letter-spacing: .12em; text-transform: uppercase; color: var(--you); }
  .coach strong { display: block; font-size: 14px; margin: 6px 0 4px; }
  .coach p { font-size: 12.5px; color: #a9d9c5; }
  .coach .bar { display: flex; gap: 4px; margin: 10px 0; }
  .coach .bar i { flex: 1; height: 3px; border-radius: 2px; background: rgb(255 255 255 / 12%); }
  .coach .bar i.d { background: var(--you); }
  .coach .acts .btn { height: 26px; font-size: 11.5px; padding: 0 9px; background: rgb(255 255 255 / 6%); border-color: rgb(255 255 255 / 14%); }

  /* ---------- page: meeting ---------- */
  .meet { min-height: 100%; background: #202124; padding: 18px; display: grid; grid-template-rows: 1fr auto; gap: 14px; font-family: var(--ui); }
  .tiles { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 10px; }
  .tile { border-radius: 12px; background: linear-gradient(160deg, #3c4043, #2a2c2f); position: relative; min-height: 150px; display: grid; place-items: center; }
  .tile .av { width: 64px; height: 64px; border-radius: 50%; display: grid; place-items: center; font: 600 22px/1 var(--ui); color: #fff; }
  .tile .nm { position: absolute; left: 10px; bottom: 9px; font-size: 12px; color: #e8eaed; }
  .tile.talk { box-shadow: 0 0 0 3px #8ab4f8 inset; }
  .caption { background: rgb(0 0 0 / 55%); color: #fff; border-radius: 10px; padding: 10px 14px; font-size: 14px; max-width: 640px; justify-self: center; }
  .caption b { color: #8ab4f8; font-weight: 600; }

  /* ---------- sheets / app / circle ---------- */
  .sheet { position: absolute; z-index: 10; right: 22px; top: 22px; bottom: 22px; width: min(430px, calc(100% - 44px)); background: var(--ink-1); color: var(--fg); border: 1px solid var(--line); border-radius: var(--r-lg); box-shadow: 0 30px 70px -20px rgb(0 0 0 / 80%); overflow: auto; font-family: var(--ui); animation: slide .4s cubic-bezier(.2,.9,.3,1) both; }
  @keyframes slide { from { transform: translateX(24px); opacity: 0; } }
  .sheet-h { padding: 18px 20px 14px; border-bottom: 1px solid var(--line-soft); }
  .sheet-h h4 { font: 400 26px/1.1 var(--display); margin-top: 8px; }
  .sheet-b { padding: 14px 20px; display: grid; gap: 14px; font-size: 13px; }
  .sheet-b .row { display: grid; grid-template-columns: 82px minmax(0, 1fr); gap: 10px; align-items: start; }
  .sheet-b .row > span:first-child { font: 500 10.5px/1.8 var(--mono); color: var(--fg-3); text-transform: uppercase; letter-spacing: .06em; }
  .chips { display: flex; flex-wrap: wrap; gap: 6px; }
  .param { font: 500 12px/1 var(--mono); padding: 5px 8px; border-radius: 6px; background: var(--agent-dim); color: #cfc2ff; border: 1px dashed rgb(143 114 255 / 50%); }
  .opt { padding: 9px 10px; border-radius: 9px; border: 1px solid var(--line); background: var(--ink-2); display: flex; gap: 9px; align-items: center; font-size: 12.5px; }
  .opt.sel { border-color: var(--peer); background: var(--peer-dim); }
  .opt i { font-style: normal; width: 22px; height: 22px; border-radius: 50%; display: grid; place-items: center; font: 700 9px/1 var(--ui); background: var(--ink-4); flex: none; }
  .opt small { color: var(--fg-3); display: block; font-size: 11px; }
  .sheet-f { padding: 14px 20px 18px; display: flex; gap: 8px; justify-content: flex-end; border-top: 1px solid var(--line-soft); }

  .appview { min-height: 100%; background: var(--mg-bg); color: var(--mg-ink); font-family: var(--mg-font); display: grid; grid-template-columns: minmax(0, 1fr) 270px; }
  .app-main { padding: 26px 30px; }
  .app-main h4 { font: 600 28px/1 var(--mg-display); }
  .app-main .sub { color: var(--mg-ink-2); font-size: 12.5px; margin: 6px 0 22px; }
  .bars { display: flex; align-items: flex-end; gap: 10px; height: 120px; border-bottom: 1px solid var(--mg-line); margin-bottom: 8px; }
  .bars div { flex: 1; border-radius: 6px 6px 0 0; background: var(--mg-line); position: relative; }
  .bars div.cur { background: var(--mg-coral); }
  .bars div span { position: absolute; top: -18px; left: 0; right: 0; text-align: center; font: 600 10.5px/1 var(--mg-font); color: var(--mg-ink-2); }
  .months { display: flex; gap: 10px; margin-bottom: 20px; }
  .months span { flex: 1; text-align: center; font: 600 10.5px/1 var(--mg-font); color: var(--mg-ink-2); }
  .app-list { display: grid; gap: 6px; }
  .app-list .it { display: grid; grid-template-columns: 1fr auto auto; gap: 14px; align-items: center; padding: 10px 12px; border-radius: 12px; background: var(--mg-card); border: 1px solid var(--mg-line); font-size: 13px; }
  .app-list .it small { color: var(--mg-ink-2); }
  .app-list .it .src { font: 600 11px/1 var(--mg-font); color: var(--mg-ink-2); }
  .app-side { border-left: 1px solid var(--mg-line); background: var(--mg-surface); padding: 22px 18px; display: grid; gap: 12px; align-content: start; font-size: 12.5px; }
  .app-side h5 { font: 700 10px/1 var(--mg-font); letter-spacing: .1em; text-transform: uppercase; color: var(--mg-ink-2); }
  .verb { display: flex; align-items: center; gap: 10px; padding: 10px; border-radius: 12px; background: var(--mg-card); border: 1px solid var(--mg-line); }
  .verb small { display: block; color: var(--mg-ink-2); font-size: 11px; }
  .manifest { font: 400 11.5px/1.65 var(--mono); background: var(--mg-card); border: 1px solid var(--mg-line); border-radius: 10px; padding: 10px 12px; color: var(--mg-ink-2); white-space: pre; overflow: auto; }
  .manifest .c { color: #a89c92; } .manifest .s { color: #1d6d67; } .manifest .k { color: #7a4fb5; }

  .pop { position: absolute; z-index: 40; right: 12px; top: 46px; width: 330px; background: var(--ink-1); border: 1px solid var(--line); border-radius: var(--r-lg); box-shadow: 0 30px 60px -20px rgb(0 0 0 / 80%); animation: drop .3s cubic-bezier(.2,.9,.3,1) both; overflow: hidden; }
  .pop-h { padding: 14px 16px 10px; }
  .pop-h strong { display: block; margin-top: 5px; font-size: 14px; }
  .peerrow { display: grid; grid-template-columns: 30px 1fr auto; gap: 10px; align-items: center; padding: 10px 16px; border-top: 1px solid var(--line-soft); font-size: 12.5px; }
  .peerrow .face { width: 30px; height: 30px; margin: 0; font-size: 11px; }
  .peerrow small { display: block; color: var(--fg-3); font-size: 11px; }
  .tagx { font: 600 10.5px/1 var(--ui); padding: 4px 7px; border-radius: 999px; background: var(--ink-3); color: var(--fg-2); }
  .pop-f { padding: 10px 16px 14px; border-top: 1px solid var(--line-soft); font-size: 11.5px; color: var(--fg-3); }
  .toast { position: absolute; z-index: 20; left: 50%; bottom: 22px; transform: translateX(-50%); width: min(580px, calc(100% - 40px)); display: flex; gap: 12px; align-items: center; padding: 12px 14px; border-radius: 14px; background: #1c1214; border: 1px solid rgb(255 107 107 / 45%); color: #ffe1e1; font-family: var(--ui); font-size: 13px; box-shadow: 0 20px 50px -10px rgb(0 0 0 / 60%); animation: rise .45s cubic-bezier(.2,.9,.3,1) both; }
  @keyframes rise { from { transform: translate(-50%, 14px); opacity: 0; } }
  .toast .msg { flex: 1; min-width: 0; }
  .toast .msg small { display: block; color: #d9a3a3; font-size: 11.5px; }
  .streamtag { position: absolute; top: 10px; left: 50%; transform: translateX(-50%); font: 600 11px/1 var(--ui); padding: 6px 10px; border-radius: 999px; background: var(--peer); color: #2b0910; z-index: 5; white-space: nowrap; }

  /* ---------- sections ---------- */
  .section { margin-top: 64px; }
  .section > .kicker { margin-bottom: 10px; }
  .section h3 { font: 400 38px/1.05 var(--display); margin-bottom: 10px; }
  .section .lede { margin-bottom: 24px; }
  .model { display: grid; grid-template-columns: 1.05fr 1fr; gap: 18px; }
  .flow { padding: 24px; }
  .flow svg { width: 100%; height: auto; display: block; }
  .prims { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 12px; }
  .prim { padding: 16px; }
  .prim h4 { font-size: 14.5px; font-weight: 600; display: flex; align-items: center; gap: 8px; margin-bottom: 5px; }
  .prim h4 i { width: 8px; height: 8px; border-radius: 50%; display: inline-block; }
  .prim p { color: var(--fg-2); font-size: 13px; }
  .prim p em { color: var(--fg); font-style: normal; font-weight: 500; }

  .placement { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 12px; margin-bottom: 18px; }
  .place { padding: 16px; }
  .place h4 { font-size: 14px; font-weight: 600; margin: 6px 0 4px; }
  .place p { color: var(--fg-2); font-size: 12.5px; }
  .map-table { width: 100%; border-collapse: collapse; font-size: 13px; background: var(--ink-1); border: 1px solid var(--line-soft); border-radius: var(--r-lg); overflow: hidden; }
  .map-table th, .map-table td { text-align: left; padding: 11px 14px; border-top: 1px solid var(--line-soft); vertical-align: top; }
  .map-table th { font: 500 10.5px/1 var(--mono); letter-spacing: .1em; text-transform: uppercase; color: var(--fg-3); background: var(--ink-2); border-top: 0; }
  .map-table td:first-child { font-weight: 600; white-space: nowrap; }
  .map-table td:first-child small { display: block; font: 400 11px/1.3 var(--mono); color: var(--fg-3); margin-top: 3px; }
  .map-table td { color: var(--fg-2); }
  .map-table td b { color: var(--fg); font-weight: 600; }
  .where-tag { display: inline-block; font: 600 10.5px/1 var(--ui); padding: 4px 7px; border-radius: 5px; white-space: nowrap; }
  .w-frame { background: var(--agent-dim); color: #cbbcff; }
  .w-tab { background: rgb(255 107 107 / 13%); color: #ffb3b3; }
  .w-panel { background: rgb(78 205 196 / 13%); color: #8fe6df; }
  .w-overlay { background: var(--you-dim); color: #8ff0c9; }
  .w-keep { background: var(--ink-3); color: var(--fg-2); }

  .map { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 12px; }
  .map .card h4 { font-size: 14px; font-weight: 600; margin-bottom: 8px; }
  .map .card ul { list-style: none; display: grid; gap: 7px; }
  .map .card li { font-size: 12.5px; color: var(--fg-2); padding-left: 14px; position: relative; }
  .map .card li::before { content: ""; position: absolute; left: 0; top: 8px; width: 5px; height: 5px; border-radius: 50%; background: var(--fg-3); }
  .tagline { font: 500 10px/1 var(--mono); letter-spacing: .1em; text-transform: uppercase; padding: 4px 7px; border-radius: 5px; background: var(--ink-3); color: var(--fg-3); display: inline-block; margin-bottom: 10px; }
  .qs { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 12px; }
  .qs .card strong { display: block; font-size: 14px; margin-bottom: 6px; }
  .qs .card p { color: var(--fg-2); font-size: 13px; }

  @media (max-width: 1240px) {
    .studio { grid-template-columns: 1fr; }
    .narr { position: static; grid-template-columns: 1fr 1fr; }
    .narr .navrow { grid-column: 1 / -1; }
    .scenes { grid-template-columns: repeat(6, minmax(0, 1fr)); }
    .model, .map, .qs { grid-template-columns: 1fr; }
    .placement { grid-template-columns: repeat(2, minmax(0, 1fr)); }
  }
  @media (max-width: 760px) {
    .deck { padding: 24px 16px 64px; }
    .head { grid-template-columns: 1fr; }
    .legend { justify-content: flex-start; }
    .scenes { grid-template-columns: repeat(3, minmax(0, 1fr)); }
    .narr { grid-template-columns: 1fr; }
    .win { height: 660px; }
    .circle-label, .mbtn .lbl, .verbs { display: none; }
    .thread.open { width: 0; }
    .prims, .placement, .mg-feed { grid-template-columns: 1fr; }
    .appview { grid-template-columns: 1fr; }
    .app-side { display: none; }
    .plan { left: 12px; right: 12px; }
    .map-table-wrap { overflow-x: auto; }
  }
  @media (prefers-reduced-motion: reduce) { *, *::before, *::after { animation: none !important; transition: none !important; } }
`,
    links: String.raw`<link href="https://fonts.googleapis.com/css2?family=Instrument+Sans:wght@400;500;600;700&family=Instrument+Serif:ital@0;1&family=JetBrains+Mono:wght@400;500&family=Newsreader:opsz,wght@6..72,400;6..72,500&family=Quicksand:wght@400;500;600;700&family=Fredoka:wght@500;600&family=Nunito:wght@400..800&family=Outfit:wght@400..700&family=Baloo+2:wght@400..800&family=Fira+Code:wght@400;500;600&family=IBM+Plex+Mono:wght@400;500;600&family=Press+Start+2P&family=Pixelify+Sans:wght@400..700&family=Bricolage+Grotesque:opsz,wght@12..96,400..800&family=Permanent+Marker&family=Special+Elite&family=Space+Grotesk:wght@400..700&family=Lilita+One&family=Rajdhani:wght@400..700&family=Manrope:wght@400..800&family=Geist+Mono:wght@400;500&display=swap" rel="stylesheet">`,
  },
  // onboarding.html: #browser, the source styles, and stylesheet links.
  welcome: {
    markup: String.raw`<main id="browser" class="browser">
    <div class="window-title" id="welcome-window"><img src="brand/mark-onboarding-star.svg" alt="">Magican</div>
    <div class="chrome" id="browser-chrome" aria-hidden="true" hidden>
      <div class="tabstrip"><span class="traffic"><i></i><i></i><i></i></span><div class="tab"><i></i><span id="tab-name">Welcome to Magican</span></div></div>
      <div class="address"><svg fill="none" stroke="currentColor" stroke-width="1.65"><use href="#back"/></svg><svg fill="none" stroke="currentColor" stroke-width="1.65"><use href="#arrow"/></svg><code id="address">magican://welcome</code></div>
    </div>
    <ol class="steps" id="steps" aria-label="Setup progress"></ol>
    <div class="stage" id="stage"></div>
    <footer class="foot" id="flow-footer"></footer>
  </main>`,
    styles: String.raw`
:root {
  color-scheme: light;
  --frame: #f2ebe6; --paper: #fff9f4; --surface: #fff1e7; --card: #fffcfa;
  --line: #e8d8cf; --ink: #2b2230; --soft: #655569; --dim: #6d5d70;
  --accent: #a42d44; --action: #a92c45; --on-action: #fff7f5;
  --pink: #ffe3e5; --lilac: #eee4ff; --plum: #624498; --green: #206950;
  --mint: #e4f4e7; --alert: #8a3d24; --warning: #fff0d9;
  --shade: 0 22px 58px -36px #63364d60;
  --ma-font: 'Nunito', -apple-system, BlinkMacSystemFont, sans-serif;
  --ma-display: 'Fredoka', 'Nunito', -apple-system, sans-serif;
  --ma-mono: 'Geist Mono', 'JetBrains Mono', monospace;
  --hero-size:clamp(3.2rem,6.2vw,6.15rem); --heading-size:clamp(2.2rem,4.1vw,4.1rem);
  --hero-leading:1.05; --heading-leading:1.05; --heading-spacing:-.025em;
  --mint-light:#e4f4e7; --mint-dark:#263c36; --warning-light:#fff0d9; --warning-dark:#493223;
  --on-selected:var(--plum); --on-pink:var(--ink); --on-card:var(--ink); --on-disabled:var(--soft);
  --muted-card:var(--dim); --focus:var(--plum); --on-mint:var(--green); --on-warning:var(--alert);
  --dur-quick:160ms; --dur-base:280ms; --dur-handoff:350ms; --dur-slow:520ms; --dur-reward:900ms; --dur-star-flight:1720ms;
  --spring-pop:cubic-bezier(.34,1.56,.64,1); --ease-settle:cubic-bezier(.22,1,.36,1);
  --driver-you:#238561; --driver-agent:#7854ce; --driver-needs:#9a520c; --driver-done:#2266a8;
}
[data-theme="dark"] {
  color-scheme: dark;
  --frame: #18111c; --paper: #211827; --surface: #302234; --card: #2b2031;
  --line: #4e3b50; --ink: #f7edf5; --soft: #ddc8de; --dim: #c1aac4;
  --accent: #ff9da6; --action: #ffa3ab; --on-action: #481528;
  --pink: #4b283e; --lilac: #372a51; --plum: #d6c0ff; --green: #a0e3c8;
  --mint: #263c36; --alert: #ffd697; --warning: #493223;
  --shade: 0 22px 58px -36px #000;
  --driver-you:#70deb0; --driver-agent:#c1a4ff; --driver-needs:#ffd087; --driver-done:#a1cbff;
}
* { box-sizing: border-box; }
body { margin: 0; color: var(--ink); background: var(--frame); font: 700 15px/1.5 var(--ma-font); }
button, select, textarea { font: inherit; color: inherit; }
button, select { cursor: pointer; }
button:disabled { cursor: default; }
button:focus-visible, select:focus-visible, textarea:focus-visible, input:focus-visible, summary:focus-visible { outline: 3px solid var(--focus); outline-offset: 4px; }
h1, h2, h3, p { margin: 0; }
h1, h2, h3 { line-height: 1.05; }
h1, h2, h3 { font-family:var(--ma-display); overflow-wrap:anywhere; }
h1, h2 { font-weight:500; }
h1 { font-size:var(--hero-size); line-height:var(--hero-leading); letter-spacing:var(--heading-spacing); max-width:8ch; }
h2 { font-size:var(--heading-size); line-height:var(--heading-leading); letter-spacing:var(--heading-spacing); }
[data-palette="mario-8bit"] { --hero-size:clamp(1.8rem,4.6vw,4.25rem); --heading-size:clamp(1.4rem,2.9vw,2.7rem); --heading-leading:1.32; --hero-leading:1.21; --heading-spacing:0em; }
h3 { font-size: 1rem; }
svg { width: 20px; height: 20px; flex: none; vertical-align: middle; }
.sr { position: absolute; width: 1px; height: 1px; overflow: hidden; clip-path: inset(50%); white-space: nowrap; }
[hidden] { display: none !important; }
.layout { width: min(1280px, calc(100% - 56px)); margin: auto; }
.study { min-height: 80px; display: flex; align-items: center; justify-content: space-between; flex-wrap: wrap; gap: 12px; padding-block: 13px; font-family:var(--ma-font); }
.study strong { font-size: 1.08rem; letter-spacing: -.035em; }
.study .sub { color: var(--dim); font-size: .78rem; font-weight: 600; }
.controls { display: flex; flex-wrap: wrap; gap: 8px 11px; align-items: center; }
.control-group { display: flex; align-items: center; gap: 6px; }
.controls label { color: var(--dim); font-size: .76rem; font-weight: 600; }
.controls select, .theme { min-height: 36px; border: 1px solid var(--line); border-radius: 9px; background: var(--card); padding: 4px 9px; font-size: .8rem; }
.theme { display: inline-flex; align-items: center; gap: 6px; }
.theme svg { width: 16px; height: 16px; }
.browser { border: 1px solid var(--line); border-radius: 22px; background: var(--paper); box-shadow: var(--shade); }
.window-title { display:flex; align-items:center; justify-content:center; gap:7px; padding:13px 16px; border-bottom:1px solid var(--line); font-weight:800; font-size:.94rem; }
.chrome { background: var(--surface); border-radius: 21px 21px 0 0; border-bottom: 1px solid var(--line); padding: 8px 15px 0; }
.tabstrip, .address { display: flex; align-items: center; gap: 11px; }
.tabstrip { min-height: 36px; }
.traffic { display: flex; gap: 6px; padding: 0 8px 5px 2px; }
.traffic i { width: 9px; height: 9px; border-radius: 50%; background: #e58b94; }
.traffic i:nth-child(2) { background: #deb56e; }
.traffic i:nth-child(3) { background: #8ebca5; }
.tab { border-radius: 11px 11px 0 0; background: var(--paper); min-width: 155px; padding: 9px 13px; font-size: .78rem; display: flex; align-items: center; gap: 8px; }
.tab i { width: 13px; height: 15px; display: inline-block; border-radius: 55% 52% 62% 62%; background: linear-gradient(145deg,#e3b6ff,#f888a3 65%,#ffbd91); transform: rotate(16deg); }
.address { margin-inline: -15px; border-top: 1px solid var(--line); background: var(--paper); padding: 8px 16px; color: var(--dim); }
.address svg { width: 16px; height: 16px; }
.address code { flex: 1; min-width: 0; background: var(--surface); border-radius: 8px; padding: 5px 11px; font: 500 .76rem/1.6 var(--ma-mono); overflow-wrap: anywhere; }
.steps { list-style: none; margin: 0; padding: 15px clamp(20px, 4vw, 52px) 0; display: flex; flex-wrap: wrap; gap: 9px 17px; color: var(--dim); font-size: .78rem; }
.steps li { display: flex; align-items: center; gap: 6px; }
.steps li[aria-current] { color: var(--accent); }
.steps li::before { content: ""; width: 7px; height: 7px; border: 1px solid currentColor; border-radius: 100%; }
.steps li[aria-current]::before, .steps li.complete::before { background: currentColor; }
.stage { padding: clamp(25px, 4.3vw, 57px) clamp(20px, 4vw, 52px); }
.split { display: grid; grid-template-columns: minmax(0, 1fr) minmax(0, .91fr); gap: clamp(26px, 4.8vw, 70px); align-items: center; min-height: 478px; }
.flow { min-width: 0; }
.overline { font-size: .77rem; color: var(--accent); font-weight: 800; letter-spacing: .09em; text-transform: uppercase; margin-bottom: 14px; }
.intro { color: var(--soft); font-size: clamp(1rem, 1.5vw, 1.19rem); margin: 15px 0 21px; max-width: 38ch; }
.hero em { color: var(--accent); font-style: normal; }
.route-list { display: grid; gap: 9px; max-width: 480px; }
.route { min-width: 0; background: var(--card); border: 1px solid var(--line); border-radius: 15px; text-align: left; display: grid; grid-template-columns: auto 1fr auto; gap: 12px; align-items: center; padding: 12px; }
.route.primary { background: var(--pink); color:var(--on-pink); border-color: color-mix(in srgb, var(--accent), var(--line) 72%); }
.route:hover, .pill:hover, .btn.secondary:hover { border-color: var(--plum); }
.route strong { display: block; font-size: .98rem; }
.route small { display: block; margin-top: 1px; color:var(--muted-card); line-height: 1.35; font-size: .82rem; }
.route.primary small, .route.primary .arrow { color:var(--on-pink); }
.motion-icon { display:block; width:38px; height:38px; flex:none; overflow:visible; color:var(--plum); }
.motion-icon.mint { color:var(--green); }
.route.primary .motion-icon { color:var(--on-pink); }
.motion-icon .ink, .motion-icon .trails { transform-box:fill-box; transform-origin:center; }
.motion-icon .trails { opacity:.55; }
.motion-icon.is-playing .ink { animation:icon-lift var(--dur-base) var(--spring-pop) both; }
.motion-icon.is-playing .trails { animation:icon-trails var(--dur-handoff) var(--ease-settle) both; }
.motion-icon[data-motion="spark"].is-playing .ink { animation:icon-spark var(--dur-handoff) var(--ease-settle) both; }
.motion-icon[data-motion="check"].is-playing .ink { animation:none; }
.motion-icon[data-motion="check"].is-playing path { animation:icon-check var(--dur-base) var(--ease-settle) both; }
.welcome-mark.is-playing { animation:star-hello var(--dur-handoff) var(--ease-settle) both; }
@keyframes icon-lift { from { transform:translateY(3px) scale(.82); opacity:.6; } }
@keyframes icon-trails { from { transform:rotate(-50deg) scale(.6); opacity:0; } }
@keyframes icon-spark { 0% { transform:rotate(-28deg) scale(.65); opacity:.6; } 70% { transform:rotate(5deg) scale(1.07); } }
@keyframes icon-check { from { stroke-dashoffset:1; } }
@keyframes star-hello { 0% { transform:translateY(8px) rotate(-9deg); opacity:.72; } 62% { transform:translateY(-3px) rotate(4deg); } }
.arrow { color: var(--dim); }
.btn { display: inline-flex; align-items: center; justify-content: center; gap: 8px; min-height: 42px; padding: 8px 14px; border-radius: 11px; border: 1px solid transparent; background: var(--action); color: var(--on-action); font-weight: 800; text-align: center; }
.btn:hover:not(:disabled) { border-color:var(--focus); }
.btn.secondary { background:var(--card); color:var(--on-card); border-color:var(--control-border); }
.btn:disabled { color:var(--on-disabled); background:var(--disabled); border:1px dashed var(--control-border); }
.btn.quiet { background: transparent; color: var(--soft); padding-inline: 6px; }
.btn.quiet:hover { color: var(--accent); text-decoration: underline; }
.actions { display: flex; align-items: center; flex-wrap: wrap; gap: 8px; margin-top: 16px; }
.art { position: relative; isolation: isolate; min-width: 0; min-height: 425px; overflow: hidden; border: 1px solid var(--line); border-radius: 26px; display: grid; place-items: center; padding: 24px; background: radial-gradient(ellipse at 15% 10%, var(--lilac), transparent 63%), radial-gradient(ellipse at 85% 80%, var(--pink), transparent 64%), var(--surface); }
.art::before { position: absolute; inset: 0; content: ""; pointer-events: none; background-image: radial-gradient(var(--plum) .7px, transparent .7px); background-size: 18px 18px; opacity: .16; z-index: -1; }
.art.hello { min-height:485px; }
.pointer-glow { position:absolute; z-index:-1; top:0; left:0; width:min(64%,270px); aspect-ratio:1; pointer-events:none;
  background:radial-gradient(circle, var(--lilac) 0%, color-mix(in srgb,var(--pink) 65%,transparent) 35%,transparent 70%);
  opacity:0; transition:opacity var(--dur-base) var(--ease-settle),transform var(--dur-quick) var(--ease-settle); }
.art.is-pointer-lit .pointer-glow { opacity:.78; }
.star-flight { position:absolute; inset:0; width:100%; height:100%; z-index:2; overflow:visible; pointer-events:none; opacity:0; }
.star-flight.is-flying { opacity:1; }
.star-flight.is-flying .traveler { animation:star-flight var(--dur-star-flight) linear both; }
@keyframes star-flight {
  0% { transform:translate(-32px,224px) rotate(-12deg) scale(.72); opacity:0; }
  12% { opacity:.9; }
  30% { transform:translate(112px,160px) rotate(-24deg) scale(1); }
  54% { transform:translate(220px,79px) rotate(-10deg) scale(1.05); }
  77% { transform:translate(339px,75px) rotate(5deg) scale(.86); }
  91% { opacity:.65; }
  100% { transform:translate(466px,26px) rotate(-25deg) scale(.72); opacity:0; }
}
@media (prefers-reduced-motion:reduce) { .star-flight,.pointer-glow { display:none!important; } }
.art.hello::after { content: ""; position: absolute; inset: 15% 6%; border: 1px solid color-mix(in srgb, var(--plum) 28%, transparent); border-radius: 50%; transform: rotate(-25deg); z-index: -1; }
.welcome-mark { width:min(66%,263px); aspect-ratio:1; object-fit:contain; }
.window-title img { width:24px; height:24px; border-radius:6px; flex:none; }
.driver { display:inline-flex; align-items:center; gap:6px; font-size:.76rem; font-weight:800; }
.driver::before { content:""; width:7px; height:7px; border-radius:50%; background:currentColor; }
.driver.you { color:var(--driver-you); } .driver.agent { color:var(--driver-agent); }
.driver.needs { color:var(--driver-needs); } .driver.done { color:var(--driver-done); }
.driver-note { display:flex; align-items:center; justify-content:space-between; flex-wrap:wrap; gap:6px; margin-bottom:8px; }
kbd { background:var(--surface); color:var(--ink); border:1px solid var(--line); padding:2px 5px; border-radius:5px; font:700 .74rem/1 var(--ma-mono); }
.probe-reveal .facts div { animation:check-in var(--dur-base) var(--ease-settle) backwards; }
.probe-reveal .facts div:nth-child(2) { animation-delay:30ms; } .probe-reveal .facts div:nth-child(3) { animation-delay:60ms; }
@keyframes check-in { from { opacity:0; transform:translateY(6px); } }
.dropcard.reward { animation:first-win var(--dur-reward) var(--ease-settle) both; }
@keyframes first-win { 0% { opacity:.58; transform:translateY(9px) scale(.97); } 38% { opacity:1; transform:translateY(0) scale(1.025); } }
.win-mark { display:block; width:118px; height:118px; object-fit:contain; margin:0 auto 13px; }
.spark { position: absolute; color: var(--plum); width: 32px; height: 32px; }
.spark.one { top: 21%; right: 19%; } .spark.two { bottom: 25%; left: 15%; width: 19px; height: 19px; } .spark.three { bottom: 16%; right: 31%; width: 15px; height: 15px; }
.facts { margin: 0 0 14px; display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 7px; }
.facts div { background: var(--card); border: 1px solid var(--line); border-radius: 12px; padding: 9px 10px; }
.facts dt { font-size:.72rem; color:var(--muted-card); }
.art-card .facts dt { color:var(--dim); }
.facts dd { margin: 0; font-weight: 800; font-size: .89rem; }
.status { background: var(--mint); color:var(--on-mint); border-radius: 12px; padding: 10px 12px; margin-top: 12px; font-size: .89rem; }
.status.warn { background: var(--warning); color:var(--on-warning); }
.status.info { background: var(--selected); color:var(--on-selected); }
.status b { display: block; }
.status p { line-height: 1.4; }
.meter { width: min(76%, 225px); aspect-ratio: 1; border-radius: 50%; display: grid; place-items: center; background: conic-gradient(var(--meter-color, var(--plum)) calc(var(--value) * 1%), color-mix(in srgb, var(--plum) 15%, var(--card)) 0); padding: 10px; box-shadow: 0 0 0 14px color-mix(in srgb, var(--card) 60%, transparent), var(--shade); }
.meter > div { background: var(--card); width: 100%; height: 100%; border-radius: 50%; display: grid; place-content: center; text-align: center; }
.meter strong { font:500 clamp(1.6rem,3.7vw,3.2rem)/1 var(--ma-display); }
.meter strong .motion-icon { width:54px; height:54px; margin:auto; }
.meter small { color:var(--muted-card); font-size: .78rem; margin-top: 5px; padding-inline: 9px; }
.meter-art .art-caption { position: absolute; bottom: 22px; inset-inline: 12px; text-align: center; color: var(--soft); font-size: .82rem; }
.tabs { display: flex; gap: 6px; flex-wrap: wrap; margin-bottom: 10px; }
.pill { min-height: 35px; border-radius: 99px; border: 1px solid var(--line); background: var(--card); padding: 5px 12px; font-weight: 800; font-size: .83rem; }
.pill[aria-pressed="true"] { background: var(--selected); color:var(--on-selected); border-color: color-mix(in srgb, var(--plum) 28%, var(--line)); }
.checks { border: 1px solid var(--line); border-radius: 14px; background: var(--card); padding-inline: 12px; }
.check { display: flex; gap: 8px; min-height: 43px; align-items: center; border-bottom: 1px solid var(--line); padding: 7px 0; }
.check:last-child { border-bottom: 0; }
.check input { width: 16px; height: 16px; flex: none; accent-color: var(--plum); }
.check span { flex: 1; font-size: .87rem; }
.check small { display: block; color: var(--dim); font-size: .74rem; line-height: 1.28; }
.check .btn { min-height: 30px; font-size: .75rem; padding: 3px 8px; }
.check .checkmark { color: var(--green); font-size: .78rem; flex: none; }
.note { color: var(--dim); font-size: .8rem; margin-top: 10px; }
.art-card { width: min(100%, 322px); border: 1px solid var(--line); background: var(--card); border-radius: 17px; padding: 17px; box-shadow: var(--shade); }
.art-card > .motion-icon { width:49px; height:49px; margin-bottom:10px; }
.art-card h3 { font-size: 1.12rem; }
.art-card p { font-size:.83rem; color:var(--muted-card); margin-top: 6px; }
.art-card .facts { margin: 15px 0 0; grid-template-columns: 1fr 1fr; }
.art-card .facts div { background: var(--paper); }
.route[aria-pressed="true"] { border-color:var(--focus); background:var(--selected); color:var(--on-selected); }
.route[aria-pressed="true"] :is(small,.arrow),.scope-row[aria-pressed="true"] span { color:var(--on-selected); }
.stack { width: min(95%, 318px); display: grid; gap: 9px; }
.stack .art-card:first-child { transform: rotate(-4deg); }
.stack .art-card:nth-child(2) { transform: rotate(4deg); }
.composer { border: 1px solid var(--line); background: var(--card); border-radius: 15px; padding: 10px; }
.composer textarea { display: block; width: 100%; padding: 8px; min-height: 67px; resize: vertical; border: 0; background: transparent; line-height: 1.35; }
.composer textarea::placeholder { color:var(--muted-card); }
.composer-footer { display: flex; justify-content: space-between; flex-wrap: wrap; gap: 6px; padding-top: 7px; }
.composer-footer .btn { min-height: 35px; }
.dropcard { width: min(100%, 358px); background: var(--card); border: 1px solid var(--line); border-radius: 19px; box-shadow: var(--shade); overflow: hidden; }
.drop-picture { min-height: 134px; display: grid; place-items: center; background: radial-gradient(ellipse at 12% 80%, #ffd493, transparent 64%), linear-gradient(138deg, #fac7dc, #d3bbfa); color: #5b3678; }
.drop-picture svg { width: 70px; height: 70px; transform: rotate(-10deg); stroke-width: 1; }
.drop-body { padding:15px; color:var(--on-card); }
.drop-body h3 { margin-bottom: 5px; }
.drop-body p { font-size:.86rem; color:var(--muted-card); overflow-wrap: anywhere; }
.drop-body .actions { margin-top: 10px; }
.drop-body .btn { min-height: 34px; font-size: .8rem; }
.ma-facts { margin-top:11px; padding:11px; border:1px solid var(--line); border-radius:12px; background:var(--card); }
.ma-facts h3 { font-size:.85rem; }
.ma-facts p { font-size:.82rem; color:var(--soft); margin-top:5px; }
.ma-facts .btn { min-height:34px; font-size:.8rem; margin-top:6px; }
.ma-fact-row { display:flex; justify-content:space-between; align-items:center; gap:7px; margin-top:6px; font-size:.8rem; }
.scope { margin-top: 13px; display: grid; gap: 8px; }
.scope-row { display: flex; justify-content: space-between; align-items: center; gap: 12px; padding: 10px 12px; background: var(--card); border: 1px solid var(--line); border-radius: 11px; text-align: left; }
.scope-row span { color:var(--muted-card); font-size: .82rem; text-align: right; }
dl.service-list { margin: 12px 0 0; }
.service-list div { display: grid; grid-template-columns: minmax(0,1fr) auto; gap: 6px; padding: 7px 0; border-top: 1px solid var(--line); }
.service-list dd { margin: 0; color: var(--green); }
.foot { min-height: 53px; display: flex; align-items: center; justify-content: space-between; flex-wrap: wrap; gap: 6px; padding: 12px clamp(20px, 4vw, 52px); border-top: 1px solid var(--line); color: var(--dim); font-size: .8rem; }
.foot .btn { min-height: 32px; }
.theme-cards { display:grid; grid-template-columns:repeat(3,minmax(0,1fr)); gap:7px; }
.theme-choice { min-width:0; display:grid; justify-items:start; gap:6px; color:var(--on-card); background:var(--card);
  text-align:left; border:1px solid var(--control-border); border-radius:11px; padding:7px; }
.theme-choice[aria-pressed="true"] { color:var(--on-selected); background:var(--selected); border-color:var(--focus); }
.theme-choice-label { display:flex; justify-content:space-between; align-items:center; gap:3px; width:100%; overflow-wrap:anywhere; font-weight:800; font-size:.79rem; }
.theme-choice-label svg { width:13px; height:13px; }
.theme-swatch { width:100%; height:20px; display:flex; overflow:hidden; border:1px solid var(--control-border); border-radius:5px; }
.theme-swatch i:nth-child(1) { flex:2; } .theme-swatch i:nth-child(2) { flex:1; } .theme-swatch i:nth-child(3) { flex:.75; }
.appearance-preview { width:min(100%,356px); background:var(--paper); border:1px solid var(--control-border); border-radius:18px; box-shadow:var(--shade); overflow:hidden; }
.appearance-preview header { display:flex; justify-content:space-between; align-items:center; gap:8px; background:var(--surface); color:var(--ink); border-bottom:1px solid var(--line); padding:9px 13px; font-size:.77rem; }
.preview-body { padding:16px; text-align:center; }
.preview-body img { display:block; width:88px; height:88px; object-fit:contain; margin:0 auto 11px; animation:check-in var(--dur-base) var(--ease-settle) both; }
.preview-body h3 { font-size:clamp(.94rem,2vw,1.48rem); }
.preview-body p { color:var(--soft); font-size:.81rem; margin:5px 0 11px; }
.preview-label { display:inline-block; padding:5px 8px; border-radius:8px; background:var(--action); color:var(--on-action); font-size:.79rem; }
.review { display: flex; flex-wrap: wrap; justify-content: space-between; gap: 6px 14px; padding: 16px 0 23px; color: var(--dim); font:600 .78rem/1.5 var(--ma-font); }
@media (max-width: 820px) { .layout { width: calc(100% - 32px); } .split { gap: 22px; } .art, .art.hello { min-height: 380px; padding: 14px; } }
@media (max-width: 650px) { .layout { width: calc(100% - 20px); } .split { grid-template-columns: 1fr; min-height: auto; } .art, .art.hello { min-height:300px; } .art.appearance { min-height:240px; grid-row:1; } .art.hello { grid-row: 1; min-height: 190px; } .welcome-mark { width: 122px; } .art.hello::after { inset: 17% 26%; } .spark.one { right: 22%; } .spark.two { left: 24%; } h1 { max-width: none; } }
@media (prefers-reduced-motion: reduce) { *,*::before,*::after { animation:none!important; transition:none!important; } }
`,
    links: String.raw`<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Fredoka:wght@300..700&amp;family=Nunito:wght@400..800&amp;display=swap">`,
  },
};
