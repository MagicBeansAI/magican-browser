/* Compare the rendered workspace and the shell chrome across states. */
const MagicanWorkspaceParity = (() => {
  "use strict";
  const { screens, modes, elements, compose, workspaceStateOverrides } = MagicanShell;
  const { fixtures, workspace, isHome, hasBrowserTabs, feed, loom, tabsFor, browserTabs, dropPage, listenUnavailable } = MagicanWorkspace;
  const fields = ["title", "summary", "author", "status"];
  const text = node => node?.textContent.trim() || "";
  const escape = value => String(value).replace(/[&<>"']/g, char =>
    ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[char]);
  const fallback = screens.find(scene => scene.id === "base");
  const needsSavedView = key => key === "connecting" || key === "snapshot";

  function compare(expected, actual, label) {
    const problems = [];
    const actualById = new Map();
    for (const [id, ...values] of actual) {
      if (actualById.has(id)) problems.push(`Duplicate ${label} ${id}`);
      actualById.set(id, values);
    }
    for (const [id, ...want] of expected) {
      const have = actualById.get(id);
      if (!have) problems.push(`Missing ${label} ${id}`);
      else if (JSON.stringify(have) !== JSON.stringify(want)) problems.push(`Changed ${label} ${id}`);
      actualById.delete(id);
    }
    for (const id of actualById.keys()) problems.push(`Added ${label} ${id}`);
    if (!problems.length && expected.some(([id], index) => actual[index]?.[0] !== id)) problems.push(`Reordered ${label}s`);
    return problems;
  }

  function readFeed(root) {
    return Array.from(root.querySelectorAll("[data-workspace-item]"), element => [
      element.dataset.workspaceItem, ...fields.map(field => text(element.querySelector(`[data-workspace-field="${field}"]`)))
    ]);
  }

  function readTabs(root) {
    return Array.from(root.querySelectorAll("[data-browser-tab]"), node => [
      node.dataset.browserTab, text(node.querySelector(".t")) || node.getAttribute("aria-label"), node.classList.contains("active")
    ]);
  }

  function readControls(root) {
    return Array.from(root.querySelectorAll("[data-chrome-control]"), node => [
      node.dataset.chromeControl, node.closest("[data-slot]")?.dataset.slot,
      text(node).replace(/^◖\s*/, ""), node.disabled,
      text(root.querySelector(`[id=${JSON.stringify(node.getAttribute("aria-describedby") || "")}]`))
    ]);
  }

  const chromeEntry = entry => [entry.id, entry.visible, entry.slot, entry.label, entry.disabled, entry.disabledReason];

  function compareChrome(scene, mode, model, baseline, entries) {
    const projected = new Map(Object.values(baseline).map(entry => [entry.id, { ...entry }]));
    const exceptions = [];
    const findings = [];
    for (const rule of workspaceStateOverrides(scene, mode, model)) {
      const entry = projected.get(rule.id);
      const original = JSON.stringify(chromeEntry(entry));
      if (rule.op === "show" || rule.op === "hide") entry.visible = rule.op === "show";
      if (rule.op === "disable" || rule.op === "enable") {
        entry.disabled = rule.op === "disable";
        entry.disabledReason = entry.disabled ? rule.reason : "";
      }
      if (original !== JSON.stringify(chromeEntry(entry))) {
        if (rule.reason?.trim()) exceptions.push(`${entry.label} · ${rule.op} · ${rule.reason}`);
        else findings.push(`State override for ${entry.label} needs a reason`);
      }
    }
    findings.push(...compare([...projected.values()].map(chromeEntry), Object.values(entries).map(chromeEntry), "chrome element"));
    return { exceptions, findings };
  }

  function expectedControls(scene, mode, model) {
    const controls = [];
    if (hasBrowserTabs(scene)) controls.push(["drop-page", elements["drop-page"].slot, "Drop page", false, ""]);
    if (mode === "lite") {
      const reason = listenUnavailable(model);
      controls.push(["listen", elements.listen.slot, "Listen", Boolean(reason), reason]);
    }
    return controls;
  }

  function manifest(scene, model) {
    const source = needsSavedView(model.key) ? workspace(scene, "established") : model;
    return {
      item: source.items.map(item => [item.id, ...fields.map(key => item[key])]),
      tab: tabsFor(scene, source.browserProfile).map(tab => [tab.id, tab.t, tab.active]),
      starter: model.starters.map(id => [id, MagicanWorkspace.prompts[id].say]),
      crew: model.crew.map(agent => [agent.n, agent.r, model.statuses[agent.k]?.[0] || "", Boolean(model.statuses[agent.k] && model.statuses[agent.k][3] !== false)]),
      conversation: model.history.map(item => [item.id, item.t, item.m]),
      lane: model.lanes.map(item => [item.t, item.d]),
      app: model.apps,
      room: [["Home", "", false], ["Projects", String(model.projects || ""), false],
        ["Capture", model.capture ? "REC" : "", model.capture], ["Inbox", String(model.inbox || ""), Boolean(model.inbox)]]
    };
  }

  function inspect(root) {
    const map = (selector, project) => Array.from(root.querySelectorAll(selector), project);
    return {
      item: readFeed(root),
      tab: readTabs(root),
      starter: map("[data-workspace-action=starter]", node => [node.dataset.item, text(node)]),
      crew: map(".agentrow", node => [node.title, text(node.querySelector(".nm small")), text(node.querySelector(".st")), Boolean(node.querySelector(".wk"))]),
      conversation: map("[data-conversation]", node => [node.dataset.conversation, text(node.querySelector(".conversation-title")), text(node.querySelector(".cm"))]),
      lane: map(".lane", node => [node.title, text(node.querySelector(".lane-info span"))]),
      app: map(".appsrow .appicon", node => [node.title, text(node)]),
      room: map(".rooms .room.rm", node => [node.title, text(node.querySelector(".cnt")), Boolean(node.querySelector(".dotc"))])
    };
  }

  function views(scene, mode, model) {
    const target = isHome(scene) ? scene : fallback;
    const { entries } = compose(target, mode, "proposed", [], model);
    const mountedFeeds = ["drop-feed", "work-feed"].filter(id => entries[id].visible);
    const markup = mountedFeeds.map(() => feed(model, mode, {}, {
      listen: entries.listen, starters: entries["empty-prompts"].visible,
      star: entries["empty-star"].visible, mark: entries["launch-mark"].visible
    })).join("");
    const chrome = target === scene ? entries : compose(scene, mode, "proposed", [], model).entries;
    const tabs = chrome.tabs.visible ? browserTabs(scene, chrome, model.browserProfile) : "";
    const pageAction = chrome["drop-page"];
    const action = pageAction.visible ? `<div data-slot="${pageAction.slot}">${dropPage()}</div>` : "";
    return tabs + action + markup + loom(model, { open: true, sections: { tabs: false, fold: false } });
  }

  function audit(render = views, composeChrome = compose) {
    const root = document.createElement("template");
    const rows = [];
    for (const scene of screens) {
      const established = workspace(scene, "established");
      const baseline = Object.fromEntries(Object.keys(modes).map(mode =>
        [mode, compose(scene, mode, "proposed", [], established).entries]));
      for (const [key, fixture] of Object.entries(fixtures)) {
        const model = workspace(scene, key);
        const expected = manifest(scene, model);
        const results = Object.entries(modes).map(([mode, label]) => {
          root.innerHTML = render(scene, mode, model);
          const actual = inspect(root.content);
          const findings = Object.keys(expected).flatMap(kind => compare(expected[kind], actual[kind], kind));
          const chrome = composeChrome(scene, mode, "proposed", [], model).entries;
          const compared = compareChrome(scene, mode, model, baseline[mode], chrome);
          findings.push(...compared.findings, ...compare(expectedControls(scene, mode, model), readControls(root.content), "control"));
          const feeds = root.content.querySelectorAll(".workspace-feed");
          if (feeds.length !== 1 || feeds[0].dataset.source !== key) findings.push("Workspace feed missing, duplicated, or bound to a different state");
          if (needsSavedView(key) && text(feeds[0]?.querySelector(".workspace-saved")) !== "Saved") findings.push("Missing Saved label");
          return { label, findings, exceptions: compared.exceptions };
        });
        rows.push({ scene: scene.label, surface: isHome(scene) ? "Feed in view" : "Workspace via Home", key, state: fixture.label,
          count: expected.item.length, tabCount: expected.tab.length, results });
      }
    }
    return rows;
  }

  const rows = audit();
  const failures = rows.flatMap(row => row.results).filter(result => result.findings.length);
  const result = document.querySelector("#parity-status");
  result.dataset.blocking = String(Boolean(failures.length));
  result.textContent = failures.length
    ? `BLOCKED · ${failures.length} mode presentations differ from their shared fixture.`
    : `PASS · ${rows.length} screen and user-state pairs match in Lite, Work, and Power. Chrome matches across user states.`;
  const stateFilter = document.querySelector("#parity-state");
  const blockedFilter = document.querySelector("#parity-blocked");
  function render() {
    const filtered = rows.filter(row => (!stateFilter.value || row.key === stateFilter.value) &&
      (!blockedFilter.checked || row.results.some(result => result.findings.length)));
    document.querySelector("#parity-table tbody").innerHTML = filtered.map(row => `<tr>
      <th scope="row">${escape(row.scene)}<p class="coverage-route">${row.surface}</p></th><td>${escape(row.state)}</td>
      ${row.results.map(result => result.findings.length
        ? `<td class="issue"><b>Blocked</b><p>${result.findings.map(escape).join(" · ")}</p></td>`
        : `<td>${row.count} ${row.count === 1 ? "item" : "items"} · ${row.tabCount} ${row.tabCount === 1 ? "tab" : "tabs"}
          ${result.exceptions.length ? `<details><summary>Chrome · ${result.exceptions.length} declared ${result.exceptions.length === 1 ? "override" : "overrides"}</summary>
            <ul>${result.exceptions.map(reason => `<li>${escape(reason)}</li>`).join("")}</ul></details>` : "<p>Same chrome</p>"}</td>`).join("")}</tr>`).join("") ||
      '<tr><td colspan="5">No parity findings.</td></tr>';
  }
  stateFilter.addEventListener("change", render);
  blockedFilter.addEventListener("change", render);
  render();
  return { audit, views, readFeed, readTabs, readControls };
})();
