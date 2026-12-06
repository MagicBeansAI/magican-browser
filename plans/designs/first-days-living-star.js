// First days and the living star · motion v0.2 ("everything alive").
// Rules: motion-and-delight.html v0.2. Runtime: magic-motion.js, loaded in this page and in the preview frame.
(() => {
  "use strict";
  const $ = (selector, root = document) => root.querySelector(selector);
  const all = (selector, root = document) => Array.from(root.querySelectorAll(selector));
  const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
  // Authored, static markup only. Anything a person types is written afterwards with textContent or value.
  const setMarkup = (node, markup) => {
    const range = node.ownerDocument.createRange();
    range.selectNodeContents(node);
    node.replaceChildren(range.createContextualFragment(markup));
  };
  const preview = $("#preview");
  const M = window.MagicMotion;
  const level = () => (M ? M.level() : "full");
  const frameMotion = () => preview.contentWindow && preview.contentWindow.MagicMotion;
  const { prompts, services } = MagicanFirstDaysData;
  const groups = [
    ["Remember", ["reminder"]],
    ["Learn", ["learn"]],
    ["Find and plan", ["gift", "trip"]],
    ["Catch up and reach out", ["inbox", "whatsapp", "telegram"]]
  ];
  // Each ability's family glyph (motion vocabulary: morphing family glyphs).
  const FAMILY = { reminder: "do", learn: "deeper", gift: "what_if", trip: "make", inbox: "connect", whatsapp: "connect", telegram: "connect" };
  // What the star derives from each Drop (the piggy bank, lightly): visible, and each can be forgotten.
  const MEMORY = {
    reminder: ["Calls Mom in the evening", "one Drop"],
    learn: ["Likes short lessons with a worked example", "one lesson"],
    gift: ["Shopping for a colleague’s farewell, under ₹1,500", "one search"],
    trip: ["Plans short weekend trips", "one itinerary"],
    inbox: ["School pickup changes come from the school office", "one inbox check"],
    whatsapp: ["Riya’s replies matter to you", "one watch"],
    telegram: ["Coordinates the team on Telegram", "one message"]
  };
  // What connecting each account unlocks, value first, and exactly what it reads.
  const UNLOCKS = {
    google: { short: "Google", gives: "Vera checks your inbox for anything urgent and drafts replies that stop before sending.", reads: "Reads the mailbox you pick: subjects and summaries. Message bodies are not stored." },
    whatsapp: { short: "WhatsApp", gives: "Vera tells you the moment someone you choose replies.", reads: "Reads only the chats you pick. Nothing is sent without your yes." },
    telegram: { short: "Telegram", gives: "Vera drafts team messages for you to review before sending.", reads: "Reads the chats you pick. Sends only after you approve each message." }
  };
  const BASE_UNLOCKED = ["reminder", "learn", "gift", "trip"];
  const COOK = ["Understanding what you asked", "Weighing 8 ways to do it", "Keeping the best 3 · checking the details"];
  const DAYS = { "launch-two": { day: 2, streak: 2, week: [1, 1, 0, 0, 0, 0, 0] }, "launch-ten": { day: 6, streak: 4, week: [1, 1, 0, 1, 1, 1, 1] } };
  const chapterNames = {
    welcome: "End of onboarding", empty: "First Drops", reminder: "First Drop", yes: "Say yes",
    receipt: "Reminder set", google: "Google sign-in inside the Drop", signing: "Signing in",
    result: "Inbox result", abilities: "What I can do", connections: "Connections",
    "launch-two": "Launch 2", "launch-ten": "Launch 10"
  };
  const state = {
    mode: "lite", page: "welcome", chapter: "welcome", panel: null, drops: [],
    accounts: {}, approval: null, draft: "", echo: "", listening: false, quiet: false,
    previewFrame: null, replay: 0, idle: 0, cookTimers: [], forgotten: new Set(), offerDismissed: false,
    fresh: new Set(), shown: {}, seenUnlocked: new Set(BASE_UNLOCKED), sleeping: false
  };
  const status = (value) => { $("#journey-status").textContent = value; };
  const press = (action, label, { id = "", primary = false, pressed, title = "" } = {}) =>
    `<button type="button" class="paper-btn${primary ? " primary" : ""}" data-mm-ripple data-action="${action}"${id ? ` data-id="${id}"` : ""}${pressed === undefined ? "" : ` aria-pressed="${pressed}"`}${title ? ` title="${title}"` : ""}>${label}</button>`;

  /* ---------------------------------------------------------------- motion helpers */
  const EASE = {
    settle: "cubic-bezier(.22,1,.36,1)",
    pop: "cubic-bezier(.34,1.56,.64,1)",
    bouncy: "linear(0,.25 5%,.75 13%,1.08 22%,1.12 28%,1.02 40%,.98 50%,1.01 62%,1)",
    gentle: "linear(0,.12 8%,.45 20%,.8 34%,.97 48%,1.01 62%,1)"
  };
  // Playful springs on paper; premium surfaces and Calm settle; Still keeps a short crossfade and no travel.
  function play(element, frames, { duration = 560, delay = 0, ease = "settle", premium = false } = {}) {
    if (!element) return null;
    const l = level();
    if (l === "still") {
      const from = frames[0].opacity ?? 1;
      return from === 1 ? null : element.animate([{ opacity: from }, { opacity: 1 }], { duration: 120, fill: "backwards" });
    }
    const curve = premium || l === "calm" ? (ease === "pop" || ease === "bouncy" || ease === "gentle" ? "settle" : ease) : ease;
    return element.animate(frames, { duration, delay, easing: EASE[curve] || curve, fill: "backwards" });
  }
  const rise = (premium) => (premium ? 8 : level() === "full" ? 18 : 8);
  function assemble(nodes, { premium = false, step = 80, ease = "bouncy" } = {}) {
    nodes.forEach((node, i) => play(node, [{ opacity: 0, transform: `translateY(${rise(premium)}px) scale(${premium ? 1 : 0.97})` }, { opacity: 1, transform: "none" }],
      { duration: premium ? 350 : 620, delay: level() === "still" ? 0 : i * step, ease: premium ? "settle" : ease, premium }));
  }

  /* ---------------------------------------------------------------- the living star */
  // The star is a character on every Drops surface, so it is the live rig from magic-motion.js, running inside
  // the preview frame. Stars persist across renders: each render re-attaches the same rig to its new host.
  let stars = {};
  const runs = {};
  function mountStar(kind, doc, opts) {
    const host = $(`[data-star="${kind}"]`, doc);
    const IM = frameMotion();
    if (!host || !IM) return null;
    if (!stars[kind]) {
      stars[kind] = new IM.Star(host, opts);
      if (state.quiet || state.sleeping) stars[kind].play("sleepy");
    } else host.replaceChildren(stars[kind].svg);
    return stars[kind];
  }
  async function starScript(kind, ...steps) {
    const star = stars[kind];
    if (!star || !star.svg.isConnected) return;
    if (state.quiet) { if (star.state !== "sleepy") star.play("sleepy"); return; }
    const run = (runs[kind] = (runs[kind] || 0) + 1);
    for (const step of steps) {
      if (runs[kind] !== run) return;
      if (typeof step === "number") await sleep(step);
      else await star.play(step);
    }
  }
  function sleepStars() {
    state.sleeping = true;
    for (const star of Object.values(stars)) if (star.state !== "sleepy") star.play("sleepy");
  }
  function wakeStars() {
    if (state.quiet || !state.sleeping) return;
    state.sleeping = false;
    for (const kind of Object.keys(stars)) if (stars[kind].state === "sleepy") starScript(kind, "notice", "idle");
  }
  // Alive at rest, sleepy in Quiet or after a long pause. Any pointer or key wakes it with a notice.
  function armIdle() {
    clearTimeout(state.idle);
    if (state.quiet) { sleepStars(); return; }
    if (document.hidden) return;
    state.idle = setTimeout(sleepStars, 30000);
  }
  let lastNudge = 0;
  function nudge() {
    const now = performance.now();
    if (now - lastNudge < 800) return;
    lastNudge = now;
    wakeStars();
    armIdle();
  }

  // Flourishes are paper-only and Full-only (magic-motion enforces Full). Quiet keeps celebrations to a calm check.
  function burstAt(card, kind, size = 340) {
    const IM = frameMotion();
    if (!IM || !card || state.quiet) return;
    const scroller = card.closest(".drop-stage, .stage-inner") || card.parentElement;
    if (getComputedStyle(scroller).position === "static") scroller.style.position = "relative";
    const c = card.getBoundingClientRect();
    const s = scroller.getBoundingClientRect();
    IM.burst(scroller, c.left - s.left + c.width / 2, c.top - s.top + scroller.scrollTop + Math.min(90, c.height / 2), kind, size);
  }
  function trailTo(fromNode, toNode) {
    const IM = frameMotion();
    const doc = preview.contentDocument;
    const stage = doc && $("#stage", doc);
    if (!IM || !fromNode || !toNode || !stage || state.quiet) return;
    const s = stage.getBoundingClientRect();
    const a = fromNode.getBoundingClientRect();
    const b = toNode.getBoundingClientRect();
    IM.trail(stage, a.left - s.left + a.width / 2, a.top - s.top + 40, b.left - s.left + b.width / 2, b.top - s.top + b.height / 2, 16);
  }

  /* ---------------------------------------------------------------- derived state */
  function accountState(service) { return state.accounts[service] || "needs_sign_in"; }
  const isUnlocked = (id) => !prompts[id].service || accountState(prompts[id].service) === "connected";
  const kept = () => state.drops.filter(drop => drop.status === "done").length;
  const memories = () => state.drops
    .filter(drop => !drop.cooking && (drop.status === "done" || drop.status === "review") && !state.forgotten.has(drop.id))
    .map(drop => ({ id: drop.id, text: MEMORY[drop.id][0], basis: MEMORY[drop.id][1] }));
  const untried = (n) => Object.keys(prompts).filter(id => !state.drops.some(drop => drop.id === id) && isUnlocked(id)).slice(0, n);
  const offerVisible = () => !state.quiet && !state.offerDismissed && accountState("google") === "connected" &&
    accountState("whatsapp") !== "connected" && !state.drops.some(drop => drop.id === "whatsapp") && kept() > 0;

  const layoutCSS = `
    [hidden] { display: none !important; }
    body { padding: 8px; min-height: auto; }
    body::before { display: none; }
    #win { height: 694px; }
    #stage .stage-inner { position: absolute; inset: 0; overflow: auto; animation: none; }
    #stage { min-width: 0; position: relative; background: var(--mg-bg); color: var(--mg-ink); }
    #browser #stage { background: inherit; color: inherit; }
    #browser { --selected: color-mix(in srgb, var(--plum) 17%, var(--card)); }
    .first-days-work #stage { --paper-edge: color-mix(in srgb, var(--mg-ink) 15%, var(--mg-card)); --mg-ui-accent: #a72c46; --mg-ui-on: #fff; }
    .first-days-work:not(.lf) #stage { --mg-ui-accent: #ffa7ad; --mg-ui-on: #2a1420; }
    .first-days-work #stage .drop-name h3, .first-days-work #stage .surface-frame h4 { margin: 0; }
    .first-days-work .room .lab { white-space: normal; }
    #win.first-days-work .loom.open .rooms { grid-template-columns: repeat(3, minmax(0, 1fr)); }

    .empty-drops { margin-block: 16px 10px; display: grid; justify-items: start; }
    .empty-drops h4 { margin: 0; font: 550 24px/1.15 var(--mg-display); }
    .empty-drops p, .account-copy { margin: 0; color: var(--mg-ink-2); font: 13px/1.5 var(--mg-font); }
    .first-days-prompt-list { display: grid; gap: 5px; }
    .first-days-prompt { width: fit-content; text-align: left; }
    .story-mark { display: inline-block; flex: none; width: 96px; height: 96px; padding: 0; border: 0; background: none; cursor: pointer; }
    .story-mark .star-host, .star-host { display: block; width: 100%; height: 100%; }
    .star-host svg { overflow: visible; width: 100%; height: 100%; display: block; }
    .mm-tok svg { width: 62%; height: 62%; }
    .drop-name .story-mark { width: 40px; height: 40px; cursor: default; }
    .first-days-panel { display: grid; align-content: start; gap: 12px; }
    .first-days-panel .panel-head { margin-bottom: 0; }
    .first-days-panel h4 { margin: 0; font: 650 14px/1.35 var(--mg-font); }
    .first-days-panel .sheetlet { gap: 7px; padding: 12px; }
    .first-days-group { display: grid; gap: 7px; }
    .first-days-row { display: grid; gap: 4px; padding: 7px 0; border-top: 1px solid var(--paper-edge); font: 13px/1.35 var(--mg-font); }
    .first-days-row .pill { width: fit-content; }
    .first-days-row .pill[data-status="connected"] { color: var(--mg-ink); background: var(--mg-surface); }
    .first-days-row .paper-btn { justify-self: start; }
    .first-days-draft { display: grid; gap: 4px; font: 13px/1.5 var(--mg-font); }
    .first-days-draft textarea { min-height: 60px; color: var(--mg-ink); background: var(--mg-card); border: 1px solid var(--paper-edge); padding: 8px; resize: vertical; }
    .doors.first-days-sheet { width: min(300px, 40vw); overflow: auto; }
    .first-days-sheet .door-list { margin-block: 10px; }
    .first-days-sheet .first-days-panel > .panel-head h3 { margin: 6px 0; }
    .first-days-work .first-days-room { padding: 16px 24px; }
    .first-days-room .first-days-panel { max-width: 694px; margin-inline: auto; }
    .first-days-qr { width: 84px; height: 84px; background: var(--mg-card); border-radius: 8px; }

    /* ---- motion v0.2: press feedback on paper (acknowledge within 100 ms) */
    .paper-btn, .scope-row, .motion-choice button, .learned-chip { transition: transform 110ms cubic-bezier(.22,1,.36,1), background-color 180ms cubic-bezier(.22,1,.36,1); }
    .paper-btn:active, .learned-chip:active, .motion-choice button:active { transform: scale(.96); }

    /* ---- momentum: streak, kept and learned roll as the day adds up */
    .drop-meta { row-gap: 6px; }
    .momentum { display: flex; flex-wrap: wrap; align-items: center; gap: 6px 12px; font: 600 11.5px/1.2 var(--mg-font); color: var(--mg-ink-2); }
    .momentum b { color: var(--mg-ink); font-variant-numeric: tabular-nums; display: inline-block; }
    .momentum .week { display: inline-flex; gap: 3px; margin-right: 5px; vertical-align: middle; }
    .momentum .week i { width: 6px; height: 6px; border-radius: 50%; background: color-mix(in srgb, var(--mg-ink-2) 25%, transparent); }
    .momentum .week i[data-on="1"] { background: var(--mg-coral); }
    .learned-chip { border: 1px solid var(--paper-edge); background: var(--mg-card); color: var(--mg-ink-2); border-radius: 999px; padding: 3px 9px; font: inherit; cursor: pointer; }
    .odo-plus { position: absolute; font: 700 11px/1 var(--mg-font); color: var(--mg-coral); pointer-events: none; }

    /* ---- latency choreography: a Drop cooks in front of you, ideas judged down 8 → 3 */
    .surface-frame.cooking .surface-middle { position: relative; min-height: 96px; place-items: center; }
    .cook-now { color: var(--mg-ink); font-weight: 650; }
    .ideas { display: flex; gap: 9px; align-items: center; justify-content: center; }
    .ideas i { width: 12px; height: 12px; border-radius: 50%; background: var(--c, var(--mg-plum)); opacity: .9;
      transition: transform 420ms cubic-bezier(.34,1.56,.64,1), opacity 320ms cubic-bezier(.22,1,.36,1); animation: idea-bob 1.4s ease-in-out infinite alternate; }
    .ideas i:nth-child(3n+1) { --c: #ffb703; } .ideas i:nth-child(3n+2) { --c: #3fa9f5; } .ideas i:nth-child(3n) { --c: #8b6cf0; }
    .ideas i:nth-child(2) { animation-delay: -.2s; } .ideas i:nth-child(3) { animation-delay: -.4s; } .ideas i:nth-child(4) { animation-delay: -.6s; }
    .ideas i:nth-child(5) { animation-delay: -.8s; } .ideas i:nth-child(6) { animation-delay: -1s; } .ideas i:nth-child(7) { animation-delay: -1.2s; }
    @keyframes idea-bob { to { transform: translateY(-6px); } }
    .ideas[data-stage="2"] i:is(:nth-child(1), :nth-child(3), :nth-child(4), :nth-child(6), :nth-child(8)) { opacity: 0; transform: scale(.2); animation: none; }
    .ideas[data-stage="2"] i { transform: scale(1.35); }
    .ideas[data-stage="0"] i { opacity: 0; transform: scale(.3); animation: none; }

    /* ---- earned unlocks */
    .unlock-count { margin: 2px 0 0; color: var(--mg-ink-2); font: 600 12px/1.3 var(--mg-font); }
    .unlock-count b { color: var(--mg-ink); }
    .unlock-bar { height: 6px; border-radius: 6px; overflow: hidden; background: color-mix(in srgb, var(--mg-plum) 14%, transparent); }
    .unlock-bar i { display: block; height: 100%; border-radius: inherit; transform-origin: left center; background: linear-gradient(90deg, var(--mg-plum), var(--mg-coral));
      transition: transform 1100ms linear(0,.25 5%,.75 13%,1.08 22%,1.12 28%,1.02 40%,.98 50%,1.01 62%,1); }
    .first-days-row.ability { grid-template-columns: 30px minmax(0, 1fr) auto; column-gap: 10px; row-gap: 3px; align-items: center; }
    .first-days-row.ability > .tok-host { grid-column: 1; grid-row: 1 / span 2; }
    .first-days-row.ability > :is(b, .pill) { grid-column: 2; }
    .first-days-row.ability > .paper-btn { grid-column: 3; grid-row: 1 / span 2; justify-self: end; }
    .first-days-sheet .first-days-row.ability { grid-template-columns: 30px minmax(0, 1fr); }
    .first-days-sheet .first-days-row.ability > .paper-btn { grid-column: 2; grid-row: auto; justify-self: start; }
    .tok-host { display: inline-grid; place-items: center; width: 30px; height: 30px; }
    .lock-glyph { width: 30px; height: 30px; border-radius: 11px; display: grid; place-items: center; background: var(--mg-surface); color: var(--mg-ink-2); }
    .first-days-row.ability[data-state="tried"] .pill { background: color-mix(in srgb, var(--mg-teal) 22%, var(--mg-card)); color: var(--mg-ink); }
    .first-days-row.ability[data-state="locked"] b { color: var(--mg-ink-2); }
    .unlock-strip { display: flex; gap: 9px; align-items: center; padding: 9px 11px; border-radius: 12px; background: var(--mg-surface); border: 1px solid var(--paper-edge); font: 13px/1.4 var(--mg-font); color: var(--mg-ink); }
    .calm-check { width: 22px; height: 22px; flex: none; color: var(--mg-teal); }
    .status .calm-check { display: inline-block; width: 16px; height: 16px; margin-right: 5px; vertical-align: -3px; }
    .calm-check path { stroke-dasharray: 24; stroke-dashoffset: 0; }
    .calm-check.draw path { animation: check-draw 350ms cubic-bezier(.22,1,.36,1) both; }
    @keyframes check-draw { from { stroke-dashoffset: 24; } }
    .unlock-offer .surface-frame { background: linear-gradient(160deg, color-mix(in srgb, #ff6b6b 9%, var(--mg-card)), var(--mg-card) 60%); }
    .unlock-offer .byline .tok-host { width: 26px; height: 26px; }
    .unlock-offer .reads { font-size: 12px; }

    /* ---- what the star has learned */
    .learned { display: grid; gap: 8px; padding: 12px; border-radius: 14px; background: var(--mg-surface); border: 1px solid var(--paper-edge); }
    .learned ul { list-style: none; margin: 0; padding: 0; display: grid; gap: 6px; }
    .learned li { display: flex; gap: 8px; align-items: center; justify-content: space-between; padding: 7px 9px; border-radius: 10px; background: var(--mg-card); }
    .learned li small { display: block; color: var(--mg-ink-2); font-size: 11.5px; }
    .learned p { margin: 0; color: var(--mg-ink-2); font: 12px/1.45 var(--mg-font); }

    /* ---- never a dead end */
    .next-steps { display: flex; flex-wrap: wrap; gap: 6px; align-items: center; margin-top: 8px; font: 600 11.5px/1.2 var(--mg-font); color: var(--mg-ink-2); }
    .welcome-back { display: grid; gap: 8px; }
    .welcome-back h4 { margin: 0; font: 550 22px/1.15 var(--mg-display); }

    /* ---- premium: approvals, sign-in and disconnect settle; tactile press, no bounce, no confetti */
    .auth .paper-btn.primary, .pending-sheet .paper-btn.primary { box-shadow: 0 1px 0 color-mix(in srgb, var(--mg-ink) 20%, transparent), inset 0 1px 0 rgb(255 255 255 / 25%); }
    .auth .paper-btn.primary:active, .pending-sheet .paper-btn.primary:active { transform: translateY(1px); box-shadow: inset 0 1px 2px rgb(0 0 0 / 22%); }

    /* ---- the Motion setting (Settings, This Mac) */
    .motion-setting { display: grid; gap: 8px; margin-top: 14px; }
    .motion-setting h3 { margin: 0; font-size: 13px; }
    .motion-choice { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 6px; }
    .motion-choice button { display: grid; gap: 2px; text-align: left; padding: 8px 10px; border-radius: 12px; border: 1px solid var(--line); background: var(--card); color: var(--ink); font: inherit; cursor: pointer; }
    .motion-choice button span { color: var(--soft); font-size: 11.5px; line-height: 1.3; }
    .motion-choice button[aria-checked="true"] { border-color: var(--ink); box-shadow: inset 0 0 0 1px var(--ink); }
    .motion-note { margin: 0; color: var(--soft); font-size: 11.5px; }
    .welcome-star { width: 72px; height: 72px; margin-bottom: 4px; }

    html[data-motion="still"] .ideas i { animation: none; }
    @media (max-width: 680px) {
      #win .body { position: relative; }
      #win .body .doors.first-days-sheet:not([hidden]) {
        position: absolute;
        grid-area: auto;
        inset: 0 0 0 auto;
        width: min(320px, 90%);
        max-width: none;
      }
      #win.first-days-work .loom.open { width: 142px; }
      #win.first-days-work .loom.open .rooms { grid-template-columns: 1fr; }
      .omni-chip.echo { display: none; }
      .first-days-work .first-days-room { padding: 10px; }
      .motion-choice { grid-template-columns: 1fr; }
      .story-mark { width: 80px; height: 80px; }
    }
  `;

  function resize() {
    const frame = preview.contentDocument && $("#win, #browser", preview.contentDocument);
    if (frame) preview.style.height = `${Math.max(660, Math.ceil(frame.getBoundingClientRect().height + 16))}px`;
  }

  function setupFrame(key) {
    const source = MagicanFirstDaysFrames[key];
    const lite = MagicanFirstDaysFrames.lite;
    const shell = document.createElement(key === "welcome" ? "main" : "div");
    shell.id = key === "welcome" ? "browser" : "win";
    shell.className = key === "welcome" ? "browser" : "win";
    if (key === "welcome") {
      shell.dataset.shellProfile = "setup";
      setMarkup(shell, MagicanShellFrame.setupWindow());
    } else MagicanShellFrame.mountDesktop(shell, key === "lite" ? "lite" : "study4");
    let extraStyles = "";
    if (key === "welcome") {
      $("#welcome-window", shell).hidden = true;
      $("#browser-chrome", shell).hidden = false;
      $("#browser-chrome", shell).removeAttribute("aria-hidden");
      $("#tab-name", shell).textContent = "Magican Settings";
      $("#flow-footer", shell).hidden = true;
    } else if (key === "work") {
      // Keep Study 4's chrome. Use Drop-Lite's actual stage and composer styles in their own scopes.
      shell.classList.add("first-days-work", "shell-study4");
      const stageStart = lite.styles.indexOf(".stage-inner { scrollbar-width");
      const composeStart = lite.styles.indexOf(".url { display: flex; align-items");
      const composeEnd = lite.styles.indexOf(".orb-mark {", composeStart);
      extraStyles = `@scope (#stage) { ${lite.styles.slice(stageStart)} }
        @scope (#omni) { ${lite.styles.slice(composeStart, composeEnd)} }`;
      const liteShell = document.createElement("div");
      MagicanShellFrame.mountDesktop(liteShell, "lite");
      $("#omni", shell).replaceWith($("#omni", liteShell));
    }
    state.previewFrame = key;
    stars = {};
    preview.onload = () => {
      const doc = preview.contentDocument;
      const props = $("#win").style;
      try { preview.contentWindow.postMessage({ magicanMotion: level() }, "*"); } catch (_) { /* ignore */ }
      if (key === "welcome") {
        const frame = $("#browser", doc);
        for (const [name, sourceName] of Object.entries({
          "--paper": "--mg-bg", "--card": "--mg-card", "--ink": "--mg-ink",
          "--line": "--mg-line", "--soft": "--mg-ink-2", "--dim": "--mg-ink-2"
        })) frame.style.setProperty(name, props.getPropertyValue(sourceName));
      } else {
        const frame = $("#win", doc);
        frame.style.cssText = props.cssText;
        frame.classList.toggle("lf", document.documentElement.dataset.ui === "light");
        frame.classList.add("v-omni");
        const tabMark = key === "lite" ? '<span class="orb-mark" aria-hidden="true"></span>' :
          '<span class="mglogo" aria-hidden="true">M</span>';
        setMarkup($("#tabs", doc), key === "work" ?
          MagicanStudy4.tab({ t: "New tab", mg: true, d: "app", action: "drops" }, true) :
          `<button type="button" class="tab active" data-action="drops">${tabMark}<span class="t">New tab</span></button>`);
        // First-day Drops use Doors and the omnibar; this story has no bound Thread or active run.
        for (const selector of ["#wheelbar", "#capbar", "#tapebar", "#thread", "#doors"]) {
          const node = $(selector, doc);
          if (node) node.hidden = true;
        }
        $(".circle", doc).hidden = false;
        for (const node of all(".navbtn, #faces, #threadBtn", doc)) node.disabled = true;
        $(".topbar .newtab", doc).dataset.action = "drops";
        for (const node of all("[data-verb]", doc)) {
          node.dataset.action = "verb";
          node.dataset.id = node.dataset.verb;
        }
        $("#mic", doc).dataset.action = "mic";
        $("#orbButton, #doorsButton", doc).setAttribute("data-action", "workspace");
      }
      doc.addEventListener("click", onClick);
      doc.addEventListener("submit", onSubmit);
      doc.addEventListener("input", onInput);
      doc.addEventListener("input", MagicanStudy4.filterConversations);
      doc.addEventListener("keydown", onKey);
      doc.addEventListener("keydown", nudge);
      doc.addEventListener("pointermove", nudge, { passive: true });
      doc.addEventListener("visibilitychange", armIdle);
      preview.hidden = false;
      render();
    };
    const appearance = document.documentElement.dataset.ui;
    preview.srcdoc = `<!doctype html><html lang="en" data-ui="${appearance}"${key === "welcome" ? ` data-theme="${appearance}"` : ""}>
      <head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
      <title>${key === "welcome" ? "End of onboarding" : `${state.mode} · Drops`}</title>
      ${source.links}<link rel="stylesheet" href="shell-frame.css"><style>${source.styles}</style><link rel="stylesheet" href="shell-study4.css"><style>${extraStyles}${layoutCSS}</style>
      <script src="https://cdnjs.cloudflare.com/ajax/libs/lottie-web/5.12.2/lottie.min.js"><\/script><script src="magic-motion.js"><\/script>
      </head><body>${shell.outerHTML}</body></html>`;
  }

  // onboarding.html finish(): split, scope, facts and art-card. This Mac carries the Motion setting.
  function welcomeBody() {
    const paths = [
      ["This Mac", "Downloads, appearance, motion and permissions"],
      ["Workspace", "AI, connected tools, keys and credits"],
      ["Server", "What’s running and how to manage it"]
    ];
    const motionName = { full: "Full", calm: "Calm", still: "Still" }[level()];
    const details = {
      "This Mac": ["Change how Magican looks and moves, what it downloads and what it can access.", "Browser mode", state.mode === "lite" ? "Lite" : "Work", "Motion", motionName],
      Workspace: ["See which AI and tools you use and what you’ve spent.", "AI in use", "Magican credits", "Connected tools", "None enabled"],
      Server: ["Check what’s running, manage downloads and see logs with private details hidden.", "Magician", "Running", "Private memory", "Ready"]
    };
    const location = state.setupSection || "This Mac";
    const [copy, first, firstValue, second, secondValue] = details[location];
    const glyph = {
      "This Mac": '<rect x="4" y="4" width="16" height="12" rx="2"/><path d="M2 20h20m-13-3 1 3h4l1-3"/>',
      Workspace: '<path fill="currentColor" stroke="none" d="M12 1c1.2 6.4 4.6 9.8 11 11-6.4 1.2-9.8 4.6-11 11C10.8 16.6 7.4 13.2 1 12 7.4 10.8 10.8 7.4 12 1Z"/>',
      Server: '<path d="M4 6h16M4 12h16M4 18h16M8 4v4m8 2v4m-4 2v4"/>'
    }[location];
    const choices = [["full", "Full", "Everything alive"], ["calm", "Calm", "Gentle: springs settle, no flourishes"], ["still", "Still", "No movement; expressions and colour stay"]];
    const motionSetting = location !== "This Mac" ? "" : `<section class="motion-setting" aria-labelledby="motion-heading">
      <h3 id="motion-heading">Motion</h3>
      <div class="motion-choice" role="radiogroup" aria-labelledby="motion-heading">${choices.map(([id, name, detail]) =>
        `<button type="button" role="radio" aria-checked="${level() === id}" data-action="motion" data-id="${id}"><b>${name}</b><span>${detail}</span></button>`).join("")}</div>
      <p class="motion-note">Battery saver switches to Calm. The system Reduce Motion setting starts in Still.</p></section>`;
    return `<article class="split"><div class="flow"><span class="welcome-star star-host" data-star="welcome" data-fresh="welcome" role="img" aria-label="The Magican star waves"></span>
      <p class="overline">You’re set</p><h2 id="scene-title" tabindex="-1">Ready for what’s next.</h2>
      <p class="intro">Your new tab is ready. You can change your setup in Settings.</p>
      <div class="scope" role="group" aria-label="Settings sections">${paths.map(([name, detail]) =>
        `<button type="button" class="scope-row pill" data-action="setup-section" data-id="${name}" aria-pressed="${location === name}"><b>${name}</b><span>${detail}</span></button>`).join("")}</div>
      ${motionSetting}
      <div class="actions"><button type="button" class="btn" data-action="open-drops"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.65" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M5 12h14m-6-6 6 6-6 6"/></svg>Open a new tab</button></div></div>
      <div class="art mint"><span class="pointer-glow" aria-hidden="true"></span><div class="art-card">
      <svg class="motion-icon mint" viewBox="0 0 32 32" aria-hidden="true" fill="none" stroke="currentColor" stroke-width="1.65" stroke-linecap="round" stroke-linejoin="round">
        <g class="trails"><path d="M26 4v4m-2-2h4"/><circle cx="4.5" cy="24.5" r="1" fill="currentColor" stroke="none"/></g>
        <g class="ink"><svg x="6" y="6" width="20" height="20" viewBox="0 0 24 24">${glyph}</svg></g></svg><h3>${location === "Server" ? "Setup &amp; services" : location}</h3>
      <p>${copy}</p><dl class="facts"><div><dt>${first}</dt><dd>${firstValue}</dd></div><div><dt>${second}</dt><dd>${secondValue}</dd></div></dl></div></div></article>`;
  }

  // drop-lite.html dropToolbar(), dropFeed(), fixedFrame(), byline(), and approvalPane().
  function momentum() {
    const days = DAYS[state.chapter] || { day: 1, streak: 1, week: [1, 0, 0, 0, 0, 0, 0] };
    return `<div class="momentum" aria-label="Your first days">
      <span class="streak"><span class="week" aria-hidden="true">${days.week.map(on => `<i data-on="${on}"></i>`).join("")}</span>Day <b>${days.day}</b> · ${days.streak}-day streak</span>
      <span><b class="odo" data-odo="kept">${kept()}</b> kept</span>
      <button type="button" class="learned-chip" data-action="abilities" data-id="learned"><b class="odo" data-odo="learned">${memories().length}</b> learned</button></div>`;
  }

  function dropToolbar() {
    const waiting = state.drops.filter(drop => ["review", "needs_sign_in", "authenticating"].includes(drop.status)).length;
    const active = state.drops[0];
    const listen = active ? `${prompts[active.id].title}. ${prompts[active.id].summary}` : "You have no Drops yet. Say what you need.";
    return `<div class="drop-toolbar live-drops"><header class="drop-head">
      <div class="drop-head-row"><div class="drop-name">
        ${active ? `<span class="story-mark" aria-hidden="true"><span class="star-host" data-star="header"></span></span>` : ""}
        <h3>Drops</h3><span class="drop-count"><i></i>${waiting ? `${waiting} new` : active ? "All caught up" : "No Drops yet"}</span></div>
        <div class="drop-controls">${press("listen", state.listening ? "◖ Stop Listen" : "◖ Listen", { pressed: state.listening })}
          ${press("quiet", "Quiet", { pressed: state.quiet, title: "The star rests and unlock offers wait" })}
          ${press("abilities", "What I can do")}</div></div>
        <div class="drop-meta">${state.listening ?
          `<span class="drop-live" role="status">${listen}</span>` :
          `<span class="drop-keys"><kbd>J</kbd><kbd>K</kbd> move <kbd>Y</kbd> yes <kbd>N</kbd> later</span>`}${active ? momentum() : ""}</div>
    </header></div>`;
  }

  function emptyFeed() {
    return `<section class="drop-unit sheetlet empty-drops" aria-label="Start a Drop" data-fresh="empty">
      <button type="button" class="story-mark" data-action="star" aria-label="Say hello to the star"><span class="star-host" data-star="hero"></span></button>
      <h4>Say what you need.</h4><p>Say one of these or type it in the omnibar. Each one you try unlocks a little more.</p>
      <div class="first-days-prompt-list">${Object.entries(prompts).map(([id, prompt]) =>
        `<button type="button" class="paper-btn first-days-prompt" data-mm-ripple data-action="say" data-id="${id}">${prompt.say}</button>`).join("")}</div></section>`;
  }

  function welcomeBack() {
    if (!state.chapter.startsWith("launch-") || !DAYS[state.chapter]) return "";
    const days = DAYS[state.chapter];
    const next = untried(2);
    return `<section class="drop-unit sheetlet welcome-back" data-fresh="launch" aria-label="Welcome back">
      <p class="eyebrow">Day ${days.day} · ${days.streak}-day streak${state.chapter === "launch-ten" ? " · Thursday off, streak kept" : ""}</p>
      <h4>${state.chapter === "launch-ten" ? "Good to see you again." : "Welcome back."}</h4>
      <p>${kept()} Drops kept so far, and the star has learned ${memories().length} things you can review or forget.</p>
      ${next.length ? `<div class="next-steps"><span>Try next</span>${next.map(id => press("say", prompts[id].say, { id })).join("")}</div>` : ""}</section>`;
  }

  function unlockOffer() {
    const unlock = UNLOCKS.whatsapp;
    return `<div class="drop-unit unlock-offer" data-fresh="offer"><article class="surface-frame"><header>
      <p class="byline"><span class="tok-host" data-token="connect"></span><b>Unlock</b><span>From your Drops · Connect</span></p>
      <h4>Know the moment Riya replies</h4><p>Connect WhatsApp and ${unlock.gives.charAt(0).toLowerCase() + unlock.gives.slice(1)}</p></header>
      <div class="surface-middle"><p class="reads">${unlock.reads}</p></div>
      <div class="decision"><div class="actions">${press("unlock-connect", "Connect WhatsApp", { id: "whatsapp", primary: true })}${press("unlock-later", "Not now")}</div></div></article></div>`;
  }

  function dropFeed() {
    const units = state.drops.map((drop, index) =>
      `<div class="drop-unit${drop.id === "inbox" ? " inbox-drop" : ""}" data-drop="${index}" data-drop-id="${drop.id}">${fixedFrame(drop, index)}${approvalPane(drop)}</div>`);
    if (units.length && offerVisible()) units.splice(1, 0, unlockOffer());
    return `${dropToolbar()}<div class="stage-inner drop-stage" tabindex="0" role="region" aria-label="Live Drops feed">
      <div class="live-drops"><div class="drop-column"><div class="drop-stack" aria-label="Drops">
      ${state.drops.length ? welcomeBack() + units.join("") : emptyFeed()}
      </div></div></div></div>`;
  }

  function pendingConnection(drop) {
    const key = prompts[drop.id].service;
    const service = services[key];
    const signing = drop.status === "authenticating";
    return `<div class="sheetlet pending-sheet"><p class="eyebrow">${signing ? "Signing in…" : "Needs sign-in"}</p>
      <h4>${service.name[0].toUpperCase() + service.name.slice(1)}</h4>
      <p>${signing ? service.signIn : service.grant}</p>
      ${signing ? "" : `<p><b>Unlocks:</b> ${UNLOCKS[key].gives}</p>`}
      ${signing && key !== "google" ? qrExample() : ""}
      <details><summary>How to disconnect</summary><p>${service.revoke}</p></details></div>`;
  }

  function qrExample() {
    return '<svg class="first-days-qr" viewBox="0 0 42 42" role="img" aria-label="Illustrative QR placeholder"><rect x="5" y="5" width="10" height="10" fill="none" stroke="currentColor" stroke-width="3"/><rect x="27" y="5" width="10" height="10" fill="none" stroke="currentColor" stroke-width="3"/><rect x="5" y="27" width="10" height="10" fill="none" stroke="currentColor" stroke-width="3"/><path d="M21 5v5m0 5v6h6m-6 6v10h6v-6h10v6m-6-16h6" fill="none" stroke="currentColor" stroke-width="3"/></svg>';
  }
  const check = (draw) => `<svg class="calm-check${draw ? " draw" : ""}" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M5 12.5l4.2 4.2L19 7"/></svg>`;

  function resultBody(drop) {
    const [label, title, detail] = prompts[drop.id].result;
    const service = prompts[drop.id].service;
    const unlocked = drop.unlocked && service ? `<div class="unlock-strip" data-unlock="${service}">${check(false)}<span><b>${services[service].name[0].toUpperCase() + services[service].name.slice(1)} connected.</b> Unlocked: ${UNLOCKS[service].gives}</span></div>` : "";
    if (drop.id === "inbox") {
      // drop-lite.html inboxPreview(): the original message paper inside the Drop.
      return `${unlocked}<div class="drop-art inbox-art"><div class="inbox-paper"><span class="inbox-icon" aria-hidden="true">✉</span>
        <div><b>${title}</b><small>${label}</small></div><strong>1</strong></div></div>
        <p class="inbox-recommendation">${detail}</p>`;
    }
    if (drop.id === "gift") {
      const products = [
        ["tea", "Jasmine tea tin", "₹890"],
        ["mug", "Studio mug", "₹1,180"],
        ["notes", "Pocket notebook set", "₹740"]
      ];
      return `<div class="products" aria-label="Gift shortlist">${products.map(([art, name, price]) =>
        `<div class="product"><span class="product-art ${art}" aria-hidden="true"></span><b>${name}</b><span>${price}</span></div>`).join("")}</div>`;
    }
    if (drop.id === "telegram" && drop.status === "review") {
      return `${unlocked}<div class="sheetlet"><p class="eyebrow">${label}</p><label class="first-days-draft">Message to Team
        <textarea maxlength="300" data-message="${drop.id}" placeholder="Write a message…"></textarea></label><p>${detail}</p></div>`;
    }
    return `${unlocked}<div class="sheetlet"><p class="eyebrow">${label}</p><h4>${title}</h4><p>${detail}</p>
      ${drop.id === "telegram" && drop.message ? `<p data-message-text="${drop.id}"></p>` : ""}</div>`;
  }

  const byline = (agent, detail) => `<p class="byline"><span class="avatar"
    style="--avatar:${agent === "Vera" ? "#287260" : agent === "Sleuth" ? "#55418b" : "#a64057"}"
    aria-hidden="true">${agent[0]}</span><b>${agent}</b><span>${detail}</span></p>`;

  function cookingFrame(drop) {
    const item = prompts[drop.id];
    return `<article class="surface-frame cooking" data-work="${drop.id}"><header>${byline(item.who, "On it")}
      <h4>${item.say}</h4><p class="cook-now" data-cook="${drop.id}" aria-live="polite">${COOK[drop.cookStage || 0]}</p></header>
      <div class="surface-middle"><div class="ideas" data-ideas="${drop.id}" data-stage="${drop.cookStage || 0}" aria-hidden="true">${"<i></i>".repeat(8)}</div></div></article>`;
  }

  function fixedFrame(drop, index) {
    if (drop.cooking) return cookingFrame(drop);
    const item = prompts[drop.id];
    const service = services[item.service];
    const pending = drop.status === "needs_sign_in" || drop.status === "authenticating";
    const skipped = drop.status === "skipped";
    const title = pending || skipped ? item.say : item.title;
    const detail = pending ? service.why : skipped ? "Saved for later." : item.summary;
    const id = drop.id;
    let actions = "";
    if (drop.status === "needs_sign_in") {
      actions = press("connect", service.how, { id, primary: true }) + press("skip", "Skip for now", { id }) + press("connections", "Connections");
    } else if (drop.status === "authenticating") {
      actions = press("authorize", "Complete sign-in in preview", { id, primary: true }) + press("skip", "Skip for now", { id }) + press("connections", "Connections");
    } else if (skipped) {
      actions = press("resume", "Resume Drop", { id, primary: true });
    } else if (drop.status === "review" && item.yes) {
      actions = press("yes", id === "telegram" ? "Review and send" : item.yes, { id, primary: true }) +
        press("skip", "Not this", { id }) +
        `<button type="button" class="paper-btn" data-action="hold" data-hold="answer" data-id="${id}" aria-label="Simulate holding to answer">Hold to answer</button>`;
    }
    const note = drop.status === "done" ? item.receipt : drop.note;
    const reading = drop.voiceOpen && drop.status === "review" ? `<div class="drop-controls" aria-label="Try a spoken reply">
      <span class="drop-live" role="status">Say “yes” to review this decision.</span>
      ${press("yes", "Say yes", { id })}${press("skip", "Not this", { id })}
      ${press("cancel-voice", "Cancel", { id })}</div>` : "";
    const bylineDetail = pending ? "Waiting on you" : skipped ? "Later" :
      item.service && accountState(item.service) === "connected" ? "Reviewed · Connected" :
      state.mode === "lite" ? "Reviewed" : "Reviewed · Workspace";
    // Never a dead end: the newest finished Drop offers what to try next.
    const next = drop.status === "done" && index === 0 ? untried(2) : [];
    const nextRow = next.length ? `<div class="next-steps"><span>Try next</span>${next.map(n => press("say", prompts[n].say, { id: n })).join("")}</div>` : "";
    const statusLine = note ? `<p class="status" role="status">${drop.status === "done" && item.receipt ? check(false) : ""}${note}</p>` : "";
    return `<article class="surface-frame" data-work="${id}"><header>
      ${byline(item.who, bylineDetail)}
      <h4>${title}</h4><p>${detail}</p></header>
      <div class="surface-middle">${pending ? pendingConnection(drop) : skipped ? "" : resultBody(drop)}</div>
      ${actions || note || nextRow ? `<div class="decision">${actions ? `<div class="actions">${actions}</div>` : ""}${reading}${statusLine}${nextRow}</div>` : ""}
    </article>`;
  }

  function approvalPane(drop) {
    if (state.approval !== drop.id) return "";
    const item = prompts[drop.id];
    return `<aside class="auth" aria-label="Review this decision" data-fresh="approval"><b>Review this decision</b>
      <p>${item.confirm}${drop.id === "telegram" ? `<span data-message-quote="${drop.id}"></span>` : ""}.</p>
      ${press("confirm", drop.id === "telegram" ? item.yes : "Confirm", { id: drop.id, primary: true })}
      ${press("cancel-confirm", "Cancel")}</aside>`;
  }

  // Native presentations of the Skills catalog and the ServiceAccountsPanel status list, as earned unlocks.
  const lockGlyph = '<span class="lock-glyph" aria-hidden="true"><svg viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round"><rect x="5" y="11" width="14" height="9" rx="2"/><path d="M8 11V8a4 4 0 0 1 8 0v3"/></svg></span>';
  function abilitiesBody() {
    const ids = groups.flatMap(([, list]) => list);
    const unlocked = ids.filter(isUnlocked);
    const shownBefore = ids.filter(id => state.seenUnlocked.has(id)).length || unlocked.length;
    const mems = memories();
    return `<section class="first-days-panel" aria-label="What I can do" data-fresh="panel">
      <header class="panel-head"><div><h3>What I can do</h3><p class="unlock-count"><b>${unlocked.length}</b> of ${ids.length} unlocked · each connection adds more</p></div>${press("connections", "Connections")}</header>
      <div class="unlock-bar" aria-hidden="true"><i style="transform: scaleX(${(shownBefore / ids.length).toFixed(3)})" data-to="${(unlocked.length / ids.length).toFixed(3)}"></i></div>
      ${groups.map(([label, list]) => `<section class="first-days-group"><h4>${label}</h4>
        ${list.map(id => {
          const { say, service } = prompts[id];
          const tried = state.drops.some(drop => drop.id === id && (drop.status === "done" || drop.status === "review"));
          const open = isUnlocked(id);
          const rowState = tried ? "tried" : open ? "ready" : "locked";
          const label2 = tried ? "Tried" : open ? "Ready" : `Locked · needs ${services[service].name}`;
          const fresh = open && !state.seenUnlocked.has(id) ? " data-fresh=\"unlocked-row\"" : "";
          return `<div class="first-days-row ability" data-ability="${id}" data-state="${rowState}"${fresh}>
            ${open ? `<span class="tok-host" data-token="${FAMILY[id]}"></span>` : `<span class="tok-host">${lockGlyph}</span>`}
            <b>${say}</b><span class="pill">${label2}</span>
            ${open ? press("say", tried ? "Try it again" : "Try this Drop", { id }) : press("connection-drop", `Connect ${UNLOCKS[service].short} to unlock`, { id: service })}</div>`;
        }).join("")}</section>`).join("")}
      <section class="learned" id="learned" aria-label="What the star has learned"><h4>What the star has learned</h4>
        ${mems.length ? `<ul>${mems.map(m => `<li data-memory="${m.id}"><div><b>${m.text}</b><small>From ${m.basis}: “${prompts[m.id].say}”</small></div>${press("forget", "Forget", { id: m.id })}</li>`).join("")}</ul>`
          : "<p>Nothing yet. Each Drop you keep teaches the star one thing, and you can forget any of it here.</p>"}
        <p>Kept in Magician’s memory on this device. Forget removes it from every Magican surface.</p></section></section>`;
  }

  function connectionsBody() {
    const statusLabels = { connected: "Connected", needs_sign_in: "Needs sign-in", authenticating: "Signing in…" };
    return `<section class="first-days-panel" aria-label="Connections" data-fresh="panel">
      <header class="panel-head"><div><h3>Connections</h3><p>Accounts available to Drops in this workspace. Each one unlocks new kinds of Drops.</p></div></header>
      <div class="first-days-group">${Object.entries(services).map(([id, service]) => {
        const account = accountState(id);
        const connected = account === "connected";
        const expanded = state.disconnect === id;
        const learned = memories().filter(m => prompts[m.id].service === id).length;
        return `<div class="first-days-row connection" data-connection="${id}"><b>${id === "google" ? service.name : service.name.replace("personal ", "") + " · Personal"}</b>
          <span class="pill" data-status="${account}">${statusLabels[account]}</span>
          <p class="account-copy">${connected ? "Unlocked" : "Connect to unlock"}: ${UNLOCKS[id].gives}${connected && learned ? ` The star learned ${learned} thing${learned === 1 ? "" : "s"} from it.` : ""}</p>
          <p class="account-copy">${UNLOCKS[id].reads}</p>
          ${expanded ? `<p class="account-copy">${service.revoke}</p><div class="actions">
            ${press("disconnect", "Disconnect in preview", { id, primary: true })}${press("cancel-disconnect", "Keep connection")}</div>` :
            connected ? press("review-disconnect", "Disconnect", { id }) :
            press("connection-drop", account === "authenticating" ? "Continue sign-in" : "Review access", { id })}
        </div>`;
      }).join("")}</div>${press("close-panel", "Back to Drops")}</section>`;
  }

  function renderPanel(doc, stage) {
    const work = state.mode === "work";
    const panel = state.panel;
    const content = panel === "abilities" ? abilitiesBody() : panel === "connections" ? connectionsBody() : "";
    if (work) {
      const roomItems = [
        { id: "drops", ic: "▤", t: "Drops", action: "drops" },
        { id: "abilities", ic: "✧", t: "What I can do", action: "abilities" },
        { id: "connections", ic: "⌁", t: "Connections", action: "connections" }
      ];
      const loom = $("#loom", doc);
      const query = $(".conv.search input", loom)?.value || "";
      loom.classList.toggle("open", !state.loomFolded);
      $("#doorsButton", doc).setAttribute("aria-expanded", String(!state.loomFolded));
      const history = state.drops.filter(drop => drop.status === "done").map(drop =>
        ({ id: drop.id, t: prompts[drop.id].title, i: "", m: "Drop" }));
      setMarkup(loom, MagicanStudy4.loom({
        open: !state.loomFolded, roomItems, activeRoom: panel || "drops",
        crew: [{ k: "M", n: "Mira", r: "your assistant" }],
        statuses: { M: ["Available", "var(--you-dim)", "var(--fg)"] },
        history, apps: [], foldAttributes: 'data-action="workspace"'
      }));
      if (query) {
        const search = $(".conv.search input", loom);
        search.value = query;
        MagicanStudy4.filterConversations({ target: search });
      }
      if (panel) setMarkup(stage, `<div class="stage-inner first-days-room">${content}</div>`);
    } else {
      // Drop-Lite's Doors side sheet, in the same Chrome body grid as the Drops stage.
      const doors = $("#doors", doc);
      const wasHidden = doors.hidden;
      doors.classList.add("first-days-sheet");
      doors.setAttribute("aria-label", chapterNames[panel] || "Magican doors");
      doors.hidden = !panel;
      $("#orbButton", doc).setAttribute("aria-expanded", String(Boolean(panel)));
      if (panel) {
        setMarkup(doors, `<div class="inline"><span class="orb-mark" aria-hidden="true"></span><b>Magican rooms</b></div>
        <nav class="door-list" aria-label="Rooms">
        <button type="button" data-action="abilities" aria-pressed="${panel === "abilities"}">What I can do</button>
        <button type="button" data-action="connections" aria-pressed="${panel === "connections"}">Connections</button>
        <button type="button" data-action="close-panel">Close</button></nav>
        <div class="door-copy">${content}</div>`);
        // chip → sheet: the side sheet grows in from the Doors button.
        if (wasHidden) play(doors, [{ opacity: 0, transform: "translateX(24px) scale(.98)" }, { opacity: 1, transform: "none" }], { duration: 420, ease: "gentle" });
      }
    }
  }

  function render(focus) {
    const doc = preview.contentDocument;
    const stage = doc && $("#stage", doc);
    if (!stage) return;
    const previous = doc.activeElement;
    const matchesPrevious = node => previous?.dataset.action && node.dataset.action === previous.dataset.action &&
      node.dataset.id === previous.dataset.id && !node.closest("[hidden]");
    if (state.page === "welcome") {
      const onServer = state.setupSection === "Server";
      $("#tab-name", doc).textContent = onServer ? "Setup & services" : "Magican Settings";
      $("#address", doc).textContent = onServer ? "magican://setup" : "magican://settings";
      setMarkup(stage, welcomeBody());
    } else {
      setMarkup(stage, dropFeed());
      renderPanel(doc, stage);
      const scroller = $(".drop-stage", stage);
      if (scroller) {
        scroller.style.top = `${$(".drop-toolbar", stage).offsetHeight}px`;
        scroller.style.setProperty("--drop-viewport", `${scroller.clientHeight}px`);
      }
      for (const node of all("[data-verb]", doc))
        node.setAttribute("aria-pressed", String(node.dataset.verb === (state.verb || "do")));
      const input = $("#sentence", doc);
      input.value = state.draft;
      input.placeholder = "Say or type what you need…";
      const echo = $("#omniChip", doc);
      echo.hidden = !state.echo;
      echo.textContent = state.echo;
      echo.title = state.echo;
      $("#mic", doc).setAttribute("aria-label", "Try a spoken request");
    }
    afterRender(doc);
    const target = (focus && $(focus, doc)) || all("[data-action]", doc).find(matchesPrevious);
    if (target) target.focus({ preventScroll: Boolean(focus && focus.startsWith("#learned")) });
    resize();
    armIdle();
  }

  // Everything that needs live nodes: typed text, stars, glyphs, progress, and this render's fresh moments.
  function afterRender(doc) {
    for (const area of all("textarea[data-message]", doc)) area.value = state.drops.find(d => d.id === area.dataset.message)?.message || "";
    for (const node of all("[data-message-text]", doc)) node.textContent = state.drops.find(d => d.id === node.dataset.messageText)?.message || "";
    for (const node of all("[data-message-quote]", doc)) node.textContent = " · “" + (state.drops.find(d => d.id === node.dataset.messageQuote)?.message || "") + "”";
    mountStar("welcome", doc, { noOrb: true, armR: -20 });
    const hero = mountStar("hero", doc, {});
    mountStar("header", doc, { noOrb: true, swing: true });
    const IM = frameMotion();
    if (IM) for (const host of all("[data-token]", doc)) host.replaceChildren(IM.token(host.dataset.token, Number(host.dataset.size) || 28));
    const heroHost = $('[data-star="hero"]', doc);
    if (heroHost && hero) heroHost.parentElement.onpointerenter = () => { if (hero.state === "idle") starScript("hero", "notice", "idle"); };
    const bar = $(".unlock-bar i", doc);
    if (bar) requestAnimationFrame(() => requestAnimationFrame(() => { bar.style.transform = `scaleX(${bar.dataset.to})`; }));
    for (const id of Object.keys(prompts)) if (isUnlocked(id) && state.panel === "abilities") state.seenUnlocked.add(id);
    runFresh(doc);
    rollCounters(doc);
  }

  function runFresh(doc) {
    const fresh = state.fresh;
    state.fresh = new Set();
    for (const node of all("[data-fresh]", doc)) {
      const key = node.dataset.fresh;
      if (key === "unlocked-row") {
        // An earned unlock: the lock gives way to the family glyph and the row pops (playful paper).
        play(node, [{ transform: "scale(.96)", opacity: 0.4 }, { transform: "none", opacity: 1 }], { duration: 620, ease: "bouncy" });
        // Flourish only on Magican paper (the Work room); the Lite Doors sheet is frame, so it keeps the pop alone.
        if (node.closest(".stage-inner")) burstAt(node.querySelector(".tok-host"), "burst", 160);
        continue;
      }
      if (!fresh.has(key)) continue;
      if (key === "welcome") { play(node, [{ opacity: 0, transform: "translateY(-24px) scale(.6)" }, { opacity: 1, transform: "none" }], { duration: 640, ease: "bouncy" }); starScript("welcome", 200, "wave", "idle"); }
      if (key === "empty") assemble([...node.children]);
      if (key === "launch") { assemble([...node.children]); starScript("header", 120, "wave", "idle"); }
      if (key === "offer") assemble([node], { ease: "bouncy" });
      if (key === "approval") assemble([node], { premium: true });
      if (key === "panel") assemble([...node.children].slice(0, 6), { step: 50, ease: "gentle" });
    }
    for (const key of fresh) {
      const [kind, id] = key.split(":");
      const unit = $(`[data-drop-id="${id}"]`, doc);
      if (!unit) continue;
      const frame = $(".surface-frame", unit);
      const premium = ["needs_sign_in", "authenticating"].includes(state.drops.find(d => d.id === id)?.status);
      if (kind === "drop") assemble(frame ? [...frame.children] : [unit], { premium });
      if (kind === "cooked") {
        assemble(frame ? [...frame.children] : [unit], { premium });
        starScript("header", premium ? "idle" : "present", "idle");
      }
      if (kind === "cooking") {
        assemble([unit]);
        const middle = $(".surface-middle", unit);
        const IM = frameMotion();
        // 1–10 s: gooey thinking while the request is understood, then ideas appear and are judged down.
        if (IM && middle && level() === "full" && !drop0(id).cookStage) gooFor[id] = IM.gooAt(middle, middle.clientWidth / 2, middle.clientHeight / 2);
      }
      if (kind === "confirmed") {
        // Premium: a calm check stroke, then the receipt lands on paper. No confetti.
        const mark = $(".decision .calm-check", unit);
        if (mark) mark.classList.add("draw");
        starScript("header", 360, "present", "idle");
      }
      if (kind === "unlocked") {
        const strip = $(".unlock-strip .calm-check", unit);
        if (strip) strip.classList.add("draw");
        const middle = $(".surface-middle", unit);
        if (middle) assemble([...middle.children].slice(1), { step: 90 });
        // The trust moment settles first; then the paper celebrates and the first value is already there.
        setTimeout(() => {
          if (!unit.isConnected) return;
          burstAt(frame, "confetti", 420);
          starScript("header", "delight", "idle");
        }, 380);
      }
    }
  }

  // Counters roll: kept and learned rise into place, with a small +1 beside them. New learning trails in.
  function rollCounters(doc) {
    for (const node of all("[data-odo]", doc)) {
      const key = node.dataset.odo;
      const value = Number(node.textContent);
      const before = state.shown[key];
      state.shown[key] = value;
      if (before === undefined || value <= before) continue;
      play(node, [{ opacity: 0, transform: "translateY(70%)" }, { opacity: 1, transform: "none" }], { duration: 520, ease: "pop" });
      if (level() !== "still") {
        const plus = doc.createElement("span");
        plus.className = "odo-plus";
        plus.textContent = "+" + (value - before);
        node.parentElement.style.position = "relative";
        node.parentElement.append(plus);
        plus.animate([{ opacity: 0, transform: "translate(2px, 0)" }, { opacity: 1, transform: "translate(4px, -10px)", offset: 0.35 }, { opacity: 0, transform: "translate(6px, -22px)" }], { duration: 900, easing: EASE.settle })
          .finished.then(() => plus.remove(), () => plus.remove());
      }
      if (key === "learned") trailTo($(".drop-unit[data-drop-id] .surface-frame", doc), node);
    }
  }

  function show(focus) {
    const frame = state.page === "welcome" ? "welcome" : state.mode;
    if (state.previewFrame !== frame) setupFrame(frame);
    else render(focus);
  }

  function nextStatus(id) {
    const item = prompts[id];
    if (item.service && accountState(item.service) !== "connected") return accountState(item.service);
    return item.yes ? "review" : "done";
  }

  function addDrop(id) {
    const drop = state.drops.find(item => item.id === id) || { id, status: nextStatus(id) };
    state.drops = [drop, ...state.drops.filter(item => item !== drop)];
    return drop;
  }

  // Latency choreography for a new Drop: notice at once, think while it cooks, present when it lands.
  const gooFor = {};
  const drop0 = (id) => state.drops.find(d => d.id === id) || {};
  function cook(drop) {
    drop.cooking = true;
    drop.cookStage = 0;
    state.fresh.add("cooking:" + drop.id);
    const tick = (stageIndex) => {
      drop.cookStage = stageIndex;
      const doc = preview.contentDocument;
      const line = doc && $(`[data-cook="${drop.id}"]`, doc);
      const ideas = doc && $(`[data-ideas="${drop.id}"]`, doc);
      if (line) line.textContent = COOK[stageIndex];
      if (gooFor[drop.id]) { gooFor[drop.id].done(); delete gooFor[drop.id]; }
      if (ideas) ideas.dataset.stage = String(stageIndex);
    };
    state.cookTimers.push(
      setTimeout(() => tick(1), 600),
      setTimeout(() => tick(2), 1250),
      setTimeout(() => {
        drop.cooking = false;
        state.fresh.add("cooked:" + drop.id);
        show(".drop-stage");
      }, 1900)
    );
  }

  function say(id) {
    const existing = state.drops.find(item => item.id === id);
    const drop = addDrop(id);
    if (drop.status === "skipped" && prompts[id].service && !drop.note) drop.status = nextStatus(id);
    state.echo = prompts[id].say;
    state.draft = "";
    state.panel = null;
    state.approval = null;
    state.listening = false;
    if (prompts[id].service && !["done", "review", "skipped"].includes(drop.status))
      state.accounts[prompts[id].service] ||= "needs_sign_in";
    if (!existing) cook(drop);
    status(state.echo);
    show(".drop-stage");
    if (!existing) starScript("header", "notice", "think");
    return drop;
  }

  function setAccount(service, account) {
    state.accounts[service] = account;
    for (const drop of state.drops) {
      if (prompts[drop.id].service !== service || drop.status === "skipped") continue;
      // Preserve the completed inbox result and stop any live watch on disconnect.
      if (drop.status === "done" && drop.id !== "whatsapp") continue;
      if (drop.status === "done" && account === "needs_sign_in") {
        drop.status = "skipped";
        drop.note = "Watching stopped after disconnecting WhatsApp.";
      } else drop.status = nextStatus(drop.id);
      if (account === "connected") { drop.unlocked = true; state.fresh.add("unlocked:" + drop.id); }
      if (account === "needs_sign_in") drop.unlocked = false;
    }
  }

  function decide(id) {
    const drop = state.drops.find(item => item.id === id);
    if (drop?.status !== "review") return;
    if (id === "telegram" && !drop.message?.trim()) {
      drop.note = "Write a message before reviewing it.";
      show("[data-message]");
      return;
    }
    drop.voiceOpen = false;
    state.approval = id;
    state.fresh.add("approval");
    show(".auth [data-action=confirm]");
  }

  function onClick(event) {
    if (event.target.closest(".convicon")) {
      state.loomFolded = false;
      show(".conv.search input");
      return;
    }
    const button = event.target.closest("[data-action]");
    if (!button || button.disabled) return;
    const { action, id } = button.dataset;
    const drop = state.drops.find(item => item.id === id);
    if (action === "star") {
      // A poke giggles. Pointer pokes are handled by the rig itself; this covers the keyboard.
      if (event.detail === 0 && stars.hero) stars.hero.poke();
      return;
    }
    if (action === "motion") { if (M) M.setLevel(id); return; }
    stopReplay();
    switch (action) {
      case "setup-section": state.setupSection = id; show(); break;
      case "open-drops": go("empty"); break;
      case "drops":
      case "close-panel": state.panel = null; state.disconnect = null; status("Drops"); show(".drop-stage"); break;
      case "abilities":
      case "connections":
        if (state.panel !== action) state.fresh.add("panel");
        state.panel = action;
        state.disconnect = null;
        status(chapterNames[action]);
        show(id === "learned" ? "#learned [data-action=forget], .first-days-panel button" : ".first-days-panel button");
        if (id === "learned") preview.contentDocument.getElementById("learned")?.scrollIntoView({ block: "nearest" });
        break;
      case "workspace":
        if (state.mode === "work") {
          state.loomFolded = !state.loomFolded;
          show("#doorsButton");
        } else {
          state.panel = state.panel ? null : "doors";
          show(state.panel ? ".door-list button" : "#orbButton");
        }
        break;
      case "verb": state.verb = id; show("#sentence"); break;
      case "say": say(id); break;
      case "listen": state.listening = !state.listening; show(); break;
      case "quiet":
        state.quiet = !state.quiet;
        status(state.quiet ? "Quiet · the star rests and unlock offers wait" : "Quiet off · the star is awake");
        if (!state.quiet) { state.sleeping = true; wakeStars(); }
        show(`[data-action=quiet]`);
        break;
      case "mic": {
        const input = $("#sentence", preview.contentDocument);
        if (input.value.trim()) onSubmit({ target: input.form, preventDefault() {} });
        else {
          input.focus();
          status("Type a sample request, or tap a prompt to try saying it.");
        }
        break;
      }
      case "hold":
        drop.voiceOpen = true;
        show('[aria-label="Try a spoken reply"] button');
        break;
      case "cancel-voice":
        drop.voiceOpen = false;
        show(`[data-action=hold][data-id="${id}"]`);
        break;
      case "connect":
      case "authorize":
        setAccount(prompts[id].service, action === "connect" ? "authenticating" : "connected");
        status(action === "connect" ? "Signing in to " + services[prompts[id].service].name : "Connected · Drop resumed · new Drops unlocked");
        show(action === "connect" ? "[data-action=authorize]" : ".drop-stage");
        break;
      case "skip":
        if (drop.status === "authenticating") setAccount(prompts[id].service, "needs_sign_in");
        drop.status = "skipped";
        drop.note = "";
        drop.voiceOpen = false;
        state.approval = null;
        status("Drop saved for later");
        starScript("header", "shrug", "idle");
        show(`[data-action=resume][data-id="${id}"]`);
        break;
      case "resume": drop.status = nextStatus(id); drop.note = ""; show(".drop-stage"); break;
      case "yes": decide(id); break;
      case "cancel-confirm": {
        const active = state.approval;
        state.approval = null;
        show(`[data-action=yes][data-id="${active}"]`);
        break;
      }
      case "confirm":
        if (state.approval !== id || drop.status !== "review") break;
        drop.status = "done";
        drop.note = "";
        state.approval = null;
        state.fresh.add("confirmed:" + id);
        status(prompts[id].receipt);
        show(".drop-stage");
        break;
      case "connection-drop": {
        const waiting = state.drops.find(item => prompts[item.id].service === id && item.status !== "done");
        const prompt = waiting?.id || Object.keys(prompts).find(key => prompts[key].service === id);
        if (waiting?.status === "skipped") { waiting.status = nextStatus(prompt); waiting.note = ""; }
        say(prompt);
        break;
      }
      case "unlock-connect": say(id); break;
      case "unlock-later": {
        const card = button.closest(".drop-unit");
        burstAt(card, "puff", 220);
        state.offerDismissed = true;
        status("No more WhatsApp asks this week");
        show(".drop-stage");
        break;
      }
      case "forget": {
        // Forgetting deletes a memory: premium, so the row settles out with no flourish.
        const row = button.closest("li");
        const finish = () => { state.forgotten.add(id); state.shown.learned = memories().length; status("Forgotten · " + MEMORY[id][0]); show("#learned [data-action=forget], .first-days-panel button"); };
        if (row && level() !== "still") row.animate([{ opacity: 1, transform: "none" }, { opacity: 0, transform: "translateX(8px)" }], { duration: 240, easing: EASE.settle, fill: "forwards" }).finished.then(finish, finish);
        else finish();
        break;
      }
      case "review-disconnect": state.disconnect = id; show("[data-action=disconnect]"); break;
      case "cancel-disconnect": state.disconnect = null; show("[data-action=review-disconnect]"); break;
      case "disconnect":
        setAccount(id, "needs_sign_in");
        state.disconnect = null;
        status("Disconnected · " + services[id].name);
        show(`[data-action=connection-drop][data-id="${id}"]`);
        break;
    }
  }

  function onInput(event) {
    const input = event.target;
    if (input.id === "sentence") state.draft = input.value;
    if (input.dataset.message) {
      const drop = state.drops.find(item => item.id === input.dataset.message);
      drop.message = input.value;
    }
  }

  function onSubmit(event) {
    if (event.target.id !== "omniform") return;
    event.preventDefault();
    const normalize = value => value.trim().replace(/[.!?]+$/, "").toLocaleLowerCase();
    const id = Object.keys(prompts).find(key => normalize(prompts[key].say) === normalize(state.draft));
    if (id) { stopReplay(); say(id); }
    else if (state.draft.trim()) {
      status("This preview understands the seven sample requests in What I can do.");
      starScript(state.drops.length ? "header" : "hero", "shrug", "idle");
    }
  }

  function onKey(event) {
    if (event.target.matches("input, textarea, summary") && event.key !== "Escape") return;
    if (event.key === "Escape" && state.approval) {
      $(".auth [data-action=cancel-confirm]", preview.contentDocument)?.click();
      return;
    }
    if (event.key === "Escape" && state.panel) {
      state.panel = null;
      show(".drop-stage");
      return;
    }
    const cards = all(".drop-unit[data-drop]", preview.contentDocument).filter(card => card.closest(".drop-stage"));
    if (state.panel || !cards.length || event.metaKey || event.altKey || event.ctrlKey || event.shiftKey) return;
    const focused = event.target.closest(".drop-unit[data-drop]") || cards.find(card => card.hasAttribute("aria-current")) || cards[0];
    if (event.key === "y" || event.key === "n") {
      const action = event.key === "y" ? "yes" : "skip";
      const button = $(`[data-action=${action}]`, focused);
      if (button) { event.preventDefault(); button.click(); }
    }
    if (event.key === "j" || event.key === "k") {
      const offset = event.key === "j" ? 1 : -1;
      const card = cards[Math.max(0, Math.min(cards.length - 1, cards.indexOf(focused) + offset))];
      event.preventDefault();
      focused.removeAttribute("aria-current");
      card.setAttribute("aria-current", "true");
      card.scrollIntoView({ block: "start" });
    }
  }

  function go(chapter) {
    const steps = Object.keys(chapterNames);
    const index = steps.indexOf(chapter);
    for (const timer of state.cookTimers) clearTimeout(timer);
    state.cookTimers = [];
    if (chapter === "welcome") { state.setupSection = "This Mac"; state.seenUnlocked = new Set(BASE_UNLOCKED); state.shown = {}; }
    state.chapter = chapter;
    state.page = chapter === "welcome" ? "welcome" : "drops";
    state.panel = ["abilities", "connections"].includes(chapter) ? chapter : null;
    state.disconnect = null;
    state.loomFolded = false;
    state.verb = "do";
    state.drops = [];
    state.accounts = {};
    state.draft = "";
    state.echo = "";
    state.approval = null;
    state.listening = false;
    state.forgotten = new Set();
    state.offerDismissed = false;
    state.fresh = new Set();
    if (chapter === "welcome") state.fresh.add("welcome");
    if (chapter === "empty") state.fresh.add("empty");
    if (state.panel) state.fresh.add("panel");
    if (index >= steps.indexOf("reminder")) {
      const drop = addDrop("reminder");
      if (chapter === "reminder") state.fresh.add("drop:reminder");
      if (chapter === "yes") { state.approval = "reminder"; state.fresh.add("approval"); }
      if (index >= steps.indexOf("receipt")) drop.status = "done";
      if (chapter === "receipt") state.fresh.add("confirmed:reminder");
      state.echo = prompts.reminder.say;
    }
    if (index >= steps.indexOf("google")) {
      const before = chapter === "google" || chapter === "signing";
      state.accounts.google = before ? (chapter === "google" ? "needs_sign_in" : "authenticating") : "connected";
      const inbox = addDrop("inbox");
      if (!before) inbox.unlocked = true;
      if (chapter === "google") state.fresh.add("drop:inbox");
      if (chapter === "result") state.fresh.add("unlocked:inbox");
      state.echo = prompts.inbox.say;
    }
    if (chapter.startsWith("launch-")) {
      state.echo = "";
      addDrop("learn");
      if (chapter === "launch-ten") {
        addDrop("trip").status = "done";
        addDrop("gift").status = "done";
      }
      for (const drop of state.drops) drop.unlocked = false;
      state.fresh.add("launch");
    }
    status(chapterNames[chapter]);
    for (const button of all("[data-step]")) {
      if (button.dataset.step === chapter) button.setAttribute("aria-current", "step");
      else button.removeAttribute("aria-current");
    }
    show();
  }

  function stopReplay() {
    clearTimeout(state.replay);
    $("#stop").disabled = true;
  }

  function replay() {
    stopReplay();
    $("#stop").disabled = false;
    const script = [
      ["welcome", 2200], ["empty", 2700], ["reminder", 2300], ["yes", 2000], ["receipt", 1600],
      ["google", 2900], ["signing", 2000], ["result", 2800], ["abilities", 2400],
      ["connections", 2000], ["launch-two", 2600], ["launch-ten", 0]
    ];
    function next(index) {
      const [chapter, delay] = script[index];
      go(chapter);
      if (delay) state.replay = setTimeout(() => next(index + 1), delay);
      else stopReplay();
    }
    next(0);
  }

  /* ---------------------------------------------------------------- Motion setting: page review control */
  function paintMotion() {
    for (const button of all("[data-motion-level]")) button.setAttribute("aria-pressed", String(button.dataset.motionLevel === level()));
  }
  for (const button of all("[data-motion-level]")) button.addEventListener("click", () => { if (M) M.setLevel(button.dataset.motionLevel); });
  if (M) M.onLevel((value) => {
    paintMotion();
    // Keep the preview frame on the same level, including changes that arrive from the design index.
    try { preview.contentWindow.postMessage({ magicanMotion: value }, "*"); } catch (_) { /* ignore */ }
    render();
  });
  paintMotion();

  $("#study-style").textContent = MagicanFirstDaysFrames.lite.styles;
  for (const button of all("[data-step]")) button.addEventListener("click", () => {
    stopReplay();
    go(button.dataset.step);
  });
  for (const button of all("[data-mode]")) button.addEventListener("click", () => {
    stopReplay();
    state.mode = button.dataset.mode;
    for (const choice of all("[data-mode]")) choice.setAttribute("aria-pressed", String(choice === button));
    show();
  });
  $("#replay").addEventListener("click", replay);
  $("#stop").addEventListener("click", stopReplay);
  addEventListener("resize", () => render());
  document.addEventListener("visibilitychange", armIdle);
  const requested = new URLSearchParams(location.search);
  if (requested.get("display") === "work") $('[data-mode="work"]').click();
  const chapter = requested.get("chapter");
  go(Object.hasOwn(chapterNames, chapter) ? chapter : "welcome");
})();
