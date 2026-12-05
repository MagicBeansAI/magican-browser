/* Compare the data emitted by the shell's actual workspace and tab renderers. */
const MagicanWorkspaceParity = (() => {
  "use strict";
  const { screens, modes, compose } = MagicanShell;
  const { fixtures, workspace, isHome, feed, loom, tabsFor, browserTabs } = MagicanWorkspace;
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
      listen: entries.listen.visible, starters: entries["empty-prompts"].visible,
      star: entries["empty-star"].visible, mark: entries["launch-mark"].visible
    })).join("");
    const chrome = target === scene ? entries : compose(scene, mode, "proposed", [], model).entries;
    const tabs = chrome.tabs.visible ? browserTabs(scene, chrome, model.browserProfile) : "";
    return tabs + markup + loom(model, { open: true, sections: { tabs: false, fold: false } });
  }

  function audit(render = views) {
    const root = document.createElement("template");
    const rows = [];
    for (const scene of screens) {
      for (const [key, fixture] of Object.entries(fixtures)) {
        const model = workspace(scene, key);
        const expected = manifest(scene, model);
        const results = Object.entries(modes).map(([mode, label]) => {
          root.innerHTML = render(scene, mode, model);
          const actual = inspect(root.content);
          const findings = Object.keys(expected).flatMap(kind => compare(expected[kind], actual[kind], kind));
          const feeds = root.content.querySelectorAll(".workspace-feed");
          if (feeds.length !== 1 || feeds[0].dataset.source !== key) findings.push("Workspace feed missing, duplicated, or bound to a different state");
          if (needsSavedView(key) && text(feeds[0]?.querySelector(".workspace-saved")) !== "Saved") findings.push("Missing Saved label");
          return { label, findings };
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
    : `PASS · ${rows.length} screen and user-state pairs match in Lite, Work, and Power.`;
  const stateFilter = document.querySelector("#parity-state");
  const blockedFilter = document.querySelector("#parity-blocked");
  function render() {
    const filtered = rows.filter(row => (!stateFilter.value || row.key === stateFilter.value) &&
      (!blockedFilter.checked || row.results.some(result => result.findings.length)));
    document.querySelector("#parity-table tbody").innerHTML = filtered.map(row => `<tr>
      <th scope="row">${escape(row.scene)}<p class="coverage-route">${row.surface}</p></th><td>${escape(row.state)}</td>
      ${row.results.map(result => result.findings.length
        ? `<td class="issue"><b>Blocked</b><p>${result.findings.map(escape).join(" · ")}</p></td>`
        : `<td>${row.count} ${row.count === 1 ? "item" : "items"} · ${row.tabCount} ${row.tabCount === 1 ? "tab" : "tabs"}</td>`).join("")}</tr>`).join("") ||
      '<tr><td colspan="5">No differing items.</td></tr>';
  }
  stateFilter.addEventListener("change", render);
  blockedFilter.addEventListener("change", render);
  render();
  return { audit, views, readFeed, readTabs };
})();
