/* Interactive review of the static shell contract. This page composes design fixtures. */
(() => {
  "use strict";
  const { modes, slots, elements, screens, decisions, compose, pageOverrides } = MagicanShell;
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
  const state = { sceneId: "base", mode: "work", hidden: "", panel: null, verb: "go", lastCell: null };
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
  const webScene = scene => ["s4-browse", "s4-thread", "s4-left", "s4-inferred", "startup-web", "mobile-go"].includes(scene.id);
  const foldedLoom = scene => webScene(scene) || ["s4-wheel", "s4-tape", "s4-capture", "s4-teach", "s4-tabs"].includes(scene.id);
  const roomActions = { home: "new-tab", projects: "directory:Projects", capture: "directory:Capture", inbox: "directory:/attention" };

  function browserTabs(scene, entries) {
    if (state.mode === "lite" && entries["drop-feed"].visible && scene.source.startsWith("drop-lite.html"))
      return frame.dropTab("New tab", "", "drops", { active: true }) +
        frame.dropTab("Muse · Mad Tea-Party", "Rendering chapter 2 of 3", "cooking") +
        frame.dropTab("Vera · Inbox sweep", "1 of 2 inboxes reviewed", "questions") +
        frame.dropTab("IELTS leads", "Checking tutor listings", "cooking");
    const web = webScene(scene);
    const values = [
      { id: "mg", pin: true, action: "new-tab" },
      { id: "k", t: "Fieldnotes · Kyoto", f: "🌿", d: entries["tab-badges"].visible ? "you" : null, action: "web" },
      { id: "l", t: "Linear · Roadmap", f: "◆", d: entries["tab-badges"].visible ? "you" : null }
    ];
    if (!web) values.push({ id: "home", t: "New tab", mg: true, d: "app", action: "new-tab" });
    if (entries["purpose-chips"].visible)
      values.push({ id: "kyoto", chip: true, c: "#4ecdc4", n: 3, t: "Kyoto", action: "tab-overview" });
    return values.map(item => study.tab(item, item.id === (web ? "k" : "home"))).join("");
  }

  function liteDrops(scene, entries) {
    if (scene.source.startsWith("drop-lite.html") && location.protocol !== "chrome-untrusted:") {
      const specimen = new URL(scene.source, location.href);
      specimen.searchParams.set("specimen", "stage");
      specimen.searchParams.set("mode", state.mode);
      specimen.searchParams.set("theme", new URLSearchParams(location.search).get("theme") || "sorbet");
      return `<iframe class="drop-specimen" title="${secure(scene.label)}" src="${secure(specimen.href)}"></iframe>`;
    }
    const empty = scene.id === "first-empty";
    const button = (label, actionName, primary = false) => action(label, actionName, "paper-btn" + (primary ? " primary" : ""));
    const card = empty ? `<div class="drop-unit"><div class="sheetlet"><h4>Say what you need.</h4>
          ${button("Remind me at 6 to call Mom", "reminder")}</div></div>` :
      entries["drop-review"].visible ? `<div class="drop-unit"><article class="surface-frame"><header>
        <p class="byline"><span class="avatar" style="--avatar:#a64057" aria-hidden="true">M</span><b>Mira</b><span>Reviewed</span></p>
        <h4>Call Mom at 6:00 pm</h4><p>Ready to set one reminder for today at 6:00 pm.</p></header>
        <div class="surface-middle"><div class="sheetlet"><p class="eyebrow">Today · 6:00 pm</p><h4>Call Mom</h4><p>One reminder on this device.</p></div></div>
        <div class="decision"><div class="actions">${button("Yes, set reminder", "reminder", true)}${button("Not this", "later")}</div></div>
      </article></div>` : "";
    return `<div class="live-drops"><div class="drop-column">
      <header class="drop-head"><div class="drop-head-row"><div class="drop-name"><h3>Drops</h3><span class="drop-count"><i></i>${empty ? "No Drops yet" : "1 new"}</span></div>
      <div class="drop-controls">${entries.listen.visible ? button("◖ Listen", "listen") : ""}</div></div></header>
      <div class="drop-stack" aria-label="Drops">${card}</div></div></div>`;
  }

  function renderPart(entry, scene, entries) {
    const modesLabel = Object.entries(modes).map(([key, label]) =>
      action(label, "mode:" + key, "paper-btn", `aria-pressed="${state.mode === key}"`)).join(" ");
    switch (entry.id) {
      case "window-controls": return frame.lights;
      case "tabs": return browserTabs(scene, entries);
      case "new-tab": return action("+", "new-tab", "newtab", 'aria-label="New tab"');
      case "brand-tab": return "";
      case "purpose-chips": return "";
      case "tab-badges": return "";
      case "circle": return scene.source.startsWith("drop-lite.html") ? frame.liteCircle() : frame.circle(false);
      case "owner-avatar": return frame.owner();
      case "history": return frame.direction("Back", "←", 'data-action="back"') +
        frame.direction("Forward", "→", 'data-action="forward"') + frame.direction("Reload", "↻", 'data-action="reload"');
      case "verbs": return '<div class="verbs" role="group" aria-label="Go, Do, Teach">' +
        ["go", "do", "teach"].map(verb => action(verb[0].toUpperCase() + verb.slice(1),
          "verb:" + verb, state.verb === verb ? "on " + verb : verb, `aria-pressed="${state.verb === verb}"`)).join("") + "</div>";
      case "omnibar": return webScene(scene) && state.verb === "go" ?
        '<div class="url"><b>fieldnotes.example</b>/walks/kyoto</div>' :
        `<label class="url"><input id="address" aria-label="Omnibar" placeholder="${state.verb === "go" ? "Type a URL, or tell Magican what to do" : state.verb === "do" ? "Describe a task" : "What should Tutor show you?"}" autocomplete="off" form="command"></label>`;
      case "echo": return `<span class="omni-chip">${webScene(scene) ? "Reader" : state.verb === "go" ? "New tab" : "↵ Review"}</span>`;
      case "mic": return action("●", "mic", "mic", 'aria-label="Hold to talk"');
      case "doors": return frame.doors("review-doors", state.mode === "lite" ? "review-side" : "loom", 'data-action="doors"');
      case "thread-trigger": return frame.thread(webScene(scene) ? "Thread · this tab" : "Thread · new",
        `data-action="thread" aria-controls="review-thread" aria-expanded="${entries.thread.visible}"`);
      case "browser-menu": return action("⋯", "settings", "navbtn", 'aria-label="Browser menu"');
      case "drop-page": return action("Drop page", "drop-page", entry.slot === "command.context" ? "mbtn" : "paper-btn");
      case "loom-trigger": return action("‹ Fold Loom", "doors", "paper-btn");
      case "wheel": return `<div class="strip show agent"><div class="msg"><b>Magican holds the wheel.</b><span>Downloading statements.</span></div>
        <div class="wheel" data-held="agent"><span class="knob"></span>${action("YOU", "wheel")}${action("MAGICAN", "wheel", "held")}</div></div>`;
      case "submit-guard": return '<div class="strip show needs"><div class="msg"><b>Submit held</b><span>Waiting on you</span></div>' + action("Review", "guard", "sbtn") + '</div>';
      case "capture": return '<div class="strip show rec"><span class="recdot"></span><div class="msg"><b>Listening · this tab</b></div>' +
        action("Pause", "capture", "sbtn") + action("Stop", "capture", "sbtn") + '</div>';
      case "receipt": return '<p class="minor" role="status">Requests stay with the place you started them.</p>';
      case "loom": return title("Loom");
      case "rooms": return title("Rooms") + '<div class="room-grid">' +
        [["Home", "new-tab"], ["Drops", "drops"], ["What I can do", "abilities"], ["Connections", "connections"], ["Settings", "settings"]]
          .map(([label, id]) => action(label, id, "room")).join("") + "</div>";
      case "crew": return title("Crew") + '<div class="crew-row"><span class="avatar">M</span><b>Mira</b><span class="minor">Presence unconfirmed</span></div>';
      case "lanes": return title("Lanes") + '<div class="crew-row"><span class="dotmark" aria-hidden="true"></span> Northstar · step 3 of 6</div>';
      case "conversations": return title("Conversations") + '<label><span>Search conversations</span><input type="search" placeholder="Search saved conversations"></label>';
      case "apps": return title("Apps") + '<span>Notes · Lessons</span>';
      case "page": {
        if (webScene(scene)) return study.kyoto(entries.thread.visible || entries["context-menu"].visible);
        if (entries["drop-feed"].visible || entries["work-feed"].visible) return "";
        const [heading, detail] = stageTitle(scene, entries);
        return `<div class="preview-page"><h3>${heading}</h3><p>${detail}</p></div>`;
      }
      case "feed-status": return entries["work-feed"].visible || entries["drop-feed"].visible ? "" :
        '<p class="nt-sub">Workspace status · All caught up</p>';
      case "launch-mark": return '<img src="brand/mark-onboarding-still.svg" alt="">';
      case "empty-star": return '<img src="brand/mark-onboarding-still.svg" alt="Empty-feed star position">';
      case "drop-feed": return liteDrops(scene, entries);
      case "empty-prompts": return "";
      case "drop-review": return entries["drop-feed"].visible ? "" : liteDrops(scene, entries);
      case "work-feed": return study.home();
      case "listen": return "";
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
        <nav class="door-list" aria-label="Rooms">${action("All Magican screens", "directory")}${action("Close Doors", "doors")}</nav></div>`;
      case "expert": return title("Run details") + '<p>Steps, model tier, elapsed time and cost estimate.</p>';
      case "tape": return '<div class="tape show"><div class="tape-head"><span class="t">Tape · Northstar statements</span></div><div class="reel"><div class="frame"><small>01 · Magican</small><span>Open portal</span></div><div class="frame h"><small>02 · You</small><span>•••• sign-in</span></div><div class="frame sel"><small>03 · Magican</small><span>Billing</span></div></div></div>';
      case "coach": return '<div class="sheetlet"><b>Tutor · step 2 of 5</b><p>Click Billing to find statement settings.</p></div>';
      case "cursor": return '<span class="minor">↖ Magican · named page cursor</span>';
      case "context-menu": return entries.thread.visible ? "" : study.contextMenu('data-action="thread"');
      case "approval": return '<aside class="auth"><h4>Review this decision</h4><p>Confirm the action shown in the selected Drop.</p>' +
        action("Confirm in preview", "confirm", "paper-btn primary") + '</aside>';
      case "orb": return action('<span class="dotmark doors-mark" aria-hidden="true"></span>', "orb", "orb-notch", 'aria-label="Orb side notch"');
      case "orb-drawer": return '<div class="sheetlet"><b>Orb</b><p>Voice readiness</p></div>';
      case "phone-dock": return '<span class="minor">Native browser dock</span>';
      case "phone-tabs": return chip("Tabs · 2");
      case "phone-status": return chip("9:41 · OS status");
      case "setup-progress": return title("Magican setup") + '<p class="minor">Welcome → Setup → First Drop</p>';
      case "setup-nav": return action("Open a new tab", "new-tab", "paper-btn primary");
      default: return `<span class="minor">${secure(entry.label)}</span>`;
    }
  }

  function withPreviewPanel(composition, scene) {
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
    return compose(scene, state.mode, "proposed", extra);
  }

  function renderFrame(message = "", restoreAction = "") {
    const selected = chosen(state.sceneId);
    const scene = selected.modes.includes(state.mode) ? selected : chosen("base");
    const authored = compose(scene, state.mode, "proposed", trial("proposed"));
    const { entries } = withPreviewPanel(authored, scene);
    const win = $("#win");
    const inner = $(".stage-inner", win);
    inner.classList.remove("packaged-ui", "drop-specimen-stage");
    win.dataset.mode = state.mode;
    win.dataset.scene = scene.id;
    win.classList.toggle("shell-lite-content", entries["drop-feed"].visible || entries["drop-review"].visible);
    win.classList.toggle("tabs-left", entries.tabs.slot === "rail.tabs");
    win.classList.toggle("v-omni", entries.verbs.slot === "command.intent");
    win.classList.toggle("v-title", entries.verbs.slot === "title.intent");
    for (const node of slotNodes.values()) node.replaceChildren();
    for (const entry of Object.values(entries)) {
      const slot = slotNodes.get(entry.slot);
      if (!entry.visible || !slot || (scene.audit && entry.id !== "design-controls")) continue;
      if (entry.id === "launch-mark" && scene.id === "s4-home") continue;
      if (entry.slot === "left.rail" || entry.slot.startsWith("left.") || entry.slot === "rail.tabs") continue;
      const part = document.createElement("div");
      part.className = "shell-flow";
      part.dataset.element = entry.id;
      part.innerHTML = renderPart(entry, scene, entries);
      if (part.innerHTML) slot.append(part);
    }
    for (const node of slotNodes.values()) node.hidden = !node.hasChildNodes();
    inner.classList.toggle("drop-specimen-stage", Boolean($(".drop-specimen", inner)));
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
      const lanes = entries.wheel.visible ? [study.L.run, study.L.digest] : [study.L.sleuth, study.L.digest];
      const statuses = study.crewState({lanes: entries.wheel.visible ? ["run"] : []});
      const railEntries = folded ? authored.entries : entries;
      const roomItems = study.ROOMS.map(item => ({ ...item, action: roomActions[item.id] }));
      const inbox = scene.id === "s4-wheel" || scene.id === "s4-circle" ? 3 : 2;
      loom.innerHTML = study.loom({ open: openLoom, roomItems, activeRoom, counts: { inbox, capture: entries.capture.visible },
        statuses, lanes, foldAttributes: 'data-action="doors"',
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
      if (left && entries.tabs.slot === "rail.tabs" && entries.tabs.visible) left.innerHTML = browserTabs(scene, entries);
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
    const unavailable = selected !== scene ? `${selected.label} uses ${selected.modes.map(mode => modes[mode]).join(" / ")}. Showing the base in ${modes[state.mode]}.` : "";
    const issue = authored.issues.map(finding => finding.message).join(" ");
    $("#frame-status").textContent = [message, unavailable, issue || (state.hidden ? "This screen’s dependencies still pass." : "Design preview.")].filter(Boolean).join(" ");
    renderOverrides(selected);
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

  function renderOverrides(scene) {
    const applies = change => !change.modes || change.modes.includes(state.mode);
    $("#override-summary").textContent = `Scene overrides · ${modes[state.mode]}`;
    $("#overrides").innerHTML = !scene.modes.includes(state.mode) ? "<p>This mode is outside the source study.</p>" :
      overrideList([...pageOverrides(scene), ...scene.proposed.filter(applies), ...trial("proposed")], "Proposed") +
      '<div class="source-overrides">' + overrideList(scene.observed.filter(applies), "As seen in source") + '</div>';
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
    const compositions = source.map(scene => modeKeys.map(mode => compose(scene, mode, view, trial(view))));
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
        const visibility = entry.visible ? scene.audit ? "Sample" : "Visible" : result.reachable(item.id) ? "Reachable" : "Hidden";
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
    const result = compose(scene, mode, view, trial(view));
    const entry = result.entries[id];
    const finding = result.issues.filter(issue => issue.ids.includes(id));
    $("#cell-detail").innerHTML = `<b>${secure(elements[id].name)} · ${secure(scene.label)} · ${modes[mode]}</b>
      <p><code>${entry.slot}</code> · ${entry.visible ? scene.audit ? "Sample" : "Visible as “" + secure(entry.label) + "”" :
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

  function selectScene(id, mode = state.mode) {
    state.sceneId = id;
    state.mode = mode;
    state.panel = null;
    renderFrame();
  }

  all("#modes [data-mode]").forEach(button => button.addEventListener("click", () => selectScene(state.sceneId, button.dataset.mode)));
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
    "new-tab": "base", web: "startup-web", back: "base", forward: "startup-web",
    "tab-overview": "s4-tabs", drops: "lite-feed", reminder: "first-yes", cooking: "lite-cooking", questions: "lite-question",
    abilities: "first-rooms", connections: "first-rooms", settings: "onboard-finish",
    circle: "s4-circle", guard: "lite-guard"
  };
  const examples = {
    mic: "Voice input can start from its own control. This preview uses sample states.",
    "drop-page": "Drop page keeps the selected browser tab as its source.",
    confirm: "The selected decision would be recorded in the same Drop.",
    wheel: "The handoff stays scoped to the selected tab.",
    capture: "Recording controls remain visible while this tab is capturing.",
    listen: "Listen reads the same reviewed Drops shown here."
  };
  $("#win").addEventListener("input", study.filterConversations);
  $("#win").addEventListener("click", event => {
    if (event.target.closest(".convicon")) {
      state.panel = foldedLoom(chosen($("#win").dataset.scene)) ? "doors" : null;
      renderFrame();
      $("#loom .conv.search input")?.focus();
      return;
    }
    const button = event.target.closest("[data-action]");
    if (!button) return;
    const id = button.dataset.action;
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
      return selectScene(next.id, next.modes.includes(state.mode) ? state.mode : next.modes[0]);
    }
    if (id === "reload") return renderFrame("", id);
    if (examples[id]) $("#frame-status").textContent = examples[id];
  });
  $("#command").addEventListener("submit", event => {
    event.preventDefault();
    if (state.verb === "go") selectScene("startup-web", state.mode === "power" ? "work" : state.mode);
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
  if (Object.hasOwn(modes, query.get("mode"))) state.mode = query.get("mode");
  renderFrame();
  renderMatrix();
  renderRegistry();
})();
