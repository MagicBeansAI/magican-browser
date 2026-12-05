/* Browser and Magican chrome for the file-based designs. Page scripts supply their
   scene content and behavior. This file owns placement, stable entries and slot IDs. */
const MagicanShellFrame = (() => {
  "use strict";
  const { slots } = MagicanShellRegistry;
  const key = (slot, attrs = "") => {
    if (!Object.hasOwn(slots, slot)) throw new Error("Unknown shell slot " + slot);
    return `data-slot="${slot}"${attrs ? " " + attrs : ""}`;
  };
  const box = (slot, html = "", attrs = "", tag = "div") => `<${tag} ${key(slot, attrs)}>${html}</${tag}>`;
  const lights = box("title.window", "<i></i><i></i><i></i>", 'class="lights" aria-hidden="true"');
  const verbs = (tag, attr) => ["Go", "Do", "Teach"].map((label, index) => {
    const verb = label.toLowerCase();
    const attrs = tag === "button" ? ' type="button"' : index ? ` class="${verb}"` : "";
    return `<${tag}${attrs} data-${attr}="${verb}">${label}</${tag}>`;
  }).join("");
  const direction = (label, glyph, attrs = "") => `<button type="button" class="navbtn" aria-label="${label}" ${attrs}>${glyph}</button>`;
  const tabAdd = (attrs) => box("title.add", "+", `type="button" class="newtab" aria-label="Open a new tab" ${attrs}`, "button");
  const entry = (id, label, slot, mark, attrs = "") => box(slot,
    `<span class="${mark}" aria-hidden="true">${mark === "mglogo" ? "M" : ""}</span><span class="lbl">${label}</span>`,
    `id="${id}" type="button" class="mbtn" ${attrs}`, "button");
  const doors = (id, control, attrs = "") => entry(id, "Doors", "command.workspace", "orb-mark",
    `aria-label="Magican Doors" aria-controls="${control}" aria-expanded="false" ${attrs}`);
  const thread = () => entry("threadBtn", "Thread", "command.context", "mglogo", 'aria-controls="thread" aria-expanded="false"');
  const circle = () => box("title.context", `<span class="circle-label">Circle</span>
    <button class="faces" id="faces" type="button" aria-label="Your circle of peers">
      <span class="face me">GD<span class="on"></span></span>
      <span class="face mini">MM<span class="on"></span></span>
      <span class="face pri">PR<span class="on sleep"></span></span>
    </button>`, 'class="circle" hidden');
  const mic = () => box("command.mic", "●", 'type="button" class="mic" id="mic" aria-label="Simulate holding the mic to talk" title="Hold to talk · Left Option on Mac"', "button");

  // These declarations explain page-specific differences. The layout below consumes
  // their hooks with the same title, command, status, body and history slots.
  const variants = {
    study4: {
      titleIntent: true, circle: true, address: "illustrated", wheel: true, capture: true, tape: "review",
      loom: "rooms, lanes and apps", thread: true, overlay: true,
      overrides: [
        ["show", "circle", "The peer fixture enables Circle only on the Circle scene."],
        ["move", "tabs", "The left-tab preference moves tabs and their purpose/state badges together."],
        ["move", "verbs", "The Study 4 layout selector demonstrates title, omnibar and inferred intent."],
        ["hide", "mic", "The original scenario has no browser mic fixture; One app shows system voice."]
      ]
    },
    lite: {
      address: "drop", wheel: true, tape: "reel", doorsSheet: true,
      overrides: [
        ["hide", "circle", "The face cluster has no peer workflow on this page."],
        ["hide", "thread-trigger", "Chats remain under Doors in this study; it has no bound Thread implementation."],
        ["show", "verbs", "Compact verbs keep the active intent visible in Lite."],
        ["show", "wheel", "An active run and a guarded submit need visible input authority."]
      ]
    },
    startup: {
      address: "submit", loom: "workspace", receipt: true, edge: true,
      overrides: [
        ["hide", "circle", "An owner avatar is not peer discovery."],
        ["hide", "thread-trigger", "This study compares startup in Home, Drops and regular browsing."],
        ["move", "drop-page", "Page capture sits in Doors; the toolbar entry stays stable."],
        ["hide", "mic", "The Orb fixture shows voice readiness for this startup study."]
      ]
    }
  };

  function command(profile) {
    const interactive = profile.address !== "illustrated";
    const selector = box("command.intent", verbs(interactive ? "button" : "span", interactive ? "verb" : "v"),
      'class="verbs" id="verbs" role="group" aria-label="Go, Do, Teach"');
    if (!interactive) return `<div class="omni" id="omni">${selector}
      <span class="infer" id="infer"></span>${box("command.address", "", 'class="url" id="url"')}
      ${box("command.feedback", "", 'class="omni-chip" id="omniChip"', "span")}</div>`;
    const field = '<input id="sentence" type="text" aria-label="Magican omnibar" autocomplete="off">';
    if (profile.address === "submit") return `<form class="omni" id="omniform">${selector}
      ${box("command.address", field, 'class="url"', "label")}
      ${box("command.feedback", "Go", 'class="omni-chip" type="submit" id="send"', "button")}</form>`;
    return `<div class="omni" id="omni">${selector}
      ${box("command.address", field, 'class="url" id="omniform"', "form")}
      ${box("command.feedback", "", 'class="omni-chip echo" id="omniChip" hidden', "span")}${mic()}</div>`;
  }

  function wheel(profile) {
    const illustrated = profile.address === "illustrated";
    const you = illustrated ? 'data-who="you"' : 'data-action="takeover" id="wheelYou"';
    const agent = illustrated ? 'data-who="agent"' : 'data-action="resume"';
    return box("status.wheel", `<div class="msg" id="wheelmsg"></div>
      <div class="wheel" id="wheelctl" data-held="agent" role="group" aria-label="Who holds the wheel">
        <span class="knob" aria-hidden="true"></span>
        <button type="button" ${you}>YOU</button>
        <button type="button" ${agent} id="wheelAgent">MAGICAN</button>
      </div>`, 'class="strip" id="wheelbar"');
  }

  function tape(profile) {
    const reviewing = profile.tape === "review";
    const rules = reviewing ? '<button class="btn" id="branchBtn">⑂ Branch from here</button><button class="btn primary" id="keepBtn">Keep as routine</button>' : "";
    const title = reviewing ? "Tape · Collect November invoices" : "";
    return box("bottom.tape", `<div class="tape-head"><span class="t" id="tapeTitle">${title}</span><span class="cap" id="tapecap"></span>${rules}</div>
      <div class="reel" id="reel" role="group" aria-label="Tape steps"></div>`, 'class="tape" id="tapebar"');
  }

  function desktop(profileId, content = {}) {
    const profile = variants[profileId];
    if (!profile) throw new Error("Unknown shell profile " + profileId);
    const illustrated = profile.address === "illustrated";
    const submitted = profile.address === "submit";
    const navBack = submitted ? 'id="back"' : illustrated ? "" : 'data-action="back"';
    const navForward = submitted ? 'id="forward"' : illustrated ? "" : 'data-action="forward"';
    const newTabAttrs = submitted ? 'data-tab="home"' : illustrated ? 'id="newtab"' : 'data-action="home"';
    const doorsId = submitted ? "loom-toggle" : illustrated ? "doorsButton" : "orbButton";
    const doorsAttrs = !submitted && !illustrated ? 'data-action="doors"' : "";
    const loom = box("left.rail", content.loom, `class="loom" id="loom" aria-label="Loom${illustrated ? ": rooms, lanes and apps" : ""}"${submitted ? " inert" : illustrated ? "" : " hidden"}`, "aside");
    const stage = box("stage.content", content.stage, 'class="stage" id="stage" aria-label="Browser page"', "section");
    return `<div class="topbar" id="topbar">${lights}
      ${profile.titleIntent ? box("title.intent", verbs("span", "v"), 'class="modesw" id="modesw" aria-label="Go, Do, Teach"') : ""}
      ${box("title.tabs", content.tabs, 'class="tabs" id="tabs" aria-label="Browser tabs"')}
      ${tabAdd(newTabAttrs)}${profile.circle ? circle() : ""}</div>
      <div class="navbar" id="navbar">
        <div class="shell-flow" ${key("command.navigation")}>${direction(illustrated || submitted ? "Back" : "Previous scene", "←", navBack)}
          ${direction(illustrated || submitted ? "Forward" : "Next scene", "→", navForward)}${illustrated ? direction("Reload", "↻") : ""}</div>
        ${command(profile)}
        ${doors(doorsId, profile.doorsSheet ? "doors" : "loom", doorsAttrs)}
        ${profile.thread ? thread() : ""}
      </div>
      ${profile.wheel ? wheel(profile) : ""}
      ${profile.capture ? box("status.capture", `<span class="recdot"></span>
        <div class="msg"><b>Listening · Weekly finance sync</b><span>this tab's audio only · notes go to the thread, then to Notes</span></div>
        <button class="sbtn">Pause</button><button class="sbtn">Stop</button>`, 'class="strip rec" id="capbar"') : ""}
      ${profile.receipt ? box("overlay.receipt", content.receipt, 'class="request-strip" aria-label="Request receipt"') : ""}
      <div class="body">${loom}${stage}
        ${profile.thread ? box("right.context", "", 'class="thread" id="thread" aria-label="Thread"', "aside") : ""}
        ${profile.doorsSheet ? box("right.workspace", "", 'class="doors" id="doors" aria-label="Magican doors" hidden', "aside") : ""}
        ${profile.edge ? box("edge.presence", '<span class="orb-mark" aria-hidden="true"></span>',
          'class="ear" id="orb-toggle" type="button" aria-controls="orb-panel" aria-expanded="false" aria-label="Toggle Orb"', "button") +
          box("edge.drawer", content.drawer, 'class="orb-panel" id="orb-panel" aria-label="Orb" hidden', "aside") : ""}
      </div>
      ${profile.tape ? tape(profile) : ""}
      ${profile.overlay ? box("overlay.context", "", 'id="overlay"') : ""}`;
  }

  function mountDesktop(root, profileId) {
    const fragments = [...root.querySelectorAll("template[data-shell-content]")];
    const content = Object.fromEntries(fragments.map(node => [node.dataset.shellContent, node.innerHTML]));
    root.innerHTML = desktop(profileId, content);
    root.dataset.shellProfile = profileId;
  }

  function setupChrome() {
    const address = '<svg fill="none" stroke="currentColor" stroke-width="1.65"><use href="#back"/></svg>' +
      '<svg fill="none" stroke="currentColor" stroke-width="1.65"><use href="#arrow"/></svg>' +
      '<code id="address">magican://welcome</code>';
    return `<div class="tabstrip">${box("title.window", "<i></i><i></i><i></i>", 'class="traffic"', "span")}
      ${box("title.tabs", '<i></i><span id="tab-name">Welcome to Magican</span>', 'class="tab"')}</div>
      ${box("command.address", address, 'class="address"')}`;
  }

  function setupWindow() {
    const mark = '<img src="brand/mark-onboarding-star.svg" alt="">Magican';
    return `${box("setup.title", mark, 'class="window-title" id="welcome-window"')}
      <div class="chrome" id="browser-chrome" aria-hidden="true" hidden>${setupChrome()}</div>
      ${box("setup.title", "", 'class="steps" id="steps" aria-label="Setup progress"', "ol")}
      ${box("stage.content", "", 'class="stage" id="stage"')}
      ${box("setup.navigation", "", 'class="foot" id="flow-footer"', "footer")}`;
  }

  // Reference and motion panels show only the roles relevant to a specimen.
  // Compact desktop uses the same tab and command slots with a smaller frame.
  function mountCompact(root, overrides) {
    const oldTabs = root.querySelector(":scope > .tabs");
    const oldBar = root.querySelector(":scope > .abar");
    const field = oldBar.querySelector("form, .wbar");
    const door = oldBar.querySelector("#bhOrb");
    const brand = oldBar.querySelector(".appic");
    const columns = [
      brand ? box("command.leading", brand.outerHTML, 'class="shell-flow"') : "",
      box("command.address", field.outerHTML, 'class="shell-flow"'),
      door ? doors(door.id, "bhDk", 'data-n="orb"') : ""
    ].join("");
    oldTabs.outerHTML = box("title.tabs", oldTabs.innerHTML, `class="tabs" id="${oldTabs.id}"`);
    oldBar.outerHTML = `<div class="abar">${columns}</div>`;
    root.dataset.shellProfile = "compact-reference";
    attach(root, overrides);
  }

  function sampleMarkup(html, mapping) {
    const template = document.createElement("template");
    template.innerHTML = html;
    attach(template.content, mapping);
    return template.innerHTML;
  }

  function handset(root, html, os, mapping) {
    root.innerHTML = sampleMarkup(html, {
      "handset.status": ".sb, .stat",
      "stage.content": ".main, .aview, .fview",
      "handset.navigation": ".dock, .chrome",
      "handset.tabs": '[data-act="tabs"], .ctab',
      "handset.activity": ".runpill, .ml-activity",
      "command.context": '[data-act="thread"]',
      "command.intent": ".dial, .segb",
      "command.address": ".dom, .sbar, .omni, .ml-address",
      "command.mic": "[data-talk], [data-lite-hold]",
      ...mapping
    });
    root.dataset.shellProfile = os;
  }

  // Isolated chrome examples and platform adaptations keep their scene-authored
  // children. These helpers mount them using the same registered slots.
  function attach(root, mapping) {
    for (const [slot, selector] of Object.entries(mapping)) {
      key(slot);
      for (const node of root.querySelectorAll(selector)) node.dataset.slot = slot;
    }
  }

  return { variants, key, box, desktop, mountDesktop, setupWindow, mountCompact, sampleMarkup, handset, attach };
})();
