/* Interactive review of the static shell contract. This page composes design fixtures. */
(() => {
  "use strict";
  const { modes, slots, elements, screens, decisions, compose, pageOverrides } = MagicanShell;
  const $ = (selector, root = document) => root.querySelector(selector);
  const all = (selector, root = document) => [...root.querySelectorAll(selector)];
  const secure = value => String(value).replace(/[&<>"']/g, char =>
    ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[char]);
  const elementList = Object.values(elements);
  const slotNodes = new Map(all("[data-slot]").map(node => [node.dataset.slot, node]));
  const comparison = [
    "base", "s4-browse", "s4-circle", "lite-door", "startup-home", "startup-web",
    "first-empty", "first-rooms", "onboard-finish", "mobile-go"
  ];
  const state = { sceneId: "base", mode: "lite", hidden: "", panel: null, verb: "go", lastCell: null };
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

  function renderPart(entry, scene, entries) {
    const modesLabel = Object.entries(modes).map(([key, label]) =>
      action(label, "mode:" + key, "paper-btn", `aria-pressed="${state.mode === key}"`)).join(" ");
    switch (entry.id) {
      case "window-controls": return '<div class="lights" aria-label="Window controls"><i></i><i></i><i></i></div>';
      case "tabs": return '<div class="tabs" aria-label="Browser tabs">' +
        action('<span class="dotmark" aria-hidden="true"></span> New tab', "new-tab", "tab selected") +
        action("Fieldnotes · Kyoto", "web", "tab") + '</div>';
      case "new-tab": return action("+", "new-tab", "newtab", 'aria-label="New tab"');
      case "brand-tab": return action("M", "new-tab", "tab-pin", 'aria-label="Pinned Magican tab"');
      case "purpose-chips": return action("Kyoto · 3", "tab-overview", "pchip");
      case "tab-badges": return chip(entries.capture.visible ? "REC" : entries.wheel.visible ? "Magican" : "Purpose");
      case "circle": return action('<span class="circle-label">Circle</span><span class="faces" aria-hidden="true"><i>GD</i><i>MM</i><i>PR</i></span>',
        "circle", "circle", 'aria-label="Circle, nearby devices and peers"');
      case "history": return `<div class="nav-buttons">
        ${action("←", "back", "", 'aria-label="Back"')}${action("→", "forward", "", 'aria-label="Forward"')}${action("↻", "reload", "", 'aria-label="Reload"')}</div>`;
      case "verbs": return '<div class="verbs" role="group" aria-label="Go, Do, Teach">' +
        ["go", "do", "teach"].map(verb => action(verb[0].toUpperCase() + verb.slice(1),
          "verb:" + verb, "", `aria-pressed="${state.verb === verb}"`)).join("") + "</div>";
      case "omnibar": return `<input class="address" id="address" aria-label="Omnibar" placeholder="${state.verb === "go" ? "Search or say what you need" : state.verb === "do" ? "Describe a task" : "What should Tutor show you?"}" autocomplete="off" form="command">`;
      case "echo": return chip(state.verb === "go" ? "Ready to browse" : "Acknowledge in place");
      case "mic": return action("●", "mic", "", 'aria-label="Hold to talk"');
      case "doors": return action('<span class="dotmark doors-mark" aria-hidden="true"></span> Doors', "doors", "context-btn",
        `aria-expanded="${entries.loom.visible || entries["doors-sheet"].visible}"`);
      case "thread-trigger": return action("Thread", "thread", "context-btn", `aria-expanded="${entries.thread.visible}"`);
      case "browser-menu": return action("⋯", "settings", "context-btn", 'aria-label="Browser menu"');
      case "drop-page": return action("Drop page", "drop-page", "paper-btn");
      case "loom-trigger": return action("‹ Fold Loom", "doors", "paper-btn");
      case "wheel": return '<span>Magican holds the wheel · downloading statements</span>' + action("Take the wheel", "wheel", "paper-btn");
      case "submit-guard": return '<span>Submit held · waiting on you</span>' + action("Review", "guard", "paper-btn");
      case "capture": return '<span>● Listening · this tab</span>' + action("Pause", "capture", "paper-btn") + action("Stop", "capture", "paper-btn");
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
        const [heading, detail] = stageTitle(scene, entries);
        return `<h3>${heading}</h3><p>${detail}</p>`;
      }
      case "feed-status": return '<p class="minor">● Workspace status · All caught up</p>';
      case "launch-mark": return '<img src="brand/mark-onboarding-still.svg" alt="">';
      case "empty-star": return '<img src="brand/mark-onboarding-still.svg" alt="Empty-feed star position">';
      case "drop-feed": return `<p class="minor">${scene.id === "first-empty" ? "No Drops yet" : "Reviewed results"}</p>`;
      case "empty-prompts": return '<div class="sheetlet">' + action("Remind me at 6 to call Mom", "reminder", "paper-btn") + '</div>';
      case "drop-review": return '<article class="surface-frame"><p class="crew-row"><span class="avatar">M</span> Mira · Reviewed</p><h4>Call Mom at 6:00 pm</h4>' +
          '<p>One reminder, today.</p>' + action("Yes, set reminder", "reminder", "paper-btn primary") + '</article>';
      case "work-feed": return '<article class="surface-frame"><p class="crew-row"><span class="avatar">M</span> Mira · Working</p><h4>Collect the November statements</h4><p>Step 3 of 6 · Northstar billing</p></article>';
      case "listen": return action("◖ Listen", "listen", "paper-btn");
      case "connection-ask": return '<div class="sheetlet"><b>Google Workspace · Needs sign-in</b><p>Review the account access for this Drop.</p>' +
        action("Connections", "connections", "paper-btn") + '</div>';
      case "abilities": return action("What I can do", "abilities", "paper-btn");
      case "connections": return action("Connections", "connections", "paper-btn");
      case "settings": return action("Settings", "settings", "paper-btn");
      case "theme": return '<span class="minor">Appearance and theme</span>';
      case "layout": return '<span class="minor">Tabs and verb placement</span>';
      case "display-mode": return modesLabel;
      case "thread": return title("Thread · this tab") + '<p>Ask about the open page.</p>' + action("Close Thread", "thread", "paper-btn");
      case "doors-sheet": return title("Magican rooms") + action("Close Doors", "doors", "paper-btn");
      case "expert": return title("Run details") + '<p>Steps, model tier, elapsed time and cost estimate.</p>';
      case "tape": return '<div class="tape"><b>Tape · Northstar statements</b><div class="reel"><span>01 · Open portal</span><span>02 · You · redacted</span><span>03 · Billing</span></div></div>';
      case "coach": return '<div class="sheetlet"><b>Tutor · step 2 of 5</b><p>Click Billing to find statement settings.</p></div>';
      case "cursor": return '<span class="minor">↖ Magican · named page cursor</span>';
      case "context-menu": return action("Ask about selection", "thread", "paper-btn");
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
      const closing = composition.entries[selected[0]].visible;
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
    win.dataset.mode = state.mode;
    win.dataset.scene = scene.id;
    for (const node of slotNodes.values()) node.replaceChildren();
    for (const entry of Object.values(entries)) {
      const slot = slotNodes.get(entry.slot);
      if (!entry.visible || !slot || (scene.audit && entry.id !== "design-controls")) continue;
      const part = document.createElement("div");
      part.dataset.element = entry.id;
      part.innerHTML = renderPart(entry, scene, entries);
      if (part.innerHTML) slot.append(part);
    }
    for (const node of slotNodes.values()) node.hidden = !node.hasChildNodes();
    for (const node of all(".topbar, .navbar, .strips, .loom, .side-panel, .edge, .handset-row, .system-surfaces, .omni", win))
      node.hidden = !node.querySelector("[data-slot]:not([hidden])");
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
        <td>${secure(item.owner)}</td><td>${secure(item.dependents.join(", ") || "No feature dependency recorded")}</td>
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
    "tab-overview": "s4-tabs", drops: "lite-feed", reminder: "first-yes",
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
  $("#win").addEventListener("click", event => {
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
