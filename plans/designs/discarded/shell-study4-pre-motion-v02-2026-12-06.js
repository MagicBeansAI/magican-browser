/* Study 4 browser fixtures and component markup from ed17d0ff98f7a9. */
const MagicanStudy4 = (() => {
  "use strict";
  const RING_C = 2 * Math.PI * 14;
  const ring = (state, pct, label, where) => `
    <span class="ring ${state}">
      <svg viewBox="0 0 34 34"><circle class="track" cx="17" cy="17" r="14" fill="none" stroke-width="3"/>
      <circle class="arc" cx="17" cy="17" r="14" fill="none" stroke-width="3" stroke-dasharray="${RING_C}" stroke-dashoffset="${RING_C * (1 - pct)}"/></svg>
      ${label}${where ? `<span class="where">${where}</span>` : ""}
    </span>`;
  const kyoto = (mark = false) => `
    <article class="kyoto">
      <div class="cat">Japan travel · Walking guides</div>
      <h3>A quiet morning in eastern Kyoto</h3>
      <div class="by">By Elena Vance · Updated November 2026 · 8 min read</div>
      <p>Start by the canal before the shops open. The stone lanes get quieter as you head north toward the old aqueduct, where early mist clings to the temple roofs.</p>
      <div class="hero"></div>
      <p><span class="${mark ? "src" : ""}">Start at Keage Station at 7:30, reach the Nanzen-ji gardens by 8:15 and finish on the Philosopher's Path before ten.</span> Unlike the bus corridors of central Gion, the eastern canal route keeps a walking pace.</p>
      <p>By ten, the small kissaten along the water begin roasting. Take a seat overlooking the canal garden before the midday groups arrive.</p>
    </article>`;

  const AVC = { M: "#ff6b6b", S: "#8b7ec8", E: "#3aa39a", P: "#e29a3b", V: "#5b7fd6", PR: "#3f8f6e" };
  const avs = (...ks) => `<span class="avs">${ks.map(k => `<i style="background:${AVC[k]}">${k[0]}</i>`).join("")}</span>`;
  const FEED = [
    {
      id: "november-books", author: "Magican", mark: "M", source: "Close November books · 8:55", kind: "discuss", status: "Discussing",
      title: "What's still missing for November?",
      summary: "Only Northstar's statements. Linear and Atlas Hosting are already in Results. I can fetch them from the portal; you'd need to sign in once.",
      progress: "2 of 3 vendors in Results",
      steps: [["✓", "Linear · team seats", "Results"], ["✓", "Atlas Hosting · compute", "Results"], ["○", "Northstar · 3 statements", "not started"]],
      meta: "$0.01 · 2m", avatars: ["M"], run: { progress: "2 of 3 vendors in Results", budget: "$0.01 · 2m" },
      controls: [["Do it", "primary", 3, "review"], ["Reply", "", null, "reply"], ["Later", "", null, "later"]],
      confirm: "Fetch the three Northstar statements. Magican will pause for your sign-in."
    },
    {
      id: "arjun-budget-reply", author: "Envoy", mark: "E", source: "Mail · Arjun Mehta · 8:31", kind: "waiting", status: "Waiting on you",
      title: "Approve the reply to Arjun about the Q4 budget",
      summary: "“Thanks Arjun. Holding Q4 at $41k works if we move the egress spend to the committed-use plan. I'll confirm numbers after Thursday's close.”",
      meta: "$0.02 · drafted 24m ago", avatars: ["E"], run: { progress: "Draft ready for review", budget: "$0.02" },
      quote: true, controls: [["Approve & send", "primary", null, "review"], ["Edit", "", null, "reply"], ["Later", "", null, "later"]],
      confirm: "Send the shown reply to Arjun Mehta."
    },
    {
      id: "egress-comparison", author: "Sleuth", mark: "S", source: "Cheaper egress options · started 9:02", kind: "working", status: "Working",
      title: "Comparing egress pricing across 3 providers", summary: "Now reading cloud.google.com/vpc/network-pricing · step 4 of 7", emphasis: "cloud.google.com/vpc/network-pricing",
      progress: "1 of 3 tasks finished",
      steps: [["✓", "Pull last 4 AWS invoices", "$0.03"], ["◐", "Compare egress pricing", "lane · no tab"], ["○", "Write recommendation", "queued"]],
      meta: "$0.09 · 11m", avatars: ["S", "M"], run: { progress: "Step 4 of 7 · comparing provider pricing", budget: "$0.09 · 11m" },
      controls: [["Watch lane", "", null, "details"], ["Reply", "", null, "reply"], ["Later", "", null, "later"]]
    },
    {
      id: "egress-briefing", author: "Sleuth", mark: "S", source: "Weekly SaaS spend · 7:00", kind: "delivered", status: "Delivered",
      title: "AWS data egress is up 38% this week", summary: "The nightly export job started copying full tables on 24 Nov. Everything else is flat.",
      meta: "Briefing · 4 receipts · $0.06", avatars: ["S"], spark: true,
      run: { progress: "Briefing delivered · 4 receipts", budget: "$0.06" },
      controls: [["Read", "", null, "details"], ["Reply", "", null, "reply"], ["Later", "", null, "later"]]
    },
    {
      id: "weekly-finance-sync", author: "Calendar", mark: "◷", source: "in 40 min", kind: "look", status: "Upcoming",
      title: "Weekly finance sync · 11:00 · Google Meet", summary: "Priya, Arjun and 2 others. Capture can listen to that tab only.",
      controls: [["Join & capture", "teal", 8, "review"], ["Later", "", null, "later"]],
      confirm: "Join the finance sync and start capture for that tab."
    },
    {
      id: "kyoto-walk", author: "Magican", mark: "M", source: "from your tabs", kind: "look", status: "Worth a look",
      title: "One Kyoto walking route fits before your 10:30 call",
      summary: "You read three Kyoto guides yesterday. Keage → Nanzen-ji → Philosopher's Path, done by 9:45.",
      why: "Made from your browsing · stays on this device · turn off in Settings",
      controls: [["Open thread", "", 2, "details"], ["Later", "", null, "later"]]
    },
    {
      id: "vendor-shortlist", author: "Priya's Magican", mark: "PR", source: "shared with you · yesterday", kind: "look", status: "Peer",
      title: "Vendor shortlist tape · 9 steps",
      summary: "Priya shared the run that built her vendor shortlist. You can watch and comment on it, but not run it.",
      run: { progress: "Shared tape · 9 steps · watch access" },
      controls: [["Watch tape", "", 11, "details"], ["Later", "", null, "later"]]
    }
  ];

  const feedText = (field, value, tag = "span") => `<${tag} data-workspace-field="${field}">${escape(value)}</${tag}>`;
  function workCard(item, { controls, power = false } = {}) {
    const { id, title, summary, author, status, kind, mark, source, meta, avatars, progress, steps, quote, spark, why } = item;
    const description = item.emphasis ? `<p data-workspace-field="summary">${escape(summary).replace(escape(item.emphasis), `<b>${escape(item.emphasis)}</b>`)}</p>`
      : feedText("summary", summary, quote ? "blockquote" : "p");
    return `<article class="post${kind === "waiting" ? " needs" : ""}" data-workspace-item="${escape(id)}">
      <span class="pav" style="background:${AVC[mark] || "#2b2522"}">${escape(mark)}</span>
      <div>
        <div class="head">${feedText("author", author, "b")}· ${escape(source)}<span class="sp"></span><span class="stp ${kind}">${feedText("status", status)}</span></div>
        ${feedText("title", title, "strong")}
        ${kind === "discuss" ? `<div class="xch"><div><b>You</b>${escape(title)}</div><div><b>Magican</b>${feedText("summary", summary)}</div></div>` : description}
        ${steps ? `<div class="work"><div class="sum">${escape(progress)}</div>${steps.map(([symbol, label, value]) =>
          `<div class="wrow"><span class="s">${symbol}</span><span>${escape(label)}</span><span class="${value === "lane · no tab" ? "lanechip" : "m"}">${escape(value)}</span></div>`).join("")}</div>` : ""}
        ${spark ? '<svg class="spark" viewBox="0 0 300 44" preserveAspectRatio="none" aria-hidden="true"><polyline fill="none" stroke="#e8505b" stroke-width="2" points="0,34 40,32 80,33 120,31 160,30 200,29 230,18 260,12 300,8"/><line x1="230" y1="0" x2="230" y2="44" stroke="#f0e6da" stroke-dasharray="3 3"/></svg>' : ""}
        ${why ? `<span class="why">${escape(why)}</span>` : ""}
        ${power && item.run ? `<dl class="workspace-run"><dt>Run detail</dt><dd>${escape(item.run.progress)}</dd>${item.run.budget ? `<dt>Budget and time</dt><dd>${escape(item.run.budget)}</dd>` : ""}</dl>` : ""}
        <div class="foot">${avatars ? avs(...avatars) : ""}${meta ? `<span class="meta">${escape(meta)}</span>` : ""}<span class="sp"></span>
          ${controls ? controls(item) : item.controls.map(([label, css, goto]) => `<button class="mgbtn${css ? " " + css : ""}"${goto === null ? "" : ` data-goto="${goto}"`}>${escape(label)}</button>`).join("")}</div>
      </div>
    </article>`;
  }

  const home = ({ items = FEED, controls, power, greeting = "Good morning, Gourav",
    subtitle = 'New tab · <b>magican://home</b> · 2 things wait on you, 1 is working',
    top, starters = "", mark = "", inbox = 2 } = {}) => `
    <div class="nt"><div class="nt-col">
      ${mark}
      <div class="nt-greet">${escape(greeting)}</div>
      <div class="nt-sub">${subtitle}</div>
      ${top ?? `<div class="fakebox">
        <div class="fb-verbs"><span class="on">Go</span><span>Do</span><span>Teach</span></div>
        <div class="ph">Type a URL, ask Magican anything, or give it a job…</div>
        <div class="fb-sugg">
          <button data-goto="3"><b>Do</b>collect the missing Northstar statements</button>
          <button><b>Do</b>why did AWS egress jump?</button>
          <button data-goto="9"><b>Teach</b>budget alerts in Northstar</button>
        </div>
      </div>
      <div class="feed-h"><span class="on">All</span><span>Waiting on you${inbox ? `<em>${inbox}</em>` : ""}</span><span>Working</span><span>For you</span><span>Worth a look</span></div>
      <div class="updates"><button>↑ Show 2 updates</button></div>`}
      ${items.map(item => workCard(item, { controls, power })).join("")}
      ${starters}
    </div></div>`;
  const threadAsk = () => `
    <div class="th-wrap">
      <div class="th-head"><span class="ctx">🌿 Fieldnotes · this tab</span><span class="sp"></span><button class="ib" title="History">🕘</button><button class="ib" title="Pop out to magican://chat">↗</button></div>
      ${bindRow("tab")}
      <div class="th-body">
        <div class="bub me">What's the walking route, and is it doable before a 10:30 call?</div>
        <div class="bub ai">Yes, with about 40 minutes to spare. From the highlighted paragraph:<ol><li><b>Keage Station</b> · 7:30</li><li><b>Nanzen-ji gardens</b> · 8:15</li><li><b>Philosopher's Path</b> · done by 9:45</li></ol></div>
        <div class="acts"><button class="mgbtn">Save to Notes</button><button class="mgbtn">Add to Kyoto map</button><button class="mgbtn teal">Make it a task</button></div>
        <div class="bub ai" style="font-size:12px;color:var(--mg-ink-2)">Answers that cite the page underline their source in it. Selecting text and pressing ⌘\ starts a thread scoped to that selection.</div>
      </div>
      <div class="th-comp"><div class="box"><span>Reply, or @sleuth to research…</span><span class="tc"><i class="on">Talk</i><i>Code</i></span></div></div>
    </div>`;
  const threadCapture = () => `
    <div class="th-wrap">
      <div class="th-head"><span class="ctx"><span class="recdot" style="width:7px;height:7px"></span> Weekly finance sync · live</span><span class="sp"></span><button class="ib" title="Pop out">↗</button></div>
      ${bindRow("meeting")}
      <div class="th-body">
        <div class="note-live"><div class="k">Live notes</div><p>Close November on Thursday if Northstar statements arrive by Wednesday.</p><p>AWS egress spike: Arjun to check the data export job.</p></div>
        <div class="note-live"><div class="k">Action items</div>
          <div class="todo"><i></i><span>Pull Northstar statements by Wed</span><button class="mgbtn teal" data-goto="3">Do it</button></div>
          <div class="todo"><i></i><span>Arjun: check export job</span><button class="mgbtn">Assign</button></div>
          <div class="todo"><i></i><span>Book close review, Thu 3pm</span><button class="mgbtn">Schedule</button></div>
        </div>
        <div class="bub ai" style="font-size:12px;color:var(--mg-ink-2)">When the call ends, the notes go to <b>Notes</b> and the meeting thread, the same places <code>/observe</code> uses today.</div>
      </div>
      <div class="th-comp"><div class="box"><span>Ask about this meeting…</span></div></div>
    </div>`;

  const bindRow = (on) => `<div class="th-bind">bound to ${["tab", "selection", "task", "meeting", "lesson", "app", "nothing"].filter(b => b === on || ["selection", "nothing"].includes(b) || (on === "tab" && b === "task")).map(b => `<span class="${b === on ? "on" : ""}">${{ tab: "this tab", selection: "a selection", task: "the task", meeting: "the meeting", lesson: "the lesson", app: "this app", nothing: "nothing (new)" }[b]}</span>`).join("")}</div>`;
  const threadTask = () => `
    <div class="th-wrap">
      <div class="th-head"><span class="ctx">✦ Collect Nov invoices · task</span><span class="sp"></span><button class="ib" title="Open the tape">▤</button><button class="ib" title="Pop out">↗</button></div>
      ${bindRow("task")}
      <div class="th-body">
        <div class="bub me">collect November statements from Northstar and file them</div>
        <div class="bub ai">Running in a lane on your <b>work</b> worktree. Step 3 of 6. I'll stop at any sign-in or if there are more than 10 files.</div>
        <div class="acts"><button class="mgbtn">Take the wheel</button><button class="mgbtn">Pause</button><button class="mgbtn teal" data-goto="6">Open the tape</button></div>
        <div class="bub ai" style="font-size:12px;color:var(--mg-ink-2)">Same Thread as everywhere else. Opened on a lane, it's the task's conversation: plan, progress, and replies that change the run.</div>
      </div>
      <div class="th-comp"><div class="box"><span>Change the plan, or ask about the run…</span><span class="tc"><i class="on">Talk</i><i>Code</i></span></div></div>
    </div>`;
  const threadLesson = () => `
    <div class="th-wrap">
      <div class="th-head"><span class="ctx">◇ Budget alerts · lesson 2/5</span><span class="sp"></span><button class="ib" title="Pop out">↗</button></div>
      ${bindRow("lesson")}
      <div class="th-body">
        <div class="bub me">teach me to set a budget alert in Northstar</div>
        <div class="bub ai"><ol><li>Open Alerts</li><li><b>Click “New alert”</b> ← you're here</li><li>Pick a threshold</li><li>Choose who's notified</li><li>Save and test</li></ol></div>
        <div class="acts"><button class="mgbtn">Show me</button><button class="mgbtn">Copilot: do it</button><button class="mgbtn">Why here?</button></div>
      </div>
      <div class="th-comp"><div class="box"><span>Ask Tutor anything about this step…</span><span class="tc"><i class="on">Tutor</i><i>Copilot</i></span></div></div>
    </div>`;
  const threadApp = () => `
    <div class="th-wrap">
      <div class="th-head"><span class="ctx">▤ Invoices · app</span><span class="sp"></span><button class="ib" title="Pop out">↗</button></div>
      ${bindRow("app")}
      <div class="th-body">
        <div class="bub me">why is November higher than October?</div>
        <div class="bub ai">Compute went from $1,180 to $1,420 (INV-1102). Everything else is flat. The app's data comes from the kept tape, frame 05.</div>
        <div class="acts"><button class="mgbtn">Show INV-1102</button><button class="mgbtn teal">Collect now</button></div>
      </div>
      <div class="th-comp"><div class="box"><span>Ask about this app's data…</span></div></div>
    </div>`;
  const threadHome = () => `
    <div class="th-wrap">
      <div class="th-head"><span class="ctx">💬 New conversation</span><span class="sp"></span><button class="ib" title="History">🕘</button></div>
      ${bindRow("nothing")}
      <div class="th-body">
        <div class="bub ai" style="font-size:12.5px;color:var(--mg-ink-2)">Opened on the new tab there's nothing to bind to, so the Thread starts a fresh conversation. It's saved under <b>Conversations</b> in the Loom like any other.</div>
      </div>
      <div class="th-comp"><div class="box"><span>Ask anything, or @sleuth to research…</span><span class="tc"><i class="on">Talk</i><i>Code</i></span></div></div>
    </div>`;
  const contextMenu = (ask = 'data-goto="2"') => `
        <div class="ctxmenu" style="left:34%;top:46%" role="menu" aria-label="Right-click menu">
          <div class="dim"><span>Copy</span><span>⌘C</span></div><div class="dim"><span>Look Up “Keage Station…”</span></div><div class="dim"><span>Search the web for “Keage Station…”</span></div><hr>
          <button class="mgi first" ${ask}><span class="l"><span class="mglogo">M</span>Ask Magican about this page</span><span>⌘\\</span></button>
          <div class="mgi"><span class="l"><span class="mglogo">M</span>Magican</span><span>▸</span></div>
          <div class="mgi"><span class="l"><span class="mglogo">M</span>Save selection to Magican Notes</span></div><hr>
          <div class="dim"><span>Inspect</span></div>
        </div>`;
  const ROOMS = [
    { id: "home", ic: "⌂", t: "Home" }, { id: "projects", ic: "▦", t: "Projects", count: 7 },
    { id: "capture", ic: "◉", t: "Capture" }, { id: "inbox", ic: "✉", t: "Inbox" },
  ];
  const L = {
    sleuth: { s: "done", p: 1, l: "S", t: "Weekly SaaS briefing", d: "Sleuth · in Briefing" },
    digest: { s: "sleep", p: .3, l: "⟳", t: "Spend digest", d: "Routine · Fri 08:00" },
    run: { s: "agent", p: .35, l: "M", t: "Collect Nov invoices", d: "Running · step 3 of 6 · worktree: work", thumb: true },
    needs: { s: "needs", p: .4, l: "M", t: "Collect Nov invoices", d: "Paused · needs your sign-in" },
    drive: { s: "you", p: .45, l: "M", t: "Collect Nov invoices", d: "You hold the wheel" },
    go: { s: "agent", p: .8, l: "M", t: "Collect Nov invoices", d: "Running · downloading 3 PDFs", thumb: true },
    done: { s: "done", p: 1, l: "M", t: "Collect Nov invoices", d: "Completed · 3 PDFs in Results" },
    monthly: { s: "sleep", p: .1, l: "⟳", t: "Northstar invoices", d: "Routine · 1st, 09:00 · Mac mini", where: "MM" },
    cap: { s: "rec", p: .5, l: "◉", t: "Weekly finance sync", d: "Capture · this tab · 23 min" },
    tutor: { s: "you", p: .4, l: "T", t: "Lesson: budget alerts", d: "Tutor · step 2 of 5 · you drive" },
    remote: { s: "needs", p: .4, l: "M", t: "Northstar invoices · Dec", d: "On Studio Mac mini · needs you", where: "MM" },
    priya: { s: "agent", p: .6, l: "P", t: "Vendor shortlist", d: "Priya's Magican · shared tape", where: "PR" },
  };

  const CREW = [
    { k: "M", n: "Magican", r: "your assistant" },
    { k: "S", n: "Sleuth", r: "research" },
    { k: "E", n: "Envoy", r: "mail & messages" },
    { k: "P", n: "Pilot", r: "phone & Mac apps" },
    { k: "V", n: "VibeDev", r: "builds things" },
  ];
  const CONVS = [
    { id: "kyoto", t: "Kyoto morning route", i: "🌿", m: "tab" },
    { id: "books", t: "Close November books", i: "", m: "8:55" },
    { id: "northstar", t: "Northstar statements", i: "✦", m: "lane" },
    { id: "egress", t: "Cheaper egress options", i: "", m: "9:02" },
    { id: "landing", t: "Landing page copy", i: "", m: "Mon" },
  ];
  function crewState(s, laneKeys) {
    const keys = laneKeys || s.lanes;
    const m = keys.some(k => k === "needs" || k === "remote") ? ["needs you", "var(--needs)", "#2a1a00"]
      : keys.some(k => k === "run" || k === "go") ? ["working", "var(--agent)", "#fff"]
      : keys.includes("drive") ? ["you drive", "var(--you)", "#04241a"]
      : keys.includes("cap") ? ["listening", "var(--rec)", "#fff"] : null;
    return {
      M: m, S: ["working", "var(--done)", "#06203d"], E: ["1 waiting", "var(--needs)", "#2a1a00"],
      P: null, V: null,
    };
  }

  const DRV_LABEL = { you: "You", agent: "Magican", needs: "Needs you", done: "Done", peer: "MM", app: "App", rec: "REC" };
  const APPS = [["Invoices", "▤"], ["Notes", "✎"], ["VibeDev", "⌘"], ["Lessons", "◇"]];
  const escape = value => String(value ?? "").replace(/[&<>"']/g, char =>
    ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[char]);

  function tab(item, active, runDriver) {
    const action = item.action ? ` data-action="${escape(item.action)}"` : "";
    const tag = action ? "button" : "div";
    const attrs = (action ? ' type="button"' + action : "") +
      (item.browser ? ` data-browser-tab="${escape(item.id)}"${active ? ' aria-current="page"' : ""}` : "");
    if (item.pin) return `<${tag}${attrs} class="tab pin ${active ? "active" : ""}" title="Magican" aria-label="Magican"><span class="mglogo">M</span></${tag}>`;
    if (item.chip) return `<${tag}${attrs} class="tab pchip ${item.cur ? "cur" : ""}" title="${escape(item.t)}"><i style="background:${item.c}"></i>${escape(item.t)}<b>${item.n}</b></${tag}>`;
    const driver = item.run && runDriver ? runDriver : item.d;
    return `<${tag}${attrs} class="tab ${active ? "active" : ""} ${item.run ? "run" : ""} ${driver === "needs" ? "needs-state" : ""}">
        ${item.mg ? '<span class="mglogo">M</span>' : `<span class="fav">${escape(item.f)}</span>`}<span class="t">${escape(item.t)}</span>
        ${driver ? `<span class="drv ${driver}">${DRV_LABEL[driver]}</span>` : ""}</${tag}>`;
  }

  function room({ id, ic, t, count, kind, action, attributes = "" }, active) {
    const counter = count ? `<span class="cnt ${kind || ""}">${escape(count)}</span>` : "<span></span>";
    const dot = kind === "warn" || kind === "rec" ?
      `<span class="dotc" style="background:var(--${kind === "warn" ? "needs" : "rec"})"></span>` : "";
    return `<button type="button" class="room rm ${active === id ? "on" : ""}" title="${escape(t)}"${action ? ` data-action="${escape(action)}"` : ""} ${attributes}>
      <span class="ic" aria-hidden="true">${escape(ic)}</span><span class="lab">${escape(t)}</span>${counter}${dot}</button>`;
  }

  function rooms(items, active) {
    return `<div class="rooms" data-slot="left.rooms">${items.map(item => room(item, active)).join("")}</div>`;
  }

  function agentRow(agent, status) {
    const color = agent.color || AVC[agent.k];
    const dot = status && status[3] !== false ? `<span class="wk" style="background:${status[1]}"></span>` : "";
    return `<button type="button" class="agentrow" title="${escape(agent.n)}">
      <span class="av" style="background:${color};color:#fff">${escape(agent.k)}${dot}</span>
      <span class="nm">${escape(agent.n)}<small>${escape(agent.r)}</small></span>
      ${status ? `<span class="st" style="background:${status[1]};color:${status[2]}">${escape(status[0])}</span>` : "<span></span>"}</button>`;
  }

  function crewRows(agents, statuses) {
    return agents.map(agent => agentRow(agent, statuses[agent.k])).join("");
  }

  function lane(lane, expanded) {
    return `<div class="lane" title="${escape(lane.t)}">
      ${ring(lane.s, lane.p, lane.l, lane.where)}
      <div class="lane-info"><strong>${escape(lane.t)}</strong><span>${escape(lane.d)}</span>
        ${lane.thumb && expanded ? '<div class="thumb"><div class="tb" style="top:10px;width:40%"></div><div class="tb" style="top:26px"></div><div class="tb" style="top:38px;right:30%"></div><div class="tb" style="top:50px;right:45%"></div><div class="cur"></div></div>' : ""}
      </div>
    </div>`;
  }

  function conversation(item, active) {
    return `<button type="button" class="conv ${active === item.id ? "on" : ""}" data-conversation="${escape(item.id)}">
      <span class="ct">${item.i ? `<i>${escape(item.i)}</i>` : ""}<span class="conversation-title">${escape(item.t)}</span></span>
      <span class="cm ${item.live ? "live" : ""}">${escape(item.m)}</span></button>`;
  }

  function conversations(items, active, empty = "No conversations yet") {
    return `<div class="lsect row">Conversations<b title="New conversation">+</b></div>
      <button class="room convicon" title="Conversations" type="button"><span class="ic">💬</span><span class="lab"></span><span></span></button>
      <div class="convs" data-slot="left.conversations">
        <div data-conversation-list>${items.map(item => conversation(item, active)).join("")}</div>
        <p class="conv" data-conversation-empty${items.length ? " hidden" : ""}>${escape(empty)}</p>
        <label class="conv search"><span class="ct">⌕ <input type="search" aria-label="Search conversations" placeholder="Search conversations"></span><span></span></label>
      </div>`;
  }

  function filterConversations(event) {
    if (!event.target.matches(".conv.search input")) return;
    const group = event.target.closest(".convs");
    const query = event.target.value.trim().toLowerCase();
    const items = [...group.querySelectorAll("[data-conversation]")];
    for (const item of items) item.hidden = !item.textContent.toLowerCase().includes(query);
    const empty = group.querySelector("[data-conversation-empty]");
    empty.hidden = items.some(item => !item.hidden);
    empty.textContent = query ? "No matching conversations" : "No conversations yet";
  }

  function loom({
    open, roomItems = ROOMS, activeRoom, counts = {}, crew = CREW, statuses = {}, lanes = [],
    history = CONVS, activeConversation, apps = APPS, sections = {}, foldAttributes = ""
  }) {
    const enabled = name => sections[name] !== false;
    const listedRooms = roomItems.map(item => {
      if (item.id === "inbox" && counts.inbox) return { ...item, count: counts.inbox, kind: "warn" };
      if (item.id === "capture" && counts.capture) return { ...item, count: "REC", kind: "rec" };
      return item;
    });
    return `${enabled("tabs") ? '<div class="lsect">Tabs</div><div class="ltabs" data-slot="rail.tabs" id="ltabs"></div>' : ""}
      ${enabled("rooms") ? '<div class="lsect">Rooms</div>' + rooms(listedRooms, activeRoom) : ""}
      ${enabled("crew") ? '<div class="lsect row">Crew<b title="All agents">⋯</b></div>' + crewRows(crew, statuses) : ""}
      ${enabled("lanes") ? `<div class="lsect">${lanes.length ? "Lanes · running" : "Lanes"}</div>` + lanes.map(entry => lane(entry, open)).join("") : ""}
      ${enabled("conversations") ? conversations(history, activeConversation) : ""}
      ${enabled("apps") ? '<div class="lsect">Apps</div><div class="appsrow" data-slot="left.apps">' + apps.map(([label, icon]) =>
        `<span class="appicon" title="${label}">${icon}</span>`).join("") + "</div>" : ""}
      ${enabled("fold") ? `<button type="button" class="loom-toggle" id="loomToggle" aria-label="${open ? "Fold Loom" : "Open Loom"}" ${foldAttributes}>${open ? "‹  Fold" : "›"}</button>` : ""}`;
  }

  const threads = { tab: threadAsk, home: threadHome, task: threadTask, meeting: threadCapture, lesson: threadLesson, app: threadApp };
  return { AVC, ROOMS, L, CREW, CONVS, FEED, APPS, feedText, ring, kyoto, home, contextMenu, threads, tab, rooms, crewRows, lane, conversation, loom, filterConversations, crewState };
})();
