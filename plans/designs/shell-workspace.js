/* One workspace fixture per user state. Every presentation reads the same records. */
const MagicanWorkspace = (() => {
  "use strict";

  const study = MagicanStudy4;
  const { prompts, services, portrait } = MagicanFirstDaysData;
  const escape = value => String(value).replace(/[&<>"']/g, char =>
    ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[char]);
  const field = study.feedText;
  const emptyWorkspace = { items: [], crew: [], statuses: {}, history: [], lanes: [], apps: [], starters: [], inbox: 0, projects: 0 };
  const mira = { k: "M", n: "Mira", r: "your assistant" };
  const homeTab = { id: "home", t: "New tab", mg: true, action: "new-tab" };
  const readingTab = { id: "k", t: "Fieldnotes · Kyoto", f: "🌿", action: "web" };
  const browserProfiles = {
    established: [{ id: "mg", t: "Magican", pin: true, action: "new-tab" }, readingTab,
      { id: "l", t: "Linear · Roadmap", f: "◆" }, homeTab],
    fresh: [homeTab]
  };
  const isWebScene = scene => ["s4-browse", "s4-thread", "s4-left", "s4-inferred", "startup-web", "mobile-go"].includes(scene.id);
  const hasBrowserTabs = scene => !scene.audit && !scene.proposed.some(change => change.id === "tabs" && change.op === "hide" && !change.modes);
  const browserProfile = key => key === "onboarded" || key === "first-days" ? "fresh" : "established";

  function tabsFor(scene, profile, openedReading = false) {
    if (!hasBrowserTabs(scene)) return [];
    const tabs = browserProfiles[profile];
    const web = isWebScene(scene);
    const opened = profile === "fresh" && (web || openedReading) ? [...tabs, readingTab] : tabs;
    return opened.map(tab => ({ ...tab, active: tab.id === (web ? "k" : "home") }));
  }

  function browserTabs(scene, entries, profile, openedReading) {
    const tabs = tabsFor(scene, profile, openedReading).map(tab => study.tab({ ...tab, browser: true,
      d: tab.id === "home" ? profile === "established" ? "app" : null : entries["tab-badges"].visible ? "you" : null }, tab.active));
    if (entries["purpose-chips"].visible)
      tabs.push(study.tab({ chip: true, c: "#4ecdc4", n: 3, t: "Kyoto", action: "tab-overview" }));
    return tabs.join("");
  }

  function starterItem(id) {
    const prompt = prompts[id];
    return {
      id: "first-" + id, title: prompt.title, summary: prompt.summary, author: prompt.who,
      mark: { Mira: "M", Vera: "E", Sleuth: "S" }[prompt.who], source: "First days", result: prompt.result,
      status: prompt.service ? "Needs sign-in" : prompt.yes ? "Waiting on you" : "Delivered",
      kind: prompt.service || prompt.yes ? "waiting" : "delivered", connection: services[prompt.service],
      confirm: !prompt.service && prompt.confirm, receipt: prompt.receipt,
      controls: [[prompt.service ? "Review access" : prompt.yes || "Read", "primary", null,
        prompt.service ? "connection" : prompt.yes ? "review" : "details"], ["Later", "", null, "later"]]
    };
  }

  const firstItems = ["reminder", "learn", "inbox"].map(starterItem);
  const established = {
    label: "Established workspace", greeting: "Good morning, Gourav",
    items: study.FEED, crew: study.CREW, statuses: study.crewState({ lanes: [] }), history: study.CONVS,
    lanes: [study.L.sleuth, study.L.digest], apps: study.APPS, starters: [], inbox: 2, projects: 7
  };
  const saved = {
    ...established, saved: true,
    statuses: Object.fromEntries(established.crew.map(agent => [agent.k,
      ["Last seen · 09:41", "var(--ink-3)", "var(--fg-2)", false]]))
  };
  const fixtures = {
    established,
    onboarded: {
      ...emptyWorkspace, label: "Newly onboarded", greeting: "Say what you need.",
      crew: [mira], statuses: { M: ["Available", "var(--you-dim)", "var(--fg)"] }, starters: Object.keys(prompts)
    },
    "first-days": {
      ...emptyWorkspace, label: "First days", greeting: "Good morning",
      items: firstItems, crew: [mira, { k: "E", n: "Vera", r: "email and messages" }],
      statuses: { M: ["Available", "var(--you-dim)", "var(--fg)"], E: ["Needs sign-in", "var(--needs)", "#2a1a00", false] },
      history: firstItems.map(item => ({ id: item.id, t: item.title, m: "Drop" })),
      starters: ["gift", "trip", "whatsapp", "telegram"], inbox: 2
    },
    connecting: {
      ...saved, label: "Engine connecting", readiness: "Connecting · saved at 09:41"
    },
    snapshot: {
      ...saved, label: "Saved snapshot", readiness: "Saved workspace · 09:41"
    }
  };

  const isHome = scene => !scene.audit && (scene.id === "base" || scene.proposed.some(change =>
    change.op === "show" && ["drop-feed", "work-feed"].includes(change.id)));
  const initialState = scene => scene.id === "first-empty" ? "onboarded"
    : scene.group === "First days" ? "first-days"
    : scene.id === "startup-home" || scene.id === "startup-web" ? "connecting" : "established";

  function workspace(scene, key, interaction = {}) {
    const fixture = fixtures[key];
    const added = interaction.added || [];
    const additions = added.map(starterItem);
    const busy = key === "established" && ["s4-wheel", "s4-circle"].includes(scene.id);
    const addedWaiting = additions.filter(item => item.kind === "waiting").length;
    const confirmedWaiting = [...fixture.items, ...additions].filter(item => item.kind === "waiting" && interaction.confirmed?.has(item.id)).length;
    const items = [...fixture.items, ...additions].map(item => {
      if (interaction.confirmed?.has(item.id)) return { ...item, status: "Confirmed", kind: "delivered" };
      if (interaction.deferred?.has(item.id)) return { ...item, status: "Saved for later", kind: "look" };
      return item;
    });
    return {
      ...fixture, key, items, browserProfile: browserProfile(key),
      history: [...fixture.history, ...additions.map(item => ({ id: item.id, t: item.title, m: "Drop" }))],
      inbox: fixture.inbox + Number(busy) + addedWaiting - confirmedWaiting,
      capture: key === "established" && scene.id === "s4-capture",
      lanes: busy ? [study.L.run, study.L.sleuth, study.L.digest] : fixture.lanes,
      statuses: busy ? study.crewState({ lanes: ["run"] }) : fixture.statuses,
      starters: fixture.starters.filter(id => !added.includes(id))
    };
  }
  const button = (label, action, { id = "", css = "paper-btn", extra = "" } = {}) =>
    `<button type="button" class="${css}" data-workspace-action="${action}"${id ? ` data-item="${escape(id)}"` : ""}${extra ? " " + extra : ""}>${escape(label)}</button>`;
  const dropPage = () => '<button type="button" class="mbtn" data-action="drop-page" data-chrome-control="drop-page">Drop page</button>';
  const listenUnavailable = model => model.saved ? "Available when Magican connects." :
    model.items.length ? "" : "Available after your first Drop.";
  const still = '<img src="brand/mark-onboarding-still.svg" alt="">';

  function starters(model, showStar) {
    if (!model.starters.length) return "";
    const lively = model.key === "onboarded" && !model.items.length;
    return `<section class="drop-unit sheetlet workspace-starters" aria-label="Start a Drop">
      ${lively && showStar ? `<button type="button" class="story-mark" data-workspace-action="star" aria-label="Say hello to the star">${portrait}</button>` : ""}
      <h4>${lively ? "Say what you need." : "Try another Drop"}</h4>
      ${lively ? "<p>Say one of these or type it in the omnibar.</p>" : ""}
      <div class="actions">${model.starters.map(id => button(prompts[id].say, "starter", { id })).join("")}</div>
      <button type="button" class="paper-btn" data-action="abilities">What I can do</button></section>`;
  }

  function controls(item, interaction, mode) {
    const { id } = item;
    if (interaction.confirmed?.has(id))
      return `<p class="workspace-receipt" role="status">${escape(item.receipt || "Confirmed in this preview.")}</p>`;
    if (interaction.deferred?.has(id)) return '<p class="workspace-receipt" role="status">Saved for later.</p>';
    const buttons = item.controls.map(([label, style, , action]) =>
      button(mode === "lite" && action === "review" ? "Review" : label, action,
        { id, css: mode === "lite" ? "paper-btn" + (style ? " primary" : "") : "mgbtn " + style,
          extra: interaction.readOnly && ["review", "connection", "later", "reply"].includes(action) ? "disabled" : "" })).join("");
    const decision = interaction.pending === id && item.confirm ?
      `<aside class="auth" aria-label="Review this decision"><b>Review this decision</b><p>${escape(item.confirm)}</p>
        <div class="actions">${button("Yes, confirm", "confirm", { id, css: "paper-btn primary" })}${button("Cancel", "cancel", { id })}</div></aside>` : "";
    const access = interaction.pending === id && item.connection ?
      `<aside class="auth" aria-label="Review account access"><b>${escape(item.connection.name)}</b><p>${escape(item.connection.why)}</p>
        <details><summary>Access and how to disconnect</summary><p>${escape(item.connection.grant)} ${escape(item.connection.revoke)}</p></details>
        <div class="actions"><button type="button" class="paper-btn" data-action="directory:Sign-ins">Connections</button>${button("Skip for now", "later", { id })}</div></aside>` : "";
    const details = interaction.details === id ?
      `<div class="workspace-item-details"><b>${escape(item.source)}</b><p>${escape(item.result?.join(" · ") || item.progress || item.run?.progress || item.summary)}</p></div>` : "";
    return buttons + decision + access + details;
  }

  function liteCard(item, interaction) {
    const result = item.result ? `<div class="surface-middle"><div class="sheetlet"><p class="eyebrow">${escape(item.result[0])}</p>
      <h4>${escape(item.result[1])}</h4><p>${escape(item.result[2])}</p></div></div>` : "";
    return `<div class="drop-unit"><article class="surface-frame" data-workspace-item="${escape(item.id)}">
      <header><p class="byline"><span class="avatar" style="--avatar:${study.AVC[item.mark] || "#2b2522"}" aria-hidden="true">${escape(item.mark)}</span>
        ${field("author", item.author, "b")}${field("status", item.status)}</p>
        ${field("title", item.title, "h4")}${field("summary", item.summary, "p")}</header>
      ${result}<div class="decision"><div class="actions">${controls(item, interaction, "lite")}</div></div>
      <details><summary>How it did it</summary><p>${escape(item.source)}${item.progress ? " · " + escape(item.progress) : ""}</p></details>
    </article></div>`;
  }

  function feed(model, mode, interaction = {}, section = {}) {
    if (model.readiness) interaction = { ...interaction, readOnly: true };
    const working = model.items.filter(item => item.kind === "working").length;
    const status = model.saved ? `<span class="workspace-startup-cue" role="status"><span class="workspace-saved">Saved</span> ${escape(model.readiness)}</span>`
      : model.key === "established" ? `New tab · <b>magican://home</b> · ${model.inbox} ${model.inbox === 1 ? "thing waits" : "things wait"} on you, ${working} ${working === 1 ? "is" : "are"} working`
      : model.items.length ? `${model.items.length} Drops in this workspace` : "No Drops yet";
    const suggestions = section.starters === false ? "" : starters(model, section.star !== false);
    const mark = section.mark ? `<span class="workspace-feed-mark">${still}</span>` : "";
    if (mode !== "lite") {
      const top = model.key === "established" ? undefined : "";
      return `<div class="workspace-feed" data-source="${model.key}">
        ${study.home({ items: model.items, controls: item => controls(item, interaction, mode), greeting: model.greeting,
          subtitle: status, top, mark, starters: suggestions, power: mode === "power", inbox: model.inbox })}
      </div>`;
    }

    const count = model.readiness ? "" : model.inbox ? model.inbox + " waiting" : model.items.length ? model.items.length + " Drops" : "No Drops yet";
    const listening = section.listen?.visible && !section.listen.disabled;
    const current = listening && model.items.find(item => item.id === interaction.listening);
    const listen = section.listen?.visible ?
      button(current ? "◖ Stop Listen" : "◖ Listen", "listen", { extra: `data-chrome-control="listen" aria-pressed="${!!current}"${
        section.listen.disabled ? ' disabled aria-describedby="workspace-listen-reason"' : ""}` }) : "";
    const listenReason = section.listen?.visible && section.listen.disabled ?
      `<small id="workspace-listen-reason">${escape(section.listen.disabledReason)}</small>` : "";
    return `<div class="live-drops workspace-feed" data-source="${model.key}"><div class="drop-column">
      <header class="drop-head">
        <div class="drop-head-row"><div class="drop-name">${mark}
          <h3>Drops</h3>${count ? `<span class="drop-count"><i></i>${count}</span>` : ""}</div>
          <div class="drop-controls workspace-listen" data-slot="stage.listen">${listen}${listenReason}</div></div>
        ${current ? `<div class="drop-meta"><span class="drop-live" role="status">${escape(current.title)}. ${escape(current.summary)}</span>
          ${button("Next Drop", "listen-next")}</div>` : model.saved ? `<p class="drop-live">${status}</p>` : ""}
      </header><div class="drop-stack" aria-label="Drops">${model.items.map(item => liteCard(item, interaction)).join("")}${suggestions}</div>
    </div></div>`;
  }

  const roomActions = { home: "new-tab", projects: "directory:Projects", capture: "directory:Capture", inbox: "directory:/attention" };
  function loom(model, opts = {}) {
    const roomItems = study.ROOMS.map(item => ({
      ...item, action: roomActions[item.id], count: item.id === "projects" ? model.projects : undefined
    }));
    const savedLabel = model.saved ? '<p class="lsect workspace-saved-loom"><span class="workspace-saved">Saved</span> · 09:41</p>' : "";
    return savedLabel + study.loom({ roomItems, counts: { inbox: model.inbox, capture: model.capture },
      crew: model.crew, statuses: model.statuses, lanes: model.lanes, history: model.history, apps: model.apps, ...opts });
  }

  return { fixtures, workspace, isHome, isWebScene, hasBrowserTabs, tabsFor, browserTabs, initialState, feed, loom, prompts, dropPage, listenUnavailable };
})();
