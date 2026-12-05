/* Interactive review of the static shell contract. This page composes design fixtures. */
(() => {
  "use strict";
  const { modes, slots, elements, screens, decisions, compose, pageOverrides, workspaceOverrides, workspaceStateOverrides } = MagicanShell;
  const $ = (selector, root = document) => root.querySelector(selector);
  const all = (selector, root = document) => [...root.querySelectorAll(selector)];
  MagicanShellFrame.mountReview($("#win"));
  const secure = value => String(value).replace(/[&<>"']/g, char =>
    ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[char]);
  const elementList = Object.values(elements);
  const slotNodes = new Map(all("[data-slot]").map(node => [node.dataset.slot, node]));
  const comparison = [
    "base", "s4-browse", "s4-circle", "lite-door", "startup-home", "startup-web",
    "first-empty", "first-rooms", "onboard-finish", "mobile-go"
  ];
  const state = { sceneId: "base", mode: "work", userState: "established", hidden: "", panel: null, verb: "go", lastCell: null };
  const workspace = MagicanWorkspace;
  const activity = Object.fromEntries(Object.keys(workspace.fixtures).map(key =>
    [key, { added: [], confirmed: new Set(), deferred: new Set() }]));
  const browser = { visits: [], index: 0, drafts: {}, openedReading: new Set(), breathStarted: null };
  const queues = { established: [], fresh: [] };
  const interaction = () => activity[state.userState];
  function activeModel(scene) {
    const model = workspace.workspace(scene, state.userState, interaction());
    return { ...model, queue: queues[model.browserProfile] };
  }
  const modeLetter = { lite: "L", work: "W", power: "P" };

  const action = (label, id, css = "", extra = "") =>
    `<button type="button" data-action="${id}"${css ? ` class="${css}"` : ""}${extra ? ` ${extra}` : ""}>${label}</button>`;
  const title = text => `<div class="lsect">${text}</div>`;
  const chip = text => `<span class="drv">${text}</span>`;
  const chosen = id => screens.find(scene => scene.id === id);
  const trial = view => view === "proposed" && state.hidden ?
    [{ id: state.hidden, op: "hide", test: true, reason: "Reviewer temporarily hides this element." }] : [];

  function stageTitle(scene, entries) {
    if (scene.audit) return [scene.label, scene.description];
    if (entries["setup-progress"].visible) return ["Ready to set up Magican", "Choose how to start and resume this setup later."];
    if (entries["submit-guard"].visible) return ["Oakfield course enquiry", "Review the form before it can be submitted."];
    if (entries["connection-ask"].visible) return ["Drops", "Check my inbox for anything urgent."];
    if (entries["drop-feed"].visible) return ["Drops", scene.id === "first-empty" ? "Say what you need." : "Reviewed work and questions waiting for you."];
    if (entries["work-feed"].visible) return ["Home", "Your workspace feed."];
    if (scene.id === "onboard-finish") return ["Ready for what’s next.", "Settings are available from the browser."];
    if (entries.wheel.visible || entries.tape.visible) return ["Northstar statements", "November · selected run"];
    if (entries["phone-dock"].visible) return ["Fieldnotes · Kyoto", "A quiet morning along the Higashiyama canal."];
    if (entries["system-menu"].visible && !entries.tabs.visible) return ["Magican outside the window", "Platform surface preview."];
    if (entries["system-live"].visible && !entries.tabs.visible) return ["A run on your phone", "Live status through platform surfaces."];
    if (scene.id === "base") return ["New tab", "Open a page or start with Magican."];
    return [scene.label, "The page remains in its own browser tab."];
  }

  const study = MagicanStudy4;
  const frame = MagicanShellFrame;
  const webScene = workspace.isWebScene;
  const foldedLoom = scene => webScene(scene) || ["s4-wheel", "s4-tape", "s4-capture", "s4-teach", "s4-tabs"].includes(scene.id);
  const renderTabs = (scene, entries, model) => workspace.browserTabs(scene, entries, model.browserProfile,
    browser.openedReading.has(model.browserProfile));

  function renderPart(entry, scene, entries, model) {
    const modesLabel = Object.entries(modes).map(([key, label]) =>
      action(label, "mode:" + key, "paper-btn", `aria-pressed="${state.mode === key}"`)).join(" ");
    switch (entry.id) {
      case "window-controls": return frame.lights;
      case "tabs": return renderTabs(scene, entries, model);
      case "new-tab": return action("+", "new-tab", "newtab", 'aria-label="New tab"');
      case "brand-tab": return "";
      case "purpose-chips": return "";
      case "tab-badges": return "";
      case "circle": return scene.source.startsWith("drop-lite.html") ? frame.liteCircle() : frame.circle(false);
      case "owner-avatar": return frame.owner();
      case "history": return frame.direction("Back", "←", `data-action="back"${browser.index === 0 ? " disabled" : ""}`) +
        frame.direction("Forward", "→", `data-action="forward"${browser.index === browser.visits.length - 1 ? " disabled" : ""}`) +
        frame.direction("Reload", "↻", 'data-action="reload"');
      case "verbs": return '<div class="verbs" role="group" aria-label="Go, Do, Teach">' +
        ["go", "do", "teach"].map(verb => action(verb[0].toUpperCase() + verb.slice(1),
          "verb:" + verb, state.verb === verb ? "on " + verb : verb, `aria-pressed="${state.verb === verb}"`)).join("") + "</div>";
      case "omnibar": return webScene(scene) && state.verb === "go" ?
        '<div class="url"><b>fieldnotes.example</b>/walks/kyoto</div>' :
        `<label class="url"><input id="address" aria-label="Omnibar" value="${secure(browser.drafts[state.verb] || "")}" placeholder="${state.verb === "go" ? "Type a URL, or tell Magican what to do" : state.verb === "do" ? "Describe a task" : "What should Tutor show you?"}" autocomplete="off" form="command"></label>`;
      case "echo": return `<span class="omni-chip">${state.verb === "go" ? webScene(scene) ? "Reader" : "New tab" : model.saved ? "↵ Queue" : "↵ Review"}</span>`;
      case "mic": return action("●", "mic", "mic", 'aria-label="Hold to talk"');
      case "doors": return frame.doors("review-doors", state.mode === "lite" ? "review-side" : "loom", 'data-action="doors"');
      case "thread-trigger": return frame.thread(webScene(scene) ? "Thread · this tab" : "Thread · new",
        `data-action="thread" aria-controls="review-thread" aria-expanded="${entries.thread.visible}"`);
      case "browser-menu": return action("⋯", "settings", "navbtn", 'aria-label="Browser menu"');
      case "drop-page": return workspace.dropPage();
      case "loom-trigger": return action("‹ Fold Loom", "doors", "paper-btn");
      case "wheel": return `<div class="strip show agent"><div class="msg"><b>Magican holds the wheel.</b><span>Downloading statements.</span></div>
        <div class="wheel" data-held="agent"><span class="knob"></span>${action("YOU", "wheel")}${action("MAGICAN", "wheel", "held")}</div></div>`;
      case "submit-guard": return '<div class="strip show needs"><div class="msg"><b>Submit held</b><span>Waiting on you</span></div>' + action("Review", "guard", "sbtn") + '</div>';
      case "capture": return '<div class="strip show rec"><span class="recdot"></span><div class="msg"><b>Listening · this tab</b></div>' +
        action("Pause", "capture", "sbtn") + action("Stop", "capture", "sbtn") + '</div>';
      case "receipt": {
        const last = model.queue.at(-1);
        if (!last) return "";
        const queued = model.queue.filter(request => request.status === "queued").length;
        return `<p class="workspace-receipt-strip" role="status"><b>${last.kind} ${last.status} here</b> · ${secure(last.title)}
          ${queued > Number(last.status === "queued") ? ` · ${queued} ${queued === 1 ? "request" : "requests"} queued` : ""}</p>`;
      }
      case "loom": return title("Loom");
      case "rooms":
      case "crew":
      case "lanes":
      case "conversations":
      case "apps": return "";
      case "page": {
        if (webScene(scene)) return study.kyoto(entries.thread.visible || entries["context-menu"].visible);
        if (entries["drop-feed"].visible || entries["work-feed"].visible) return "";
        const [heading, detail] = stageTitle(scene, entries);
        return `<div class="preview-page"><h3>${heading}</h3><p>${detail}</p></div>`;
      }
      case "feed-status": return workspace.isHome(scene) ? "" :
        model.readiness ? `<p class="nt-sub">${secure(model.readiness)}</p>` : "";
      case "launch-mark": return workspace.isHome(scene) ? "" : '<img src="brand/mark-onboarding-still.svg" alt="">';
      case "empty-star":
      case "empty-prompts":
      case "drop-review":
      case "listen": return "";
      case "drop-feed":
      case "work-feed": return workspace.feed(model, state.mode, interaction(), {
        listen: entries.listen, starters: entries["empty-prompts"].visible,
        star: entries["empty-star"].visible, mark: entries["launch-mark"].visible
      });
      case "connection-ask": return '<div class="sheetlet"><b>Google Workspace · Needs sign-in</b><p>Review the account access for this Drop.</p>' +
        action("Connections", "connections", "paper-btn") + '</div>';
      case "abilities": return action("What I can do", "abilities", "paper-btn");
      case "connections": return action("Connections", "connections", "paper-btn");
      case "settings": return action("Settings", "settings", "paper-btn");
      case "theme": return '<span class="minor">Appearance and theme</span>';
      case "layout": return '<span class="minor">Tabs and verb placement</span>';
      case "display-mode": return modesLabel;
      case "thread": return `<aside class="thread open" id="review-thread" aria-label="Thread">${study.threads[webScene(scene) ? "tab" : entries.wheel.visible ? "task" : "home"]()}</aside>`;
      case "doors-sheet": return `<div class="doors" aria-label="Magican rooms"><div class="inline"><span class="orb-mark" aria-hidden="true"></span><b>Magican rooms</b></div>
        <div class="loom open workspace-sheet-loom">${workspace.loom(model, { open: true, sections: {
          tabs: false, rooms: entries.rooms.visible, crew: entries.crew.visible,
          lanes: entries.lanes.visible, conversations: entries.conversations.visible, apps: entries.apps.visible, fold: false
        } })}</div><nav class="door-list" aria-label="Workspace navigation">${action("What I can do", "abilities")}${action("Connections", "connections")}
          ${action("All Magican screens", "directory")}${action("Close Doors", "doors")}</nav></div>`;
      case "expert": return title("Run details") + '<p>Steps, model tier, elapsed time and cost estimate.</p>';
      case "tape": return '<div class="tape show"><div class="tape-head"><span class="t">Tape · Northstar statements</span></div><div class="reel"><div class="frame"><small>01 · Magican</small><span>Open portal</span></div><div class="frame h"><small>02 · You</small><span>•••• sign-in</span></div><div class="frame sel"><small>03 · Magican</small><span>Billing</span></div></div></div>';
      case "coach": return '<div class="sheetlet"><b>Tutor · step 2 of 5</b><p>Click Billing to find statement settings.</p></div>';
      case "cursor": return '<span class="minor">↖ Magican · named page cursor</span>';
      case "context-menu": return entries.thread.visible ? "" : study.contextMenu('data-action="thread"');
      case "approval": return '<aside class="auth"><h4>Review this decision</h4><p>Confirm the action shown in the selected Drop.</p>' +
        action("Confirm in preview", "confirm", "paper-btn primary") + '</aside>';
      case "orb": return action('<span class="orb-mark" aria-hidden="true"></span>', "orb", "ear",
        `aria-label="Orb side notch" aria-controls="review-orb" aria-expanded="${entries["orb-drawer"].visible}"`);
      case "orb-drawer": return `<aside class="workspace-orb-panel" id="review-orb" aria-label="Orb"><b>Orb</b><p>${secure(model.readiness || "Voice readiness")}</p></aside>`;
      case "phone-dock": return '<span class="minor">Native browser dock</span>';
      case "phone-tabs": return chip("Tabs · 2");
      case "phone-status": return chip("9:41 · OS status");
      case "setup-progress": return title("Magican setup") + '<p class="minor">Welcome → Setup → First Drop</p>';
      case "setup-nav": return action("Open a new tab", "new-tab", "paper-btn primary");
      default: return `<span class="minor">${secure(entry.label)}</span>`;
    }
  }

  function withPreviewPanel(composition, scene, model) {
    const extra = trial("proposed");
    if (state.panel === "doors") {
      const selected = state.mode === "lite" ? ["doors-sheet", "rooms", "crew", "conversations"] :
        ["loom", "loom-trigger", "rooms", "crew", "conversations"];
      const closing = (state.mode === "lite" || !foldedLoom(scene)) && composition.entries[selected[0]].visible;
      for (const id of selected) {
        if (id !== state.hidden) extra.push({ id, op: closing ? "hide" : "show", reason: "Doors was toggled in the preview." });
      }
      if (!closing && state.mode === "lite") {
        for (const [id, slot] of [["rooms", "right.rooms"], ["crew", "right.crew"], ["conversations", "right.conversations"]])
          extra.push({ id, op: "move", slot, reason: "Lite uses the workspace sheet." });
      }
    } else if (state.panel === "thread" || state.panel === "orb-drawer") {
      const id = state.panel;
      if (id !== state.hidden)
        extra.push({ id, op: composition.entries[id].visible ? "hide" : "show", reason: "The panel was toggled in the preview." });
    }
    return compose(scene, state.mode, "proposed", extra, model);
  }

  function renderFrame(message = "", restoreAction = "") {
    const selected = chosen(state.sceneId);
    const scene = selected;
    const model = activeModel(scene);
    if (webScene(scene) && workspace.hasBrowserTabs(scene)) browser.openedReading.add(model.browserProfile);
    const authored = compose(scene, state.mode, "proposed", trial("proposed"), model);
    const { entries } = withPreviewPanel(authored, scene, model);
    const win = $("#win");
    const inner = $(".stage-inner", win);
    const readingScroll = win.dataset.scene === scene.id && webScene(scene) ? inner.scrollTop : 0;
    inner.classList.remove("packaged-ui");
    win.dataset.mode = state.mode;
    win.dataset.userState = state.userState;
    win.dataset.scene = scene.id;
    win.classList.toggle("shell-lite-content", workspace.isHome(scene) || entries["drop-review"].visible);
    win.classList.toggle("tabs-left", entries.tabs.slot === "rail.tabs");
    win.classList.toggle("v-omni", entries.verbs.slot === "command.intent");
    win.classList.toggle("v-title", entries.verbs.slot === "title.intent");
    for (const node of slotNodes.values()) node.replaceChildren();
    for (const entry of Object.values(entries)) {
      const slot = slotNodes.get(entry.slot);
      if (!entry.visible || !slot || (scene.audit && entry.id !== "design-controls")) continue;
      if (entry.slot === "left.rail" || entry.slot.startsWith("left.") || entry.slot === "rail.tabs") continue;
      const part = document.createElement("div");
      part.className = "shell-flow";
      part.dataset.element = entry.id;
      part.innerHTML = renderPart(entry, scene, entries, model);
      if (part.innerHTML) slot.append(part);
    }
    for (const node of slotNodes.values()) node.hidden = !node.hasChildNodes();
    for (const node of all(".topbar, .navbar, .strips, .loom, .side-panel, .edge, .handset-row, .system-surfaces, .omni", win))
      node.hidden = !node.querySelector("[data-slot]:not([hidden])");
    const loom = $("#loom", win);
    const openLoom = entries.loom.visible && (!foldedLoom(scene) || state.panel === "doors");
    const folded = !scene.audit && !openLoom && state.mode !== "lite" && state.hidden !== "loom" &&
      (foldedLoom(scene) || authored.entries.loom.visible);
    loom.hidden = !openLoom && !folded;
    loom.classList.toggle("open", openLoom);
    if (!loom.hidden) {
      const activeRoom = entries["work-feed"].visible ? "home" : null;
      const railEntries = folded ? authored.entries : entries;
      loom.innerHTML = workspace.loom(model, { open: openLoom, activeRoom, foldAttributes: 'data-action="doors"',
        sections: {
          tabs: true, rooms: railEntries.rooms.visible, crew: railEntries.crew.visible, lanes: railEntries.lanes.visible,
          conversations: railEntries.conversations.visible, apps: railEntries.apps.visible, fold: railEntries["loom-trigger"].visible
        }
      });
      if (entries.rooms.visible) {
        const fold = loom.querySelector("#loomToggle");
        const link = action("All Magican screens", "directory", "conv shell-directory-link");
        if (fold) fold.insertAdjacentHTML("beforebegin", link);
        else loom.insertAdjacentHTML("beforeend", link);
      }
      const left = loom.querySelector("#ltabs");
      if (left && entries.tabs.slot === "rail.tabs" && entries.tabs.visible) left.innerHTML = renderTabs(scene, entries, model);
    } else loom.replaceChildren();
    const doorsButton = $("#review-doors", win);
    doorsButton?.setAttribute("aria-expanded", String(openLoom || entries["doors-sheet"].visible));
    $("#threadBtn", win)?.classList.toggle("on", entries.thread.visible);
    const circleButton = $("#faces", win);
    if (circleButton) circleButton.dataset.action = "circle";
    if (scene.audit) {
      const heading = slotNodes.get("stage.content");
      heading.hidden = false;
      heading.innerHTML = `<h3>${secure(scene.label)}</h3><p>${secure(scene.description)}.</p>`;
    }

    $("#screen").value = selected.id;
    for (const button of all("#modes [data-mode]")) button.setAttribute("aria-pressed", String(button.dataset.mode === state.mode));
    $("#preview-copy").textContent = selected.description || "Proposed composition · " + selected.label;
    const url = new URL(selected.source === "shell.html" ? "index.html" : selected.source, location.href);
    if (selected.modes.includes(state.mode)) {
      if (url.pathname.endsWith("/first-days-living-star.html")) url.searchParams.set("display", state.mode);
      if (url.pathname.endsWith("/drop-lite.html") || url.pathname.endsWith("/study5-mobile.html"))
        url.searchParams.set("mode", state.mode);
    }
    $("#source-link").href = url.href;
    $("#source-link").textContent = selected.source === "shell.html" ? "Design index ↗" : "View source design ↗";
    const issue = authored.issues.map(finding => finding.message).join(" ");
    $("#frame-status").textContent = [message, issue || (state.hidden ? "This screen’s dependencies still pass." : "Design preview.")].filter(Boolean).join(" ");
    $("#user-state").value = state.userState;
    renderOverrides(selected, model);
    inner.scrollTop = readingScroll;
    renderStartupBreath();
    if (restoreAction) {
      const replacement = all("[data-action]", win).find(button => button.dataset.action === restoreAction);
      replacement?.focus({ preventScroll: true });
    }
  }

  function overrideList(changes, heading) {
    if (!changes.length) return `<div><b>${heading}</b><p>Uses the base.</p></div>`;
    const entries = changes.map(change => {
      const detail = change.op === "move" ? ` → <code>${change.slot}</code>` :
        change.op === "name" ? ` → ${secure(change.label)}` : "";
      return `<li><b>${change.op}</b> ${secure(elements[change.id].name)}${detail} · ${secure(change.reason)}</li>`;
    });
    return `<div><b>${heading}</b><ul>${entries.join("")}</ul></div>`;
  }

  function renderOverrides(scene, model) {
    const applies = change => !change.modes || change.modes.includes(state.mode);
    $("#override-summary").textContent = `Scene overrides · ${modes[state.mode]}`;
    $("#overrides").innerHTML = overrideList([...pageOverrides(scene), ...scene.proposed.filter(applies),
      ...workspaceOverrides(scene, state.mode, model), ...trial("proposed")], "Proposed") +
      overrideList(workspaceStateOverrides(scene, state.mode, model), "User state") + '<div class="source-overrides">' +
      (scene.modes.includes(state.mode) ? overrideList(scene.observed.filter(applies), "As seen in source") :
        "<p>The source study illustrated other modes.</p>") + '</div>';
  }

  function selectedMatrixScreens() {
    const filter = $("#matrix-group").value;
    if (filter === "comparison") return comparison.map(id => chosen(id));
    return screens.filter(scene => filter === "all" || scene.group === filter);
  }

  function renderMatrix() {
    const view = $("#matrix-view").value;
    const source = selectedMatrixScreens();
    const filter = $("#matrix-search").value.trim().toLowerCase();
    const findingsOnly = $("#only-findings").checked;
    const modeKeys = Object.keys(modes);
    const compositions = source.map(scene => modeKeys.map(mode => compose(scene, mode, view, trial(view), activeModel(scene))));
    const rows = [];
    const findings = compositions.flat().filter(Boolean).flatMap(result => result.issues);
    const affected = new Set(findings.flatMap(finding => finding.ids));
    for (const item of elementList) {
      if ((findingsOnly && !affected.has(item.id)) || !matches(item, filter)) continue;
      const cells = source.map((scene, screenIndex) => modeKeys.map((mode, modeIndex) => {
        const result = compositions[screenIndex][modeIndex];
        if (!result) return `<div class="matrix-cell" aria-label="${modes[mode]} outside this study">${modeLetter[mode]} · —</div>`;
        const entry = result.entries[item.id];
        const messages = [...new Set(result.issues.filter(issue => issue.ids.includes(item.id)).map(issue => issue.type))];
      const visibility = entry.visible ? scene.audit ? "Sample" : entry.disabled ? "Disabled" : "Visible" : result.reachable(item.id) ? "Reachable" : "Hidden";
        return `<button type="button" class="matrix-cell${messages.length ? " issue" : ""}" data-scene="${scene.id}" data-mode="${mode}" data-element="${item.id}"
          aria-label="${secure(item.name)}, ${secure(scene.label)}, ${modes[mode]}, ${visibility}${messages.length ? ", " + messages.join(", ") : ""}">
          <b>${modeLetter[mode]}</b> · ${visibility}${messages.length ? " · " + messages.join(", ") : ""}</button>`;
      }).join(""));
      rows.push(`<tr><th scope="row">${secure(item.name)}</th>${cells.map(cell => "<td>" + cell + "</td>").join("")}</tr>`);
    }
    $("#matrix-table").innerHTML = `<thead><tr><th scope="col">Element</th>
      ${source.map(scene => `<th scope="col">${secure(scene.label)}</th>`).join("")}</tr></thead><tbody>${rows.join("") ||
        `<tr><td colspan="${source.length + 1}">No matching elements.</td></tr>`}</tbody>`;
    $("#matrix-status").textContent = `${source.length} screens · ${rows.length} elements shown · ${findings.length} findings across supported modes`;
    const previous = state.lastCell;
    const existing = previous && all(".matrix-cell[data-element]").find(button =>
      button.dataset.scene === previous.scene && button.dataset.mode === previous.mode && button.dataset.element === previous.element);
    if (existing) inspectCell(existing);
    else $("#cell-detail").textContent = "Select a matrix cell to inspect its slot and dependencies.";
  }

  function matches(item, query) {
    return [item.name, item.id, item.slot, item.owner, item.rule, ...item.dependents].join(" ").toLowerCase().includes(query);
  }

  function inspectCell(button) {
    for (const node of all("#matrix-table [aria-current]")) node.removeAttribute("aria-current");
    button.setAttribute("aria-current", "true");
    const { scene: sceneId, mode, element: id } = button.dataset;
    state.lastCell = { scene: sceneId, mode, element: id };
    const scene = chosen(sceneId);
    const view = $("#matrix-view").value;
    const result = compose(scene, mode, view, trial(view), activeModel(scene));
    const entry = result.entries[id];
    const finding = result.issues.filter(issue => issue.ids.includes(id));
    $("#cell-detail").innerHTML = `<b>${secure(elements[id].name)} · ${secure(scene.label)} · ${modes[mode]}</b>
      <p><code>${entry.slot}</code> · ${entry.visible ? scene.audit ? "Sample" : entry.disabled ? "Disabled · " + secure(entry.disabledReason) : "Visible as “" + secure(entry.label) + "”" :
        result.reachable(id) ? "Reachable" : "Hidden"}</p>
      ${entry.changes.length ? `<ul>${entry.changes.map(change => `<li>${secure(change.reason)}</li>`).join("")}</ul>` : ""}
      ${finding.length ? `<ul class="issue-label">${finding.map(issue => `<li>${secure(issue.type)} · ${secure(issue.message)}</li>`).join("")}</ul>` : ""}
      <p>Elements and features using this slot are listed in the registry.</p>
      ${!scene.audit ? action("Preview this screen", "preview-cell", "matrix-preview") : ""}`;
  }

  function renderRegistry() {
    const filter = $("#registry-search").value.trim().toLowerCase();
    const rows = elementList.filter(item => matches(item, filter)).map(item =>
      `<tr><th scope="row">${secure(item.name)}<br><code>${item.id}</code></th>
        <td><code>${item.slot}</code></td><td>${item.modes.map(mode => modes[mode]).join(" / ")}</td>
        <td>${secure(item.owner)}<br><code>${item.implementation}</code></td><td>${secure(item.dependents.join(", ") || "No feature dependency recorded")}</td>
        <td>${secure(item.rule)}</td></tr>`);
    $("#registry").innerHTML = `<thead><tr>${["Element", "Default slot", "Modes", "Owner", "Dependents", "Visibility or movement"]
      .map(label => `<th scope="col">${label}</th>`).join("")}</tr></thead><tbody>${rows.join("") ||
        '<tr><td colspan="6">No matching elements.</td></tr>'}</tbody>`;
  }

  function selectScene(id, mode = state.mode, recordVisit = true) {
    if (state.sceneId !== id) {
      state.panel = null;
      if (recordVisit) {
        browser.visits.splice(browser.index + 1, Infinity, id);
        browser.index++;
      }
    }
    state.sceneId = id;
    state.mode = mode;
    syncLocation();
    renderFrame();
  }

  function syncLocation() {
    const url = new URL(location.href);
    url.searchParams.set("scene", state.sceneId);
    url.searchParams.set("mode", state.mode);
    url.searchParams.set("state", state.userState);
    history.replaceState(null, "", url);
  }

  function renderStartupBreath() {
    const cue = $("#win .workspace-startup-cue");
    if (state.userState !== "connecting" || !cue || document.hidden) {
      // Leaving the visible feed ends the current breath. It can start again on the next connection attempt.
      if (browser.breathStarted !== null) browser.breathStarted = -Infinity;
      cue?.removeAttribute("data-breathing");
      return;
    }
    const now = performance.now();
    browser.breathStarted ??= now;
    const elapsed = now - browser.breathStarted;
    const duration = Number.parseFloat(getComputedStyle(cue).getPropertyValue("--dur-halo"));
    if (elapsed >= duration) return;
    cue.style.setProperty("--breath-delay", `${-elapsed}ms`);
    cue.dataset.breathing = "true";
  }
  document.addEventListener("visibilitychange", renderStartupBreath);

  all("#modes [data-mode]").forEach(button => button.addEventListener("click", () => selectScene(state.sceneId, button.dataset.mode)));
  $("#user-state").addEventListener("change", event => {
    if (event.target.value === "connecting" && state.userState !== "connecting") browser.breathStarted = null;
    state.userState = event.target.value;
    syncLocation();
    renderFrame();
    renderMatrix();
  });
  $("#screen").addEventListener("change", event => selectScene(event.target.value));
  $("#trial-hide").addEventListener("change", event => {
    state.hidden = event.target.value;
    if (state.hidden) {
      $("#matrix-view").value = "proposed";
      $("#matrix-group").value = "all";
      $("#only-findings").checked = true;
    }
    renderFrame();
    renderMatrix();
  });
  for (const id of ["matrix-view", "matrix-group", "only-findings"])
    $("#" + id).addEventListener("change", renderMatrix);
  $("#matrix-search").addEventListener("input", renderMatrix);
  $("#registry-search").addEventListener("input", renderRegistry);
  $("#matrix-table").addEventListener("click", event => {
    const cell = event.target.closest(".matrix-cell[data-element]");
    if (cell) {
      inspectCell(cell);
      $("#cell-detail").focus({ preventScroll: true });
    }
  });
  $("#cell-detail").addEventListener("click", event => {
    if (!event.target.closest('[data-action="preview-cell"]') || !state.lastCell) return;
    selectScene(state.lastCell.scene, state.lastCell.mode);
    $("#screen").focus();
  });

  const navigation = {
    "new-tab": "base", web: "startup-web",
    "tab-overview": "s4-tabs", drops: "lite-feed", reminder: "first-yes", cooking: "lite-cooking", questions: "lite-question",
    abilities: "first-rooms", connections: "first-rooms", settings: "onboard-finish",
    circle: "s4-circle", guard: "lite-guard"
  };
  const examples = {
    mic: "Voice input can start from its own control. This preview uses sample states.",
    confirm: "The selected decision would be recorded in the same Drop.",
    wheel: "The handoff stays scoped to the selected tab.",
    capture: "Recording controls remain visible while this tab is capturing.",
    listen: "Listen reads the same reviewed Drops shown here."
  };
  $("#win").addEventListener("input", study.filterConversations);
  $("#win").addEventListener("input", event => {
    if (event.target.id === "address") browser.drafts[state.verb] = event.target.value;
  });

  function submitRequest(kind, title) {
    const model = activeModel(chosen(state.sceneId));
    const status = model.saved ? "queued" : "accepted";
    model.queue.push({ kind, title, status });
    renderFrame(`${kind} ${status} here.`, kind === "Drop" ? "drop-page" : "");
    if (kind !== "Drop") $("#address")?.focus();
  }
  function actOnWorkspace(control) {
    if (control.disabled) return;
    const { workspaceAction: action, item: id } = control.dataset;
    const history = interaction();
    const model = activeModel(chosen(state.sceneId));
    const item = model.items.find(entry => entry.id === id);
    switch (action) {
      case "star":
        control.classList.add("greeting");
        return;
      case "starter":
        if (!model.starters.includes(id)) return;
        history.added.push(id);
        break;
      case "listen":
        if (workspace.listenUnavailable(model)) return;
        history.listening = history.listening ? null : model.items[0]?.id;
        break;
      case "listen-next": {
        if (workspace.listenUnavailable(model)) return;
        const index = model.items.findIndex(entry => entry.id === history.listening);
        history.listening = model.items[index + 1]?.id ?? null;
        break;
      }
      case "review":
      case "connection":
        if (!item || model.readiness) return;
        history.pending = id;
        break;
      case "confirm":
        if (!item?.confirm || history.pending !== id || model.readiness) return;
        history.confirmed.add(id);
        history.pending = null;
        break;
      case "cancel": history.pending = null; break;
      case "later":
        if (!item || model.readiness) return;
        history.deferred.add(id);
        if (history.pending === id) history.pending = null;
        break;
      case "details":
      case "reply": history.details = history.details === id ? null : id; break;
      default: return;
    }
    renderFrame();
    renderMatrix();
    const follow = action === "starter" ? "first-" + id : id;
    const card = all("[data-workspace-item]").find(node => node.dataset.workspaceItem === follow);
    if (card) {
      const focus = $(".auth button", card) || $("[data-workspace-field=title]", card);
      if (focus) { focus.tabIndex = 0; focus.focus(); }
    } else if (action.startsWith("listen")) $("[data-workspace-action=listen]")?.focus();
  }
  $("#win").addEventListener("click", event => {
    const workspaceControl = event.target.closest("[data-workspace-action]");
    if (workspaceControl) return actOnWorkspace(workspaceControl);
    if (event.target.closest(".convicon")) {
      state.panel = foldedLoom(chosen($("#win").dataset.scene)) ? "doors" : null;
      renderFrame();
      $("#loom .conv.search input")?.focus();
      return;
    }
    const button = event.target.closest("[data-action]");
    if (!button || button.disabled) return;
    const id = button.dataset.action;
    if (id === "back" || id === "forward") {
      browser.index += id === "back" ? -1 : 1;
      return selectScene(browser.visits[browser.index], state.mode, false);
    }
    if (id === "drop-page")
      return submitRequest("Drop", webScene(chosen(state.sceneId)) ? "Fieldnotes · Kyoto" : "Current page");
    if (id.startsWith("mode:")) return selectScene(state.sceneId, id.slice(5));
    if (id.startsWith("verb:")) {
      state.verb = id.slice(5);
      return renderFrame("", id);
    }
    if (["doors", "thread", "orb"].includes(id)) {
      const panel = id === "orb" ? "orb-drawer" : id;
      state.panel = state.panel === panel ? null : panel;
      return renderFrame("", id);
    }
    if (id === "directory" || id.startsWith("directory:")) {
      const search = $("#coverage-search");
      search.value = id === "directory" ? "" : id.slice("directory:".length);
      search.dispatchEvent(new Event("input"));
      $("#coverage").scrollIntoView({block: "start"});
      search.focus();
      return;
    }
    if (navigation[id]) {
      const next = chosen(navigation[id]);
      return selectScene(next.id);
    }
    if (id === "reload") return renderFrame("", id);
    if (examples[id]) $("#frame-status").textContent = examples[id];
  });
  $("#command").addEventListener("submit", event => {
    event.preventDefault();
    const address = $("#address");
    const utterance = address?.value.trim().toLowerCase();
    const model = activeModel(chosen(state.sceneId));
    if (state.verb !== "go" && model.saved) {
      const request = address?.value.trim();
      if (!request) return;
      browser.drafts[state.verb] = "";
      return submitRequest(state.verb === "do" ? "Do" : "Teach", request);
    }
    const starter = model.starters.find(id => workspace.prompts[id].say.toLowerCase() === utterance);
    if (starter) return actOnWorkspace({ dataset: { workspaceAction: "starter", item: starter } });
    if (state.verb === "go") selectScene("startup-web");
    else $("#frame-status").textContent = state.verb === "do" ?
      "The Do request opens a plan for review." : "Teach uses the current page as its context.";
  });

  document.addEventListener("magican:open-route", event => {
    const { appOrigin, rows } = MagicanShellCoverage;
    if (location.protocol !== "chrome-untrusted:" || location.hostname !== "magican-app") return;
    const row = rows.find(item => item.id === event.detail && item.owner === "svelte");
    if (!row?.path?.startsWith("/") || row.path.startsWith("//") || row.path.includes("[")) return;
    const stage = slotNodes.get("stage.content");
    const route = document.createElement("iframe");
    route.title = row.label;
    route.src = appOrigin + row.path;
    const inner = stage.closest(".stage-inner");
    for (const slot of all("[data-slot]", inner)) slot.hidden = slot !== stage;
    stage.replaceChildren(route);
    inner.classList.add("packaged-ui");
    $("#frame-status").textContent = `${row.label} · Packaged Unified UI`;
    $("#win").scrollIntoView({ block: "start" });
    route.focus();
  });

  const groups = [...new Set(screens.map(scene => scene.group))];
  for (const group of groups) {
    $("#matrix-group").append(new Option(group, group));
    const options = document.createElement("optgroup");
    options.label = group;
    for (const scene of screens.filter(item => item.group === group)) options.append(new Option(scene.label, scene.id));
    $("#screen").append(options);
  }
  for (const item of elementList) $("#trial-hide").append(new Option(item.name, item.id));
  $("#decisions").innerHTML = decisions.map(([label, proposal, evidence]) =>
    `<details><summary>${secure(label)}</summary><div><p>${secure(proposal)}</p><p>${secure(evidence)}</p></div></details>`).join("");

  const query = new URLSearchParams(location.search);
  if (chosen(query.get("scene"))) state.sceneId = query.get("scene");
  browser.visits.push(state.sceneId);
  if (Object.hasOwn(modes, query.get("mode"))) state.mode = query.get("mode");
  state.userState = Object.hasOwn(workspace.fixtures, query.get("state")) ? query.get("state") : workspace.initialState(chosen(state.sceneId));
  for (const [id, fixture] of Object.entries(workspace.fixtures)) {
    $("#user-state").append(new Option(fixture.label, id));
    $("#parity-state").append(new Option(fixture.label, id));
  }
  renderFrame();
  renderMatrix();
  renderRegistry();
})();
