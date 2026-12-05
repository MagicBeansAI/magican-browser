// Sample data and the startup clock for the design comparison.
(() => {
  const $ = (id) => document.getElementById(id);
  const all = (selector) => [...document.querySelectorAll(selector)];
  const count = (n, singular, plural) => n + " " + (n === 1 ? singular : plural);
  const frame = $("win");
  const keys = ["cold", "connecting", "snapshot", "ready", "degraded", "failed"];
  const descriptions = {
    cold: "Cold · The New Tab mark plays once. The feed is visible and Go is already available.",
    connecting: "Connecting · The engine is starting. The pane is usable and requests receive a queue receipt.",
    snapshot: "Snapshot · This profile’s saved Feed, Drops and conversations are visible. Agent presence is still unconfirmed.",
    ready: "Ready · Live Feed and Crew are attached. Search and voice become available as their services warm.",
    degraded: "Degraded · The engine is recovering. The browser keeps browsing and Magican keeps the last confirmed view.",
    failed: "Failed · Restart attempts are exhausted. Only an open Magican surface offers Retry.",
  };
  const previews = {
    feed: "Feed first · The status by the mark breathes once.",
    loom: "Crew check-in · The Loom presence light breathes once, including on the folded rail.",
    orb: "Orb only · The notch halo breathes once, including when a normal tab is open.",
  };
  const themeTime = (token) => parseFloat(getComputedStyle(frame).getPropertyValue(token));
  const motion = matchMedia("(prefers-reduced-motion: reduce)");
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
  const pending = new Set();
  const marks = [$("work-mark"), $("drop-mark")];
  for (const mark of marks) MagicanLaunchMark.buildLogo(mark, (host, html) => { host.innerHTML = html; });

  function feedTab() {
    return tab === "drops" || (tab === "home" && mode === "lite") ? "drops" : "work";
  }

  function useCards(id, revision, html) {
    const host = $(id);
    if (host.dataset.revision === revision) return;
    host.innerHTML = html;
    host.dataset.revision = revision;
  }

  function renderCards() {
    const source = hasCaptured ? (wasLive ? "updated" : "saved") : "starter";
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
    useCards("work-cards", [source, option, workLive, pending.has("work")].join(), cards.join(""));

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
        '<button type="button" class="paper-btn primary" data-drop-action="' + i + '">' + action + '</button></div></div></article>';
    });
    useCards("drop-cards", [source, option, dropsLive, pending.has("drops")].join(), rendered.join(""));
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
      '<p class="search-origin">Crew appears once connected.</p>');
    const lanes = live ? [MagicanStudy4.L.sleuth] : [];
    useCards("startup-lanes", [live, loomOpen].join(), lanes.map(item => MagicanStudy4.lane(item, loomOpen)).join("") ||
      '<p class="search-origin">Run status appears when confirmed.</p>');
    const query = $("search").value.trim().toLowerCase();
    const matches = hasCaptured ? conversations.filter(([title]) => title.toLowerCase().includes(query)) : [];
    $("search-origin").textContent = live && stage !== "api" ? "Memory index online" : hasCaptured ? "Searching saved conversations" : "No saved conversations on this device";
    useCards("conversations", [hasCaptured, query].join(), matches.map(([title, time]) =>
      '<li class="conv"><span class="ct">' + title + '</span><span class="cm">' + time + '</span></li>').join("") ||
      (query && hasCaptured ? '<li class="conv">No matches</li>' : ""));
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
    $("web-page").hidden = tab !== "web";
    $("magican-page").hidden = tab === "web";
    $("work-feed").hidden = feedTab() !== "work";
    $("drop-feed").hidden = feedTab() !== "drops";
  }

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
    for (const button of all(".choice-group button")) {
      button.setAttribute("aria-pressed", String(button.dataset.option === option || button.dataset.mode === mode));
    }
    for (const button of all("[data-jump]")) {
      if (button.dataset.jump === state) button.setAttribute("aria-current", "step");
      else button.removeAttribute("aria-current");
    }
    $("motion-caption").textContent = previews[option] +
      " Launch mark 1,000 ms (original score). Breath 1,600 ms (ease-in-out). Ready 520 ms (settle).";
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
    $("feed-subtitle").textContent = option === "feed" ? readiness[state] : "magican://home";
    $("feed-subtitle").classList.toggle("startup-cue", option === "feed");
    $("drop-count").textContent = option === "feed" ? readiness[state]
      : live && !pending.has("drops") ? "Live" : hasCaptured ? "Saved" : "On this device";
    $("drop-count").classList.toggle("startup-cue", option === "feed");
    $("work-source").textContent = live && !pending.has("work") ? "Live feed"
      : !hasCaptured ? "On this device" : option === "orb" ? "From last session · 09:41"
      : option === "loom" ? "Saved activity" : "Last saved at 09:41";
    $("cooking").textContent = live && !pending.has("drops") ? "Cooking · IELTS leads"
      : hasCaptured ? "Last seen · IELTS leads" : "Reviewed results appear here";
    $("work-feed").querySelector("[data-new]").hidden = !pending.has("work");
    $("drop-feed").querySelector("[data-new]").hidden = !pending.has("drops");
    const failed = state === "failed";
    const loomRecovery = failed && option === "loom" && loomOpen;
    const orbRecovery = failed && option === "orb" && orbOpen;
    const feedRecovery = failed && !loomRecovery && !orbRecovery;
    $("loom-recovery").hidden = !loomRecovery;
    $("orb-recovery").hidden = !orbRecovery;
    $("work-recovery").hidden = !feedRecovery || feedTab() !== "work";
    $("drop-recovery").hidden = !feedRecovery || feedTab() !== "drops";
  }

  function renderRequests() {
    const queued = requests.filter((request) => !request.accepted).length;
    const accepted = requests.length - queued;
    const receipt = [queued ? count(queued, "queued request", "queued requests") : "", accepted ? accepted + " accepted" : ""].filter(Boolean).join(" · ");
    const latest = requests.at(-1);
    $("queue-label").textContent = !latest ? "" : option === "feed" ? latest.label + (latest.accepted ? " · Accepted" : " · Queued")
      : option === "loom" ? receipt : lastRequest || receipt;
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
  }

  function workAccepted() {
    for (const request of requests) {
      if (request.accepted || (request.kind !== "drop" && stage !== "models")) continue;
      request.accepted = true;
      if (request.kind === "voice") listening = true;
    }
    if (requests.length && requests.at(-1).accepted) lastRequest = "Latest request accepted";
  }

  function cue(value) {
    delete frame.dataset.motion;
    if (!value) return;
    // Start a fresh CSS animation even if Replay is pressed twice in a row.
    void frame.offsetWidth;
    frame.dataset.motion = value;
  }

  function launch() {
    for (const mark of marks) {
      mark.getAnimations({ subtree: true }).forEach((animation) => animation.cancel());
    }
    if (motion.matches || tab === "web") return;
    const mark = marks[feedTab() === "work" ? 0 : 1];
    const settle = getComputedStyle(frame).getPropertyValue("--ease-settle").trim();
    MagicanLaunchMark.play(MagicanLaunchMark.parts(mark), mark.offsetWidth, {
      A: (element, frames, timing) => {
        const ease = timing.ease || "--ease-settle";
        const easing = ease.startsWith("--") ? getComputedStyle(frame).getPropertyValue(ease).trim() : ease;
        return element.animate(frames, { duration: timing.dur, delay: timing.delay || 0, fill: "both", easing: easing || settle });
      },
      at: (ms) => ms,
      ms: themeTime,
    });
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

    if (next === "cold") {
      hasCaptured = useSavedView;
      wasLive = false;
      pending.clear();
      stage = "starting";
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
        setTimeout(() => { stage = "memory"; renderLoom(); }, themeTime("--dur-base")),
        setTimeout(() => { stage = "models"; workAccepted(); renderStatus(); renderRequests(); }, themeTime("--dur-halo")),
      ];
    }

    render();
    if (next === "cold") launch();
    if (next === "connecting" && (previous !== "connecting" || startBreath)) cue("breath");
    else if (next === "ready" && !["ready", "degraded"].includes(previous)) cue("ready");
    else if (next !== "snapshot" || previous !== "connecting") cue("");
  }

  function replay() {
    stopRun();
    playing = true;
    let step = 0;
    const seconds = [
      themeTime("--dur-launch"), themeTime("--dur-launch"), themeTime("--dur-halo"),
      2 * themeTime("--dur-halo"), themeTime("--dur-halo"),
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
    setState("connecting", { startBreath: true });
    replayTimer = setTimeout(() => {
      if (saved) setState("snapshot");
      replayTimer = setTimeout(() => setState("ready"), themeTime("--dur-halo"));
    }, themeTime("--dur-launch"));
    if (orbOpen && option === "orb") $("orb-toggle").focus();
    else if (loomOpen && option === "loom") $("loom-toggle").focus();
    else document.querySelector(".topbar .tab.active").focus();
  }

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
    for (const mark of marks) mark.getAnimations({ subtree: true }).forEach((animation) => animation.cancel());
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
})();
