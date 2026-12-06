// Sample data, the startup clock and v0.2 motion ("everything alive") for the design comparison.
// Motion rules: motion-and-delight.html v0.2. Runtime: magic-motion.js (Full, Calm, Still).
(() => {
  const $ = (id) => document.getElementById(id);
  const all = (selector) => [...document.querySelectorAll(selector)];
  const count = (n, singular, plural) => n + " " + (n === 1 ? singular : plural);
  const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
  // Authored, static markup only. Sample strings are ours; nothing typed by a person is parsed as markup.
  const setMarkup = (node, markup) => {
    const range = node.ownerDocument.createRange();
    range.selectNodeContents(node);
    node.replaceChildren(range.createContextualFragment(markup));
  };
  const M = window.MagicMotion;
  const level = () => (M ? M.level() : "full");
  const frame = $("win");
  const keys = ["cold", "connecting", "snapshot", "ready", "degraded", "failed"];
  const descriptions = {
    cold: "Cold · The star drops in and waves. The feed is on screen from the first frame and Go already works.",
    connecting: "Connecting · The star thinks while the engine starts. Requests get a queue receipt within 100 ms.",
    snapshot: "Snapshot · This profile’s saved Feed, Drops and conversations are confirmed. Agent presence is still unconfirmed.",
    ready: "Ready · Live Feed and Crew land in place. Search and voice join as their services warm.",
    degraded: "Degraded · The engine is repairing itself. Browsing keeps working and Magican keeps the last confirmed view.",
    failed: "Failed · Restart attempts are used up. The star shrugs, the saved view stays, and an open Magican surface offers Retry.",
  };
  const previews = {
    feed: "Feed first · The readiness line by the star narrates each stage.",
    loom: "Crew check-in · The Loom presence light breathes once, including on the folded rail.",
    orb: "Orb only · The notch halo breathes once, including when a normal tab is open.",
  };
  // Simulated time since the window appeared, used by the narration in each jumped-to state.
  const elapsedAt = { cold: 0.08, connecting: 0.6, snapshot: 1.4, ready: 3.2, degraded: 12.4, failed: 41 };
  const themeTime = (token) => parseFloat(getComputedStyle(frame).getPropertyValue(token));
  const token = (name) => getComputedStyle(frame).getPropertyValue(name).trim();
  const work = [
    ["Magican", "M", "#e8505f", "Discussing", "discuss", "What’s still missing for November?", "Outline the close and agree which statements to collect.", "Two replies · November books"],
    ["Sleuth", "S", "#8171ba", "Working", "working", "Compare cloud egress options", "Comparing AWS and Google Cloud pricing.", "Step 4 of 7"],
    ["Envoy", "E", "#318678", "Waiting on you", "waiting", "Confirm who receives the renewal note", "Draft ready for review.", "1 decision"],
    ["Sleuth", "S", "#8171ba", "Delivered", "delivered", "AWS data egress is up 38% this week", "The nightly export started copying full tables.", "Briefing · 4 receipts"],
  ];
  const starters = [
    ["Start a conversation", "Ask a question or use Teach on an open page."],
    ["Hand off a task", "Give Magican a job from the Do control."],
    ["Drop a page", "Save the current tab for follow-up."],
    ["Go to a site", "Type an address or search from the omnibar."],
  ];
  const drops = [
    ["Vera", "Reviewed draft", "Get a refund for the Nimbus renewal", "The receipt and a draft reply are ready to review.", "Review refund"],
    ["Sleuth", "Sources checked", "A farewell gift under ₹1,500", "Three picks with delivery dates and a saved shortlist.", "Review shortlist"],
  ];
  const crew = [
    ["M", "#e8505f", "Magican", "Orchestrator", "Discussing", "Available"],
    ["S", "#8171ba", "Sleuth", "Research", "Working", "Working"],
    ["E", "#318678", "Envoy", "Communications", "Waiting on you", "Available"],
  ];
  const conversations = [
    ["Close November books", "09:02"],
    ["Cloud egress options", "08:48"],
    ["Budget alerts lesson", "Yesterday"],
  ];
  const prompts = { go: "fieldnotes.example/walks/kyoto", do: "Collect November statements", teach: "Explain budget alerts" };
  const STAGES = ["Window", "Saved view", "Engine", "Live feed", "Search", "Voice"];

  let option = "feed";
  let mode = "lite";
  let state = "snapshot";
  let stage = "starting";
  let tab = "home";
  let history = ["home"];
  let historyIndex = 0;
  let webAddress = prompts.go;
  let verb = "go";
  let loomOpen = false;
  let orbOpen = false;
  let queueOpen = false;
  let listening = false;
  let hold = false;
  let lastScroll = -Infinity;
  let lastRequest = "";
  let requests = [];
  let playing = false;
  let replayTimer;
  let serviceTimers = [];
  let useSavedView = true;
  let hasCaptured = true;
  let wasLive = false;
  let startedAt = performance.now() - elapsedAt.snapshot * 1000;
  let readyAfter = 0;
  let forceCascade = true;
  const pending = new Set();

  /* ---------------------------------------------------------------- the living star */
  // The star is a character here (feed header and Drops header), so it is the live rig.
  // The 16px tab tile stays the static brand mark.
  const marks = [$("work-mark"), $("drop-mark")];
  const stars = M ? marks.map((mark) => new M.Star(mark, { noOrb: false })) : [];
  let starRun = 0;
  const visibleMark = () => marks[feedTab() === "work" ? 0 : 1];
  // Plays a short script of states on both stars; a newer script cancels an older one mid-way.
  async function starScript(...steps) {
    if (!stars.length) return;
    const run = ++starRun;
    for (const step of steps) {
      if (run !== starRun) return;
      if (typeof step === "number") await sleep(step);
      else await Promise.all(stars.map((star) => star.play(step)));
    }
  }
  // The pose each startup state settles into once its moment has played.
  const restPose = () => state === "connecting" || state === "snapshot" || state === "degraded" ? "think"
    : state === "ready" && stage !== "models" ? "think" : "idle";
  function acknowledge() {
    // 0–100 ms: the star notices the press, then returns to what the state is doing.
    starScript("notice", restPose());
  }

  /* ---------------------------------------------------------------- motion helpers */
  function play(element, frames, { duration = themeTime("--dur-slow"), delay = 0, easing = "--ease-settle", premium = false } = {}) {
    if (!element) return null;
    const l = level();
    if (l === "still") {
      // Still: no travel. A crossfade of at most 120 ms keeps the change visible.
      const from = frames[0].opacity ?? 1;
      return from === 1 ? null : element.animate([{ opacity: from }, { opacity: 1 }], { duration: 120, fill: "backwards" });
    }
    const curve = (premium || l === "calm") && easing.startsWith("--spring") ? "--ease-settle" : easing;
    const resolved = curve.startsWith("--") ? token(curve) || "ease-out" : curve;
    return element.animate(frames, { duration, delay, easing: resolved, fill: "backwards" });
  }
  const rise = () => (level() === "full" ? 18 : 8);
  // Staggered assemble: the first feed reveal and any change of source (starter ↔ saved).
  function cascade(children, { gentle = false } = {}) {
    children.forEach((child, i) => play(child,
      [{ opacity: 0, transform: `translateY(${rise()}px) scale(.97)` }, { opacity: 1, transform: "none" }],
      { duration: themeTime("--dur-slow") + 120, delay: (level() === "still" ? 0 : i * 80), easing: gentle ? "--spring-gentle" : "--spring-bouncy" }));
  }
  // A live update lands in place: a light sweep and a small settle, no reflow.
  function land(child) {
    child.classList.remove("landed");
    void child.offsetWidth;
    child.classList.add("landed");
    setTimeout(() => child.classList.remove("landed"), 1000);
    play(child, [{ transform: "scale(.985)" }, { transform: "none" }], { duration: themeTime("--dur-slow"), easing: "--spring-pop" });
  }
  function swapText(element, text) {
    if (element.textContent === text) return;
    element.textContent = text;
    play(element, [{ opacity: 0, transform: "translateY(6px)" }, { opacity: 1, transform: "none" }], { duration: themeTime("--dur-base") });
  }

  function feedTab() {
    return tab === "drops" || (tab === "home" && mode === "lite") ? "drops" : "work";
  }

  // Swaps a list's authored markup. Source changes assemble with a stagger; live edits land in place.
  function useCards(id, revision, html, { group = "", gentle = false } = {}) {
    const host = $(id);
    if (host.dataset.revision === revision) return;
    const before = [...host.children].map((child) => child.textContent);
    const regroup = forceCascade || host.dataset.group !== group || !before.length;
    setMarkup(host, html);
    host.dataset.revision = revision;
    host.dataset.group = group;
    const children = [...host.children];
    if (regroup) cascade(children, { gentle });
    else children.forEach((child, i) => { if (before[i] !== undefined && before[i] !== child.textContent) land(child); });
  }

  function renderCards() {
    const source = hasCaptured ? (wasLive ? "updated" : "saved") : "starter";
    const group = hasCaptured ? "captured" : "starter";
    const workLive = state === "ready" && !pending.has("work");
    const dropsLive = state === "ready" && !pending.has("drops");
    const tag = '<span class="saved-tag">Saved</span>';
    const cards = !hasCaptured ? starters.map(([title, detail], i) =>
      '<article class="post"><span class="pav starter-icon">' + (i + 1) + '</span><div><strong>' + title + '</strong><p>' + detail + '</p></div></article>')
      : work.map(([agent, initial, color, status, kind, title, detail, meta], i) => {
        const updated = wasLive && !pending.has("work") && i === 1;
        return '<article class="post' + (kind === "waiting" ? " needs" : "") + '">' +
          '<span class="pav" style="background:' + color + '">' + initial + '</span><div>' +
          '<div class="head"><b>' + agent + '</b><span class="sp"></span>' +
          (!workLive && option === "loom" ? tag : "") +
          '<span class="stp ' + kind + '">' + status + '</span></div>' +
          '<strong>' + title + '</strong><p>' + (updated ? "Two pricing comparisons are ready to review." : detail) + '</p>' +
          '<div class="foot"><span class="meta">' + (updated ? "Step 6 of 7" : meta) + '</span></div></div></article>';
      });
    useCards("work-cards", [source, option, workLive, pending.has("work")].join(), cards.join(""), { group });

    const items = hasCaptured ? drops : [["Magican", "On this device", "Make your first Drop", "Pick any page and choose Drop page.", "Drop this page"],
      ["Magican", "On this device", "See what’s cooking", "Reviewed results will appear here as they arrive.", "Drop this page"]];
    const rendered = items.map(([agent, kind, title, detail, action], i) => {
      const updated = wasLive && !pending.has("drops") && i === 1;
      let artifact = '<div class="starter-art">Use the browser normally while Magican starts.</div>';
      if (hasCaptured && i === 0) {
        artifact = '<div class="drop-art receipt-art"><div class="receipt-slip"><span>Nimbus Plus</span><b>₹1,299</b><small>Renewal receipt · 3 Dec</small></div>' +
          '<div class="receipt-letter"><small>Refund request · draft</small><b>To Nimbus Support</b><p>Please refund this renewal. I haven’t used the service since it renewed.</p><span>Receipt attached</span></div></div>';
      } else if (hasCaptured) {
        artifact = '<div class="starter-art">' + (updated ? "Two picks now include delivery by Friday." : "Shortlist · Tea, mug and notebook") + '</div>';
      }
      return '<article class="drop-unit"><div class="surface-frame"><header>' +
        '<div class="byline"><span class="avatar">' + agent[0] + '</span><b>' + agent + '</b><span>' + kind + '</span>' +
        (hasCaptured && !dropsLive && option === "loom" ? tag : "") + '</div>' +
        '<h4>' + title + '</h4><p>' + detail + '</p></header><div class="surface-middle">' + artifact + '</div>' +
        '<div class="decision"><span>' + (hasCaptured ? "Your approval" : "Available now") + '</span>' +
        '<button type="button" class="paper-btn primary" data-mm-ripple data-drop-action="' + i + '">' + action + '</button></div></div></article>';
    });
    // Drop cards carry an approval, so they assemble with the gentle spring and never bounce past rest.
    useCards("drop-cards", [source, option, dropsLive, pending.has("drops")].join(), rendered.join(""), { group, gentle: true });
  }

  function renderLoom() {
    const live = state === "ready";
    $("loom").classList.toggle("open", loomOpen);
    $("loom").inert = !loomOpen && mode === "lite";
    $("loom-toggle").setAttribute("aria-expanded", loomOpen);
    $("loom-toggle").classList.toggle("on", loomOpen);
    $("loom-status").textContent = state === "failed" && option === "loom" ? "Presence unavailable"
      : live ? "Live presence" : hasCaptured ? "Presence unconfirmed · 09:41" : "Waiting for presence";
    const entries = hasCaptured ? crew : [];
    const agents = entries.map(([k, color, n, r]) => ({ k, color, n, r }));
    const statuses = Object.fromEntries(entries.map(([mark, , , , saved, now]) => [mark,
      live ? [now, now === "Working" ? "var(--done)" : "var(--you)", "#102e27"] :
      [option === "loom" ? "Last: " + saved : option === "orb" ? "Unconfirmed" : "Seen 09:41", "var(--ink-3)", "var(--fg-2)", false]
    ]));
    useCards("crew", [hasCaptured, live, option].join(), MagicanStudy4.crewRows(agents, statuses) ||
      '<p class="search-origin">Crew appears once connected.</p>', { group: String(hasCaptured) });
    const lanes = live ? [MagicanStudy4.L.sleuth] : [];
    useCards("startup-lanes", [live, loomOpen].join(), lanes.map(item => MagicanStudy4.lane(item, loomOpen)).join("") ||
      '<p class="search-origin">Run status appears when confirmed.</p>', { group: String(live) });
    const query = $("search").value.trim().toLowerCase();
    const matches = hasCaptured ? conversations.filter(([title]) => title.toLowerCase().includes(query)) : [];
    $("search-origin").textContent = live && stage !== "api" ? "Memory index online" : hasCaptured ? "Searching saved conversations" : "No saved conversations on this device";
    // Conversation rows are built with DOM text so a typed query never reaches the parser.
    const host = $("conversations");
    const revision = [hasCaptured, query].join();
    if (host.dataset.revision !== revision) {
      host.dataset.revision = revision;
      host.replaceChildren(...matches.map(([title, time]) => {
        const row = document.createElement("li");
        row.className = "conv";
        const name = document.createElement("span"); name.className = "ct"; name.textContent = title;
        const when = document.createElement("span"); when.className = "cm"; when.textContent = time;
        row.append(name, when);
        return row;
      }));
      if (!matches.length && query && hasCaptured) {
        const row = document.createElement("li"); row.className = "conv"; row.textContent = "No matches"; host.append(row);
      }
    }
  }

  function renderBrowser() {
    all(".topbar [data-tab].tab").forEach((button) => {
      const selected = button.dataset.tab === tab || (mode === "lite" && tab === "drops" && button.dataset.tab === "home");
      button.classList.toggle("active", selected);
      if (selected) button.setAttribute("aria-current", "page");
      else button.removeAttribute("aria-current");
    });
    all("[data-verb]").forEach((button) => button.setAttribute("aria-pressed", button.dataset.verb === verb));
    $("back").disabled = historyIndex === 0;
    $("forward").disabled = historyIndex >= history.length - 1;
    $("send").textContent = verb === "go" ? "Go" : "Send";
    $("sentence").placeholder = verb === "go"
      ? (tab === "web" ? webAddress : "Search or enter an address")
      : verb === "do" ? "Give Magican a job" : "Ask Magican to teach";
    const wasHidden = $("magican-page").hidden;
    const workWas = $("work-feed").hidden;
    $("web-page").hidden = tab !== "web";
    $("magican-page").hidden = tab === "web";
    $("work-feed").hidden = feedTab() !== "work";
    $("drop-feed").hidden = feedTab() !== "drops";
    // Mode and tab switches: Magican paper rises into place. The web page itself never animates.
    if (tab !== "web" && (wasHidden || workWas !== $("work-feed").hidden)) {
      play(feedTab() === "work" ? $("work-feed") : $("drop-feed"),
        [{ opacity: 0, transform: `translateY(${rise() / 2}px)` }, { opacity: 1, transform: "none" }], { duration: themeTime("--dur-base") });
    }
  }

  /* ---------------------------------------------------------------- narrated readiness */
  // Real progress: each step is a service that has actually answered. The line says what is happening now.
  function narration() {
    const live = state === "ready";
    const repairing = state === "degraded";
    const failed = state === "failed";
    let done = 1;
    let active = 1;
    let line = "";
    if (state === "cold") { line = hasCaptured ? "Saved view on screen · Go works now" : "Starter cards on screen · Go works now"; }
    else if (state === "connecting") { active = 2; line = "Starting the engine · Do, Teach and Drop wait in a queue"; }
    else if (state === "snapshot") { done = 2; active = 2; line = hasCaptured ? "Saved view checked · still connecting to the crew" : "Still connecting · nothing saved on this device yet"; }
    else if (live && stage === "api") { done = 4; active = 4; line = "Feed and Crew are live · warming search"; }
    else if (live && stage === "memory") { done = 5; active = 5; line = "Search memory online · warming voice"; }
    else if (live) { done = 6; active = -1; line = "Everything is ready"; }
    else if (repairing) { done = 2; active = 2; line = "Reconnecting · attempt 2 of 3 · your saved view and requests stay"; }
    else if (failed) { done = 2; active = -1; line = "Restart attempts used up · your saved view stays"; }
    return { done, active, line, repairing, failed, complete: live && stage === "models" };
  }

  function buildNarration(host) {
    host.classList.add("narr");
    host.setAttribute("role", "status");
    setMarkup(host, '<div class="narr-row"><ol class="narr-steps" aria-hidden="true">' +
      STAGES.map((name) => '<li title="' + name + '"><i></i></li>').join("") +
      '</ol><span class="narr-line"></span><span class="narr-time"></span></div>' +
      '<div class="narr-track" aria-hidden="true"><i class="narr-fill"></i></div>');
  }
  const narrHosts = all("[data-narr]");
  narrHosts.forEach(buildNarration);

  function renderNarration() {
    const n = narration();
    for (const host of narrHosts) {
      host.dataset.repair = String(n.repairing);
      host.dataset.failed = String(n.failed);
      host.classList.toggle("complete", n.complete);
      host.querySelectorAll(".narr-steps li").forEach((step, i) => {
        step.dataset.step = i < n.done ? "done" : i === n.active ? (n.repairing ? "repair" : "now") : n.failed && i === 2 ? "failed" : "todo";
      });
      host.querySelector(".narr-fill").style.transform = `scaleX(${(n.done / STAGES.length).toFixed(3)})`;
      swapText(host.querySelector(".narr-line"), n.line);
    }
    tickTime();
  }
  function tickTime() {
    const n = narration();
    const seconds = n.complete && readyAfter ? readyAfter : (performance.now() - startedAt) / 1000;
    const text = n.complete ? "ready in " + seconds.toFixed(1) + " s" : seconds < 10 ? seconds.toFixed(1) + " s" : Math.round(seconds) + " s";
    for (const host of narrHosts) host.querySelector(".narr-time").textContent = text;
  }
  setInterval(() => {
    if (document.hidden) return;
    const n = narration();
    if (!n.complete && !n.failed) tickTime();
  }, 200);

  function renderStatus() {
    const live = state === "ready";
    const voiceReady = live && stage === "models";
    frame.dataset.state = state;
    frame.dataset.option = option;
    frame.dataset.mode = mode;
    frame.dataset.voice = String(voiceReady);
    $("state-caption").textContent = state === "snapshot" && !hasCaptured
      ? "Snapshot · This profile has no saved view. The feed keeps local starter cards until live data arrives."
      : descriptions[state];
    for (const button of all(".choice-group button[data-option], .choice-group button[data-mode]")) {
      button.setAttribute("aria-pressed", String(button.dataset.option === option || button.dataset.mode === mode));
    }
    for (const button of all("[data-jump]")) {
      if (button.dataset.jump === state) button.setAttribute("aria-current", "step");
      else button.removeAttribute("aria-current");
    }
    const levelName = { full: "Full · everything alive", calm: "Calm · springs settle, no flourishes", still: "Still · no movement, expressions and colour stay" }[level()];
    $("motion-caption").textContent = previews[option] + " Launch: the star drops in, notices and waves. Breath 1,600 ms. Ready 520 ms (settle). Motion: " + levelName + ".";
    $("pause").disabled = !playing;
    $("hold").setAttribute("aria-pressed", hold);
    $("saved-view").setAttribute("aria-pressed", useSavedView);
    $("orb-toggle").setAttribute("aria-expanded", orbOpen);
    $("orb-panel").hidden = !orbOpen;
    $("orb-status").textContent = voiceReady ? "Voice ready · hold Left Option to speak"
      : state === "failed" ? "Voice unavailable · Magican is offline"
      : state === "degraded" ? "Voice waiting for reconnection"
      : live ? "Connected · voice warming" : "Voice waiting for Magican";
    $("listen").textContent = listening && voiceReady ? "◖ Stop Listen" : "◖ Listen";
    $("listen").setAttribute("aria-pressed", listening && voiceReady);
    const readiness = {
      cold: hasCaptured ? "Opening · saved view" : "Opening on-device",
      connecting: hasCaptured ? "Connecting · saved view" : "Connecting to Magican",
      snapshot: hasCaptured ? (option === "feed" ? "Connecting · saved view" : "Saved view") : "Connecting · on this device",
      ready: "Live",
      degraded: hasCaptured ? "Saved · reconnecting" : "Reconnecting",
      failed: hasCaptured ? "Saved view" : "On this device",
    };
    swapText($("feed-subtitle"), option === "feed" ? readiness[state] : "magican://home");
    $("feed-subtitle").classList.toggle("startup-cue", option === "feed");
    swapText($("drop-count"), option === "feed" ? readiness[state]
      : live && !pending.has("drops") ? "Live" : hasCaptured ? "Saved" : "On this device");
    $("drop-count").classList.toggle("startup-cue", option === "feed");
    swapText($("work-source"), live && !pending.has("work") ? "Live feed"
      : !hasCaptured ? "On this device" : option === "orb" ? "From last session · 09:41"
      : option === "loom" ? "Saved activity" : "Last saved at 09:41");
    swapText($("cooking"), live && !pending.has("drops") ? "Cooking · IELTS leads"
      : hasCaptured ? "Last seen · IELTS leads" : "Reviewed results appear here");
    $("work-feed").querySelector("[data-new]").hidden = !pending.has("work");
    $("drop-feed").querySelector("[data-new]").hidden = !pending.has("drops");
    const failed = state === "failed";
    const loomRecovery = failed && option === "loom" && loomOpen;
    const orbRecovery = failed && option === "orb" && orbOpen;
    const feedRecovery = failed && !loomRecovery && !orbRecovery;
    reveal($("loom-recovery"), loomRecovery);
    reveal($("orb-recovery"), orbRecovery);
    reveal($("work-recovery"), feedRecovery && feedTab() === "work");
    reveal($("drop-recovery"), feedRecovery && feedTab() === "drops");
    renderNarration();
  }
  // Recovery cards grow out of the narration line (chip → card) instead of popping in.
  function reveal(element, show) {
    const was = !element.hidden;
    element.hidden = !show;
    if (show && !was) play(element, [{ opacity: 0, transform: "translateY(-6px) scale(.94)" }, { opacity: 1, transform: "none" }], { duration: themeTime("--dur-slow"), easing: "--spring-gentle" });
  }

  function renderRequests() {
    const queued = requests.filter((request) => !request.accepted).length;
    const accepted = requests.length - queued;
    const receipt = [queued ? count(queued, "queued request", "queued requests") : "", accepted ? accepted + " accepted" : ""].filter(Boolean).join(" · ");
    const latest = requests.at(-1);
    swapText($("queue-label"), !latest ? "" : option === "feed" ? latest.label + (latest.accepted ? " · Accepted" : " · Queued")
      : option === "loom" ? receipt : lastRequest || receipt);
    $("queue-toggle").hidden = requests.length === 0;
    $("queue-toggle").textContent = option === "loom" ? "View queue" : "Requests";
    $("queue-toggle").setAttribute("aria-expanded", queueOpen);
    $("queue-details").hidden = !queueOpen;
    $("request-list").replaceChildren(...requests.map((request) => {
      const row = document.createElement("li");
      row.textContent = request.label + " · " + (request.accepted ? "Accepted" : "Queued");
      return row;
    }));
  }

  function render() {
    renderBrowser();
    renderLoom();
    renderStatus();
    renderCards();
    renderRequests();
    forceCascade = false;
  }

  function openTab(next, push = true) {
    if (next === tab) return;
    if (push) {
      history = history.slice(0, historyIndex + 1);
      history.push(next);
      historyIndex = history.length - 1;
    }
    const wasWeb = tab === "web";
    tab = next;
    if (wasWeb !== (tab === "web")) loomOpen = mode === "work" && tab !== "web";
    render();
  }

  function submit(kind, text) {
    if (kind === "go") {
      webAddress = text || prompts.go;
      openTab("web");
      renderBrowser();
      return;
    }
    const accepted = state === "ready" && (stage === "models" || kind === "drop");
    requests.push({ kind, accepted, label: kind[0].toUpperCase() + kind.slice(1) + " · " + text });
    lastRequest = (kind === "drop" ? "Drop" : kind === "do" ? "Do" : "Teach") + (accepted ? " accepted" : " queued here");
    if (kind === "voice") lastRequest = accepted ? "Listen accepted" : "Listen queued here";
    renderRequests();
    // Every request answers back within 100 ms: the receipt rises and the star notices.
    play($("queue-label"), [{ opacity: 0, transform: "translateY(8px) scale(.96)" }, { opacity: 1, transform: "none" }], { duration: themeTime("--dur-base"), easing: "--spring-pop" });
    acknowledge();
  }

  function workAccepted() {
    let changed = false;
    for (const request of requests) {
      if (request.accepted || (request.kind !== "drop" && stage !== "models")) continue;
      request.accepted = true;
      changed = true;
      if (request.kind === "voice") listening = true;
    }
    if (requests.length && requests.at(-1).accepted) lastRequest = "Latest request accepted";
    return changed;
  }

  function cue(value) {
    delete frame.dataset.cue;
    if (!value) return;
    // Start a fresh CSS animation even if Replay is pressed twice in a row.
    void frame.offsetWidth;
    frame.dataset.cue = value;
  }

  // The launch moment: the star drops in, notices you and waves. Still keeps the wave as an expression only.
  function launch() {
    for (const mark of marks) mark.getAnimations().forEach((animation) => animation.cancel());
    if (tab === "web") { starScript("idle"); return; }
    play(visibleMark(), [{ opacity: 0, transform: "translateY(-30px) scale(.55)" }, { opacity: 1, transform: "none" }],
      { duration: themeTime("--dur-slow") + 160, easing: "--spring-bouncy" });
    starScript(160, "notice", "wave", restPose());
  }

  function celebrateReady() {
    const mark = visibleMark();
    if (M && tab !== "web") M.burst(mark, mark.offsetWidth / 2, mark.offsetHeight / 2, "ring", 170);
    starScript("present", restPose());
  }

  function stopRun() {
    clearTimeout(replayTimer);
    playing = false;
  }

  function setState(next, { startBreath = false } = {}) {
    for (const timer of serviceTimers) clearTimeout(timer);
    serviceTimers = [];
    const previous = state;
    state = next;
    if (next !== "ready") listening = false;
    if (playing && next === "failed") stopRun();
    else if (!playing) startedAt = performance.now() - elapsedAt[next] * 1000;

    if (next === "cold") {
      hasCaptured = useSavedView;
      wasLive = false;
      pending.clear();
      stage = "starting";
      forceCascade = true;
      readyAfter = 0;
    } else if (next === "snapshot" || next === "degraded" || next === "failed") {
      // No private cache is fabricated on a cold connection that failed before a snapshot.
      if (next === "snapshot" && useSavedView) hasCaptured = true;
    }
    if (next === "ready") {
      hasCaptured = true;
      const pageInUse = hold || performance.now() - lastScroll < themeTime("--dur-halo")
        || $("magican-page").contains(document.activeElement);
      if (tab !== "web" && pageInUse) pending.add(feedTab());
      wasLive = true;
      stage = "api";
      workAccepted();
      serviceTimers = [
        setTimeout(() => { stage = "memory"; renderLoom(); renderNarration(); }, themeTime("--dur-base")),
        setTimeout(() => {
          stage = "models";
          readyAfter = (performance.now() - startedAt) / 1000;
          const accepted = workAccepted();
          renderStatus();
          renderRequests();
          // Queued requests are accepted: a small win on paper.
          starScript(accepted ? "present" : "idle", "idle");
        }, themeTime("--dur-halo")),
      ];
    }

    render();
    if (next === "cold") launch();
    else if (next === "ready" && previous !== "ready") celebrateReady();
    else if (next === "degraded") starScript("shrug", "think");
    else if (next === "failed") starScript("shrug", "idle");
    else if (next !== previous || startBreath) starScript(next === "connecting" ? 300 : 0, restPose());
    if (next === "connecting" && (previous !== "connecting" || startBreath)) cue("breath");
    else if (next === "ready" && !["ready", "degraded"].includes(previous)) cue("ready");
    else if (next !== "snapshot" || previous !== "connecting") cue("");
  }

  function replay() {
    stopRun();
    playing = true;
    startedAt = performance.now();
    let step = 0;
    const seconds = [
      themeTime("--dur-launch") + 600, themeTime("--dur-launch"), themeTime("--dur-halo"),
      2 * themeTime("--dur-halo") + 400, themeTime("--dur-halo") + 400,
    ];
    function advance() {
      setState(keys[step]);
      if (step < seconds.length) replayTimer = setTimeout(advance, seconds[step++]);
    }
    advance();
  }

  function retry() {
    stopRun();
    const saved = hasCaptured;
    acknowledge();
    setState("connecting", { startBreath: true });
    replayTimer = setTimeout(() => {
      if (saved) setState("snapshot");
      replayTimer = setTimeout(() => setState("ready"), themeTime("--dur-halo"));
    }, themeTime("--dur-launch"));
    if (orbOpen && option === "orb") $("orb-toggle").focus();
    else if (loomOpen && option === "loom") $("loom-toggle").focus();
    else document.querySelector(".topbar .tab.active").focus();
  }

  /* ---------------------------------------------------------------- tilt and light on feed cards */
  // Playful paper only: work cards tilt toward the cursor and catch the light in Full. Calm keeps the light.
  $("work-cards").addEventListener("pointermove", (event) => {
    const card = event.target.closest(".post");
    if (!card || level() === "still") return;
    const box = card.getBoundingClientRect();
    const px = (event.clientX - box.left) / box.width;
    const py = (event.clientY - box.top) / box.height;
    card.style.setProperty("--mx", (px * 100).toFixed(1) + "%");
    card.style.setProperty("--my", (py * 100).toFixed(1) + "%");
    card.style.transform = level() === "full" ? `perspective(900px) rotateX(${((0.5 - py) * 5).toFixed(2)}deg) rotateY(${((px - 0.5) * 6).toFixed(2)}deg)` : "";
  });
  $("work-cards").addEventListener("pointerout", (event) => {
    const card = event.target.closest(".post");
    if (card && !card.contains(event.relatedTarget)) card.style.transform = "";
  });

  /* ---------------------------------------------------------------- motion setting (review control) */
  function paintMotion() {
    for (const button of all("[data-motion-level]")) button.setAttribute("aria-pressed", String(button.dataset.motionLevel === level()));
  }
  all("[data-motion-level]").forEach((button) => button.addEventListener("click", () => { if (M) M.setLevel(button.dataset.motionLevel); }));
  if (M) M.onLevel(() => { paintMotion(); renderStatus(); });
  paintMotion();

  /* ---------------------------------------------------------------- ambient layer behind Magican paper */
  // One ambient layer per window, behind the feed only. Never behind the web page. Off in Calm and Still.
  if (M) M.ambient($("magican-page"), 7);

  all("[data-option]").forEach((button) => button.addEventListener("click", () => {
    option = button.dataset.option;
    render();
    cue(state === "ready" ? "ready" : ["connecting", "snapshot"].includes(state) ? "breath" : "");
  }));
  all("[data-mode]").forEach((button) => button.addEventListener("click", () => {
    if (mode === button.dataset.mode) return;
    mode = button.dataset.mode;
    if (tab !== "web") openTab("home");
    loomOpen = mode === "work" && tab !== "web";
    render();
    starScript("notice", restPose());
  }));
  all("[data-jump]").forEach((button) => button.addEventListener("click", () => {
    stopRun();
    setState(button.dataset.jump, { startBreath: true });
  }));
  all("[data-tab]").forEach((button) => button.addEventListener("click", () => openTab(button.dataset.tab)));
  all("[data-verb]").forEach((button) => button.addEventListener("click", () => {
    verb = button.dataset.verb;
    renderBrowser();
    $("sentence").focus();
  }));
  all("[data-prompt]").forEach((button) => button.addEventListener("click", () => {
    verb = button.dataset.prompt;
    submit(verb, prompts[verb]);
    renderBrowser();
  }));
  all("[data-retry]").forEach((button) => button.addEventListener("click", retry));
  all("[data-browse]").forEach((button) => button.addEventListener("click", () => openTab("web")));
  all("[data-new]").forEach((button) => button.addEventListener("click", () => {
    pending.delete(feedTab());
    hold = false;
    render();
    $("hold").focus();
  }));
  $("magican-page").addEventListener("scroll", () => { lastScroll = performance.now(); });
  $("magican-page").addEventListener("click", (event) => {
    const dropAction = event.target.closest("[data-drop-action]");
    if (!dropAction) return;
    const action = hasCaptured ? drops[Number(dropAction.dataset.dropAction)][4] : "New Tab";
    submit("drop", action);
  });
  $("omniform").addEventListener("submit", (event) => {
    event.preventDefault();
    const text = $("sentence").value.trim();
    if (text || verb === "go") {
      submit(verb, text);
      $("sentence").value = "";
    }
  });
  $("quick-drop").addEventListener("click", () => submit("drop", tab === "web" ? "Fieldnotes · Kyoto" : "Current page"));
  $("loom-toggle").addEventListener("click", () => { loomOpen = !loomOpen; renderLoom(); renderStatus(); });
  $("orb-toggle").addEventListener("click", () => { orbOpen = !orbOpen; renderStatus(); });
  $("queue-toggle").addEventListener("click", () => { queueOpen = !queueOpen; renderRequests(); });
  $("search").addEventListener("input", renderLoom);
  $("listen").addEventListener("click", () => {
    if (state !== "ready" || stage !== "models") submit("voice", "Listen to Drops");
    else {
      listening = !listening;
      renderStatus();
    }
  });
  $("back").addEventListener("click", () => openTab(history[--historyIndex], false));
  $("forward").addEventListener("click", () => openTab(history[++historyIndex], false));
  $("replay").addEventListener("click", replay);
  $("pause").addEventListener("click", () => {
    stopRun();
    for (const timer of serviceTimers) clearTimeout(timer);
    serviceTimers = [];
    cue("");
    for (const mark of marks) mark.getAnimations().forEach((animation) => animation.cancel());
    renderStatus();
    $("replay").focus();
  });
  $("saved-view").addEventListener("click", () => {
    useSavedView = !useSavedView;
    stopRun();
    setState("cold");
  });
  $("hold").addEventListener("click", () => {
    hold = !hold;
    if (!hold) pending.delete(feedTab());
    render();
  });
  render();
  starScript(restPose());
})();
