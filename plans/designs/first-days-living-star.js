(() => {
  "use strict";
  const $ = (selector, root = document) => root.querySelector(selector);
  const all = (selector, root = document) => Array.from(root.querySelectorAll(selector));
  const preview = $("#preview");
  const reducedMotion = matchMedia("(prefers-reduced-motion: reduce)");
  const stillMark = '<img src="brand/mark-onboarding-still.svg" alt="">';
  const prompts = {
    reminder: {
      say: "Remind me at 6 to call Mom", who: "Mira", title: "Call Mom at 6:00 pm",
      summary: "Ready to set one reminder for today at 6:00 pm.",
      result: ["Today · 6:00 pm", "Call Mom", "One reminder on this device."],
      yes: "Yes, set reminder", confirm: "Set a reminder for today", receipt: "Reminder set for today at 6:00 pm."
    },
    learn: {
      say: "Teach me how compound interest works", who: "Mira", title: "How compound interest works",
      summary: "A two-minute lesson with a small example.",
      result: ["₹1,000 at 10% a year", "₹1,100 after year one. ₹1,210 after year two.", "The second year earns ₹110 because interest is calculated on the new balance."]
    },
    gift: {
      say: "Find a farewell gift under ₹1,500", who: "Sleuth", title: "Three farewell gifts under ₹1,500",
      summary: "Three ideas for a colleague, with room for a handwritten note.",
      result: ["Gift shortlist", "Jasmine tea tin · ₹890", "Studio mug · ₹1,180 • Pocket notebook set · ₹740"],
      yes: "Yes, keep shortlist", confirm: "Keep the gift shortlist in Drops", receipt: "Shortlist kept in Drops."
    },
    trip: {
      say: "Plan a weekend trip to Pondicherry", who: "Sleuth", title: "A weekend in Pondicherry",
      summary: "A two-day outline you can adapt before choosing travel dates.",
      result: ["Weekend itinerary", "Saturday in White Town and along the promenade", "Sunday at the botanical garden and a long lunch before heading home."],
      yes: "Yes, keep itinerary", confirm: "Keep the itinerary in Drops", receipt: "Itinerary kept in Drops."
    },
    inbox: {
      say: "Check my inbox for anything urgent", who: "Vera", service: "google",
      title: "One email needs you today", summary: "Vera checked the sample inbox and found one time-sensitive message.",
      result: ["School office · Today, 10:04 am", "Pickup moved to 4:30 pm", "Please confirm today’s revised pickup time by 2:00 pm."],
      receipt: "Mailbox checked. No messages sent."
    },
    whatsapp: {
      say: "Tell me when Riya replies on WhatsApp", who: "Vera", service: "whatsapp",
      title: "Watch for Riya’s next reply", summary: "The sample chat with Riya is ready to watch.",
      result: ["Riya · Personal WhatsApp", "Notify me when Riya replies", "Watch this chat until her next reply."],
      yes: "Yes, watch for her reply", confirm: "Start watching the Riya chat", receipt: "Watching Riya’s chat. Stop it in Connections."
    },
    telegram: {
      say: "Message the team on Telegram", who: "Vera", service: "telegram",
      title: "Add a message for the team", summary: "The sample Team chat is selected. Add a message to review before sending.",
      result: ["Team · Personal Telegram", "What would you like to say?", "You’ll review the recipient and message before sending."],
      yes: "Yes, send to Team", confirm: "Send this message to Team", receipt: "Message sent to Team in this preview."
    }
  };
  const services = {
    google: {
      name: "Google Workspace", how: "Continue to Google",
      why: "Vera paused before checking your inbox. Sign in to check it now, or skip this Drop.",
      grant: "The managed Google profile may access Gmail, Drive, Calendar, Docs, Sheets, Tasks and Pub/Sub, plus basic account identity. Review the exact grant on Google. This Drop checks your selected inbox for urgent mail.",
      signIn: "Choose the mailbox you want checked and review the access on Google.",
      revoke: "Disconnect here, then remove Magican in your Google account’s connected apps to revoke its access."
    },
    whatsapp: {
      name: "personal WhatsApp", how: "Show WhatsApp QR",
      why: "Vera needs access to the Riya chat to watch for her reply.",
      grant: "Linking a device to your personal account with wu CLI can give it access to chats and contacts and let it act as you. This Drop asks for a separate yes to watch Riya’s chat.",
      signIn: "In WhatsApp on your phone, open Linked devices, tap Link a device and scan the QR.",
      revoke: "Disconnect here to stop watching, then remove the linked device in WhatsApp on your phone."
    },
    telegram: {
      name: "personal Telegram", how: "Show Telegram QR",
      why: "Vera needs to connect your personal Telegram account before you can choose the team chat.",
      grant: "The personal tgcli session can read chats and act as you. This Drop waits for you to write and approve the message before sending it to the team.",
      signIn: "In Telegram on your phone, open Settings → Devices → Link Desktop Device and scan the QR.",
      revoke: "Disconnect here, then end the session under Settings → Devices in Telegram."
    }
  };
  const groups = [
    ["Remember", ["reminder"]],
    ["Learn", ["learn"]],
    ["Find and plan", ["gift", "trip"]],
    ["Catch up and reach out", ["inbox", "whatsapp", "telegram"]]
  ];
  const chapterNames = {
    welcome: "End of onboarding", empty: "First Drops", reminder: "First Drop", yes: "Say yes",
    receipt: "Reminder set", google: "Google sign-in inside the Drop", signing: "Signing in",
    result: "Inbox result", abilities: "What I can do", connections: "Connections",
    "launch-two": "Launch 2", "launch-ten": "Launch 10"
  };
  const state = {
    mode: "lite", page: "welcome", panel: null, drops: [],
    accounts: {}, approval: null, draft: "", echo: "", listening: false,
    didBlink: false, previewFrame: null, replay: 0, idle: 0
  };
  const escape = (value) => String(value).replace(/[&<>"']/g, char =>
    ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[char]);
  const status = (value) => { $("#journey-status").textContent = value; };
  const press = (action, label, { id = "", primary = false, pressed } = {}) =>
    `<button type="button" class="paper-btn${primary ? " primary" : ""}" data-action="${action}"${id ? ` data-id="${id}"` : ""}${pressed === undefined ? "" : ` aria-pressed="${pressed}"`}>${label}</button>`;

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
    .story-mark { display: inline-block; flex: none; width: 74px; height: 74px; }
    .drop-name .story-mark { width: 22px; height: 22px; }
    .story-mark > * { display: block; width: 100%; height: 100%; }
    .story-mark .eyes { transform-box: fill-box; transform-origin: center; fill: var(--mg-ink); }
    .story-mark .lens { fill: var(--mg-card); stroke: var(--mg-ink); stroke-width: 3.1; }
    .story-mark .glint { fill: var(--mg-card); }
    .story-mark :is(.limbs,.bridge,.smile,.sheen) { fill: none; stroke: var(--mg-ink); stroke-linecap: round; stroke-width: 3.1; }
    .story-mark :is(.shadow,.mouth,.spark) { display: none; }
    .story-mark .cheeks { fill: var(--mg-coral); opacity: .65; }
    .story-mark .sheen { stroke: var(--mg-card); }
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
    .doors.first-days-sheet { width: min(300px, 40vw); }
    .first-days-sheet .door-list { margin-block: 10px; }
    .first-days-sheet .first-days-panel > .panel-head h3 { margin: 6px 0; }
    .first-days-work .first-days-room { padding: 16px 24px; }
    .first-days-room .first-days-panel { max-width: 694px; margin-inline: auto; }
    .first-days-qr { width: 84px; height: 84px; background: var(--mg-card); border-radius: 8px; }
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
      shell.innerHTML = MagicanShellFrame.setupWindow();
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
    preview.onload = () => {
      const doc = preview.contentDocument;
      const props = $("#win").style;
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
        $("#tabs", doc).innerHTML = key === "work" ?
          MagicanStudy4.tab({ t: "New tab", mg: true, d: "app", action: "drops" }, true) :
          `<button type="button" class="tab active" data-action="drops">${tabMark}<span class="t">New tab</span></button>`;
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
      doc.addEventListener("visibilitychange", armIdle);
      preview.hidden = false;
      render();
    };
    const appearance = document.documentElement.dataset.ui;
    preview.srcdoc = `<!doctype html><html lang="en" data-ui="${appearance}"${key === "welcome" ? ` data-theme="${appearance}"` : ""}>
      <head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
      <title>${key === "welcome" ? "End of onboarding" : `${state.mode} · Drops`}</title>
      ${source.links}<link rel="stylesheet" href="shell-frame.css"><link rel="stylesheet" href="launch-mark.css"><style>${source.styles}</style><link rel="stylesheet" href="shell-study4.css"><style>${extraStyles}${layoutCSS}</style>
      </head><body>${shell.outerHTML}</body></html>`;
  }

  // onboarding.html finish(): split, scope, facts and art-card.
  function welcomeBody() {
    const paths = [
      ["This Mac", "Downloads, appearance and permissions"],
      ["Workspace", "AI, connected tools, keys and credits"],
      ["Server", "What’s running and how to manage it"]
    ];
    const details = {
      "This Mac": ["Change how Magican looks, what it downloads and what it can access.", "Browser mode", state.mode === "lite" ? "Lite" : "Work", "Private memory", "Ready"],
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
    return `<article class="split"><div class="flow"><p class="overline">You’re set</p><h2 id="scene-title" tabindex="-1">Ready for what’s next.</h2>
      <p class="intro">Your new tab is ready. You can change your setup in Settings.</p>
      <div class="scope" role="group" aria-label="Settings sections">${paths.map(([name, detail]) =>
        `<button type="button" class="scope-row pill" data-action="setup-section" data-id="${name}" aria-pressed="${location === name}"><b>${name}</b><span>${detail}</span></button>`).join("")}</div>
      <div class="actions"><button type="button" class="btn" data-action="open-drops"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.65" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M5 12h14m-6-6 6 6-6 6"/></svg>Open a new tab</button></div></div>
      <div class="art mint"><span class="pointer-glow" aria-hidden="true"></span><div class="art-card">
      <svg class="motion-icon mint" viewBox="0 0 32 32" aria-hidden="true" fill="none" stroke="currentColor" stroke-width="1.65" stroke-linecap="round" stroke-linejoin="round">
        <g class="trails"><path d="M26 4v4m-2-2h4"/><circle cx="4.5" cy="24.5" r="1" fill="currentColor" stroke="none"/></g>
        <g class="ink"><svg x="6" y="6" width="20" height="20" viewBox="0 0 24 24">${glyph}</svg></g></svg><h3>${location === "Server" ? "Setup &amp; services" : location}</h3>
      <p>${copy}</p><dl class="facts"><div><dt>${first}</dt><dd>${firstValue}</dd></div><div><dt>${second}</dt><dd>${secondValue}</dd></div></dl></div></div></article>`;
  }

  // drop-lite.html dropToolbar(), dropFeed(), fixedFrame(), byline(), and approvalPane().
  function dropToolbar() {
    const waiting = state.drops.filter(drop => ["review", "needs_sign_in", "authenticating"].includes(drop.status)).length;
    const active = state.drops[0];
    const listen = active ? `${prompts[active.id].title}. ${prompts[active.id].summary}` : "You have no Drops yet. Say what you need.";
    return `<div class="drop-toolbar live-drops"><header class="drop-head">
      <div class="drop-head-row"><div class="drop-name">
        ${active ? `<span class="story-mark" aria-hidden="true">${stillMark}</span>` : ""}
        <h3>Drops</h3><span class="drop-count"><i></i>${waiting ? `${waiting} new` : active ? "All caught up" : "No Drops yet"}</span></div>
        <div class="drop-controls">${press("listen", state.listening ? "◖ Stop Listen" : "◖ Listen", { pressed: state.listening })}
          ${press("abilities", "What I can do")}</div></div>
        <div class="drop-meta">${state.listening ?
          `<span class="drop-live" role="status">${listen}</span>` :
          `<span class="drop-keys"><kbd>J</kbd><kbd>K</kbd> move <kbd>Y</kbd> yes <kbd>N</kbd> later</span>`}</div>
    </header></div>`;
  }

  function emptyFeed() {
    return `<section class="drop-unit sheetlet empty-drops" aria-label="Start a Drop">
      <button type="button" class="story-mark" data-action="star" aria-label="Say hello to the star">${$("#portrait").innerHTML}</button>
      <h4>Say what you need.</h4><p>Say one of these or type it in the omnibar.</p>
      <div class="first-days-prompt-list">${Object.entries(prompts).map(([id, prompt]) =>
        `<button type="button" class="paper-btn first-days-prompt" data-action="say" data-id="${id}">${prompt.say}</button>`).join("")}</div></section>`;
  }

  function dropFeed() {
    return `${dropToolbar()}<div class="stage-inner drop-stage" tabindex="0" role="region" aria-label="Live Drops feed">
      <div class="live-drops"><div class="drop-column"><div class="drop-stack" aria-label="Drops">
      ${state.drops.length ? state.drops.map((drop, index) =>
        `<div class="drop-unit${drop.id === "inbox" ? " inbox-drop" : ""}" data-drop="${index}">${fixedFrame(drop)}${approvalPane(drop)}</div>`).join("") :
        emptyFeed()}
      </div></div></div></div>`;
  }

  function accountState(service) { return state.accounts[service] || "needs_sign_in"; }

  function pendingConnection(drop) {
    const service = services[prompts[drop.id].service];
    const signing = drop.status === "authenticating";
    return `<div class="sheetlet"><p class="eyebrow">${signing ? "Signing in…" : "Needs sign-in"}</p>
      <h4>${service.name[0].toUpperCase() + service.name.slice(1)}</h4>
      <p>${signing ? service.signIn : service.grant}</p>
      ${signing && prompts[drop.id].service !== "google" ? qrExample() : ""}
      <details><summary>How to disconnect</summary><p>${service.revoke}</p></details></div>`;
  }

  function qrExample() {
    return '<svg class="first-days-qr" viewBox="0 0 42 42" role="img" aria-label="Illustrative QR placeholder"><rect x="5" y="5" width="10" height="10" fill="none" stroke="currentColor" stroke-width="3"/><rect x="27" y="5" width="10" height="10" fill="none" stroke="currentColor" stroke-width="3"/><rect x="5" y="27" width="10" height="10" fill="none" stroke="currentColor" stroke-width="3"/><path d="M21 5v5m0 5v6h6m-6 6v10h6v-6h10v6m-6-16h6" fill="none" stroke="currentColor" stroke-width="3"/></svg>';
  }

  function resultBody(drop) {
    const [label, title, detail] = prompts[drop.id].result;
    if (drop.id === "inbox") {
      // drop-lite.html inboxPreview(): the original message paper inside the Drop.
      return `<div class="drop-art inbox-art"><div class="inbox-paper"><span class="inbox-icon" aria-hidden="true">✉</span>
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
      return `<div class="sheetlet"><p class="eyebrow">${label}</p><label class="first-days-draft">Message to Team
        <textarea maxlength="300" data-message="${drop.id}" placeholder="Write a message…">${escape(drop.message || "")}</textarea></label><p>${detail}</p></div>`;
    }
    return `<div class="sheetlet"><p class="eyebrow">${label}</p><h4>${title}</h4><p>${detail}</p>
      ${drop.id === "telegram" && drop.message ? `<p>${escape(drop.message)}</p>` : ""}</div>`;
  }

  const byline = (agent, detail) => `<p class="byline"><span class="avatar"
    style="--avatar:${agent === "Vera" ? "#287260" : agent === "Sleuth" ? "#55418b" : "#a64057"}"
    aria-hidden="true">${agent[0]}</span><b>${agent}</b><span>${detail}</span></p>`;

  function fixedFrame(drop) {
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
    return `<article class="surface-frame" data-work="${id}"><header>
      ${byline(item.who, bylineDetail)}
      <h4>${title}</h4><p>${detail}</p></header>
      <div class="surface-middle">${pending ? pendingConnection(drop) : skipped ? "" : resultBody(drop)}</div>
      ${actions || note ? `<div class="decision"><div class="actions">${actions}</div>${reading}${note ? `<p class="status" role="status">${note}</p>` : ""}</div>` : ""}
    </article>`;
  }

  function approvalPane(drop) {
    if (state.approval !== drop.id) return "";
    const item = prompts[drop.id];
    return `<aside class="auth" aria-label="Review this decision"><b>Review this decision</b>
      <p>${item.confirm}${drop.id === "telegram" ? ` · “${escape(drop.message)}”` : ""}.</p>
      ${press("confirm", drop.id === "telegram" ? item.yes : "Confirm", { id: drop.id, primary: true })}
      ${press("cancel-confirm", "Cancel")}</aside>`;
  }

  // Native presentations of the Skills catalog and the ServiceAccountsPanel status list.
  function abilitiesBody() {
    return `<section class="first-days-panel" aria-label="What I can do">
      <header class="panel-head"><div><h3>What I can do</h3></div>${press("connections", "Connections")}</header>
      ${groups.map(([label, ids]) => `<section class="first-days-group"><h4>${label}</h4>
        ${ids.map(id => {
          const { say, service } = prompts[id];
          const capability = !service || accountState(service) === "connected" ? "Ready" : `Needs ${services[service].name}`;
          return `<div class="first-days-row"><b>${say}</b><span class="pill">${capability}</span>
            ${press("say", "Try this Drop", { id })}</div>`;
        }).join("")}</section>`).join("")}</section>`;
  }

  function connectionsBody() {
    const statusLabels = { connected: "Connected", needs_sign_in: "Needs sign-in", authenticating: "Signing in…" };
    return `<section class="first-days-panel" aria-label="Connections">
      <header class="panel-head"><div><h3>Connections</h3><p>Accounts available to Drops in this workspace.</p></div></header>
      <div class="first-days-group">${Object.entries(services).map(([id, service]) => {
        const account = accountState(id);
        const connected = account === "connected";
        const expanded = state.disconnect === id;
        return `<div class="first-days-row"><b>${id === "google" ? service.name : service.name.replace("personal ", "") + " · Personal"}</b>
          <span class="pill" data-status="${account}">${statusLabels[account]}</span>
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
      loom.innerHTML = MagicanStudy4.loom({
        open: !state.loomFolded, roomItems, activeRoom: panel || "drops",
        crew: [{ k: "M", n: "Mira", r: "your assistant" }],
        statuses: { M: ["Available", "var(--you-dim)", "var(--fg)"] },
        history, apps: [], foldAttributes: 'data-action="workspace"'
      });
      if (query) {
        const search = $(".conv.search input", loom);
        search.value = query;
        MagicanStudy4.filterConversations({ target: search });
      }
      if (panel) stage.innerHTML = `<div class="stage-inner first-days-room">${content}</div>`;
    } else {
      // Drop-Lite's Doors side sheet, in the same Chrome body grid as the Drops stage.
      const doors = $("#doors", doc);
      doors.classList.add("first-days-sheet");
      doors.setAttribute("aria-label", chapterNames[panel] || "Magican doors");
      doors.hidden = !panel;
      $("#orbButton", doc).setAttribute("aria-expanded", String(Boolean(panel)));
      if (panel) doors.innerHTML = `<div class="inline"><span class="orb-mark" aria-hidden="true"></span><b>Magican rooms</b></div>
        <nav class="door-list" aria-label="Rooms">
        <button type="button" data-action="abilities" aria-pressed="${panel === "abilities"}">What I can do</button>
        <button type="button" data-action="connections" aria-pressed="${panel === "connections"}">Connections</button>
        <button type="button" data-action="close-panel">Close</button></nav>
        <div class="door-copy">${content}</div>`;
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
      stage.innerHTML = welcomeBody();
    } else {
      stage.innerHTML = dropFeed();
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
      $(".empty-drops .story-mark", doc)?.addEventListener("pointerenter", react);
    }
    const target = (focus && $(focus, doc)) || all("[data-action]", doc).find(matchesPrevious);
    if (target) target.focus();
    resize();
    armIdle();
    if (state.launchMarkPending) {
      state.launchMarkPending = false;
      playLaunch();
    }
  }

  function show(focus) {
    const frame = state.page === "welcome" ? "welcome" : state.mode;
    if (state.previewFrame !== frame) setupFrame(frame);
    else render(focus);
  }

  function react(event) {
    if (reducedMotion.matches || state.panel || state.drops.length) return;
    const face = event.currentTarget.querySelector(".face");
    for (const animation of face.getAnimations()) animation.cancel();
    face.animate([{ transform: "translateY(0)" }, { transform: "translateY(-4px)" }, { transform: "translateY(0)" }],
      { duration: 280, easing: "ease-out" });
  }

  function armIdle() {
    clearTimeout(state.idle);
    const eyes = preview.contentDocument && $(".empty-drops .eyes", preview.contentDocument);
    if (!eyes || state.panel || state.didBlink || document.hidden || reducedMotion.matches) return;
    state.idle = setTimeout(() => {
      state.didBlink = true;
      eyes.animate([{ transform: "scaleY(1)" }, { transform: "scaleY(.15)" }, { transform: "scaleY(1)" }],
        { duration: 160, easing: "ease-in-out" });
    }, 12000);
  }

  function playLaunch() {
    const doc = preview.contentDocument;
    const host = doc && $(".drop-name .story-mark", doc);
    if (!host || reducedMotion.matches) return;
    const mark = doc.createElement("span");
    host.replaceChildren(mark);
    MagicanLaunchMark.buildLogo(mark, (node, html) => { node.innerHTML = html; });
    const token = name => getComputedStyle(document.documentElement).getPropertyValue(name).trim();
    const ms = name => Number.parseFloat(token(name));
    MagicanLaunchMark.play(MagicanLaunchMark.parts(mark), 22, {
      at: n => n * ms("--dur-launch") / 1000, ms,
      A: (node, frames, { dur, delay = 0, ease }) => node.animate(frames, {
        duration: dur, delay, fill: "both", easing: ease.startsWith("--") ? token(ease) : ease
      })
    });
    setTimeout(() => { if (mark.isConnected) host.innerHTML = stillMark; }, ms("--dur-launch"));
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

  function say(id) {
    const drop = addDrop(id);
    if (drop.status === "skipped" && prompts[id].service && !drop.note) drop.status = nextStatus(id);
    state.echo = prompts[id].say;
    state.draft = "";
    state.panel = null;
    state.approval = null;
    state.listening = false;
    if (prompts[id].service && !["done", "review", "skipped"].includes(drop.status))
      state.accounts[prompts[id].service] ||= "needs_sign_in";
    status(state.echo);
    show(".drop-stage");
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
    if (action === "star") { react({ currentTarget: button }); return; }
    stopReplay();
    switch (action) {
      case "setup-section": state.setupSection = id; show(); break;
      case "open-drops": go("empty"); break;
      case "drops":
      case "close-panel": state.panel = null; state.disconnect = null; status("Drops"); show(".drop-stage"); break;
      case "abilities":
      case "connections":
        state.panel = action;
        state.disconnect = null;
        status(chapterNames[action]);
        show(".first-days-panel button");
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
        status(action === "connect" ? "Signing in to " + services[prompts[id].service].name : "Connected · Drop resumed");
        show(action === "connect" ? "[data-action=authorize]" : ".drop-stage");
        break;
      case "skip":
        if (drop.status === "authenticating") setAccount(prompts[id].service, "needs_sign_in");
        drop.status = "skipped";
        drop.note = "";
        drop.voiceOpen = false;
        state.approval = null;
        status("Drop saved for later");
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
    else if (state.draft.trim()) status("This preview understands the seven sample requests in What I can do.");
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
    const focused = event.target.closest(".drop-unit") || cards.find(card => card.hasAttribute("aria-current")) || cards[0];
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
    if (chapter === "welcome") state.setupSection = "This Mac";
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
    state.didBlink = false;
    if (index >= steps.indexOf("reminder")) {
      const drop = addDrop("reminder");
      if (chapter === "yes") state.approval = "reminder";
      if (index >= steps.indexOf("receipt")) drop.status = "done";
      state.echo = prompts.reminder.say;
    }
    if (index >= steps.indexOf("google")) {
      const before = chapter === "google" || chapter === "signing";
      state.accounts.google = before ? (chapter === "google" ? "needs_sign_in" : "authenticating") : "connected";
      addDrop("inbox");
      state.echo = prompts.inbox.say;
    }
    state.launchMarkPending = chapter.startsWith("launch-");
    if (state.launchMarkPending) {
      state.echo = "";
      addDrop("learn");
      if (chapter === "launch-ten") {
        addDrop("trip").status = "done";
        addDrop("gift").status = "done";
      }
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
      ["welcome", 1700], ["empty", 2700], ["reminder", 2300], ["yes", 2000], ["receipt", 1300],
      ["google", 2900], ["signing", 2000], ["result", 2300], ["abilities", 2000],
      ["connections", 2000], ["launch-two", 2300], ["launch-ten", 0]
    ];
    function next(index) {
      const [chapter, delay] = script[index];
      go(chapter);
      if (delay) state.replay = setTimeout(() => next(index + 1), delay);
      else stopReplay();
    }
    next(0);
  }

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
