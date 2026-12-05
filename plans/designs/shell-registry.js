/* Shared design element registry. The exported data is also usable by audit tools. */
const MagicanShellRegistry = (() => {
  "use strict";
  const modes = { lite: "Lite", work: "Work", power: "Power" };
  const allModes = Object.keys(modes);
  const deeper = ["work", "power"];

  // A single slot owns one stable affordance. A group owns independent, ordered children.
  const slots = {
    "title.window": ["Window controls", 1],
    "title.intent": ["Title bar intent", 1],
    "title.tabs": ["Top tab strip", Infinity],
    "title.add": ["New tab", 1],
    "title.context": ["Title bar context", 1],
    "title.identity": ["Workspace owner identity", 1],
    "rail.tabs": ["Left tab strip", Infinity],
    "command.navigation": ["Browser navigation", 1],
    "command.leading": ["Leading command entry", 1],
    "command.intent": ["Intent in omnibar", 1],
    "command.address": ["Omnibar field", 1],
    "command.feedback": ["Omnibar echo or status", 1],
    "command.mic": ["Omnibar microphone", 1],
    "command.workspace": ["Workspace entry", 1],
    "command.context": ["Context entry", 1],
    "command.menu": ["Browser menu", 1],
    "status.wheel": ["Driver status strip", 1],
    "status.capture": ["Capture status strip", 1],
    "left.rail": ["Loom panel", 1],
    "left.fold": ["Loom fold control", 1],
    "left.rooms": ["Loom rooms", Infinity],
    "left.crew": ["Loom crew", 1],
    "left.jobs": ["Loom lanes", 1],
    "left.conversations": ["Loom conversations and search", 1],
    "left.apps": ["Loom app shortcuts", 1],
    "stage.content": ["Page or native surface", 1],
    "stage.status": ["Feed or page status", 1],
    "stage.mark": ["Feed heading mark", 1],
    "stage.shortcuts": ["Local shortcuts", Infinity],
    "stage.listen": ["Drops voice playback", 1],
    "stage.result": ["Feed collection", 1],
    "stage.review": ["Drop review cards", Infinity],
    "right.context": ["Contextual Thread panel", 1],
    "right.workspace": ["Workspace sheet", 1],
    "right.rooms": ["Sheet rooms", Infinity],
    "right.crew": ["Sheet crew", 1],
    "right.conversations": ["Sheet conversations and search", 1],
    "right.expert": ["Run detail panel", 1],
    "bottom.tape": ["Run history", 1],
    "overlay.context": ["Page-bound overlays", Infinity],
    "overlay.decision": ["Trusted decision", 1],
    "overlay.search": ["Workspace search", 1],
    "overlay.receipt": ["Request receipt", 1],
    "edge.presence": ["Orb side notch", 1],
    "edge.drawer": ["Orb drawer", 1],
    "system.menu": ["Menu bar or tray", 1],
    "system.alert": ["OS notifications", Infinity],
    "system.capture": ["System voice entry", 1],
    "system.activity": ["System live activity", 1],
    "system.glance": ["System widgets and glances", Infinity],
    "system.confirm": ["System confirmation", 1],
    "handset.status": ["Phone status", 1],
    "handset.navigation": ["Phone browser dock", Infinity],
    "handset.tabs": ["Phone tabs and overview", Infinity],
    "handset.activity": ["Phone run entry", 1],
    "setup.title": ["Setup title", 1],
    "setup.progress": ["Setup progress", 1],
    "setup.navigation": ["Setup step navigation", 1],
    "review.controls": ["Design review controls", Infinity]
  };

  // Surface ownership is separate from runtime readiness and from display depth.
  const elements = {};
  const nativeShims = new Set([
    "window-controls", "tabs", "new-tab", "brand-tab", "purpose-chips", "tab-badges", "tab-overview", "circle", "owner-avatar",
    "history", "omnibar", "verbs", "echo", "mic", "doors", "thread-trigger", "browser-menu", "drop-page",
    "wheel", "submit-guard", "capture", "page", "coach", "cursor", "context-menu",
    "orb", "system-menu", "system-alert", "system-capture", "system-live", "system-widget", "system-auth",
    "phone-status", "phone-dock", "phone-tabs", "phone-run"
  ]);
  function element(id, name, slot, owner, rule, options = {}) {
    elements[id] = { id, name, slot, owner, rule, modes: allModes,
      implementation: id === "design-controls" ? "design-only" : nativeShims.has(id) ? "native-shim" : "svelte", ...options };
  }
  const base = { base: true };
  element("window-controls", "Window controls", "title.window", "Chromium / OS", "Native window controls; use the platform’s placement and glyphs.", base);
  element("tabs", "Tabs", "title.tabs", "Chromium", "Default to top. Move the same tab strip to the rail only for an explicit layout preference.", base);
  element("new-tab", "New tab", "title.add", "Chromium", "New tab opens the workspace’s configured Home.", base);
  element("brand-tab", "Magican pin", "title.tabs", "Magican navigation", "Optional pinned workspace entry. The first-run tab is a normal new tab.");
  element("purpose-chips", "Purpose chips", "title.tabs", "Tab purposes", "Show only when background purposes are grouped. Move with Tabs.");
  element("tab-badges", "Tab state badges", "title.tabs", "Browser run / capture state", "Attach driver, purpose, step, REC and peer state to their owning tab. Move with Tabs.");
  element("tab-overview", "Tab overview", "overlay.search", "Tab purposes", "Open on demand from a purpose chip or tab search.");
  element("circle", "Circle", "title.context", "Peer devices and sharing", "Use this slot when Circle ships and has an available scope. An avatar never substitutes for peer access.");
  element("owner-avatar", "Workspace owner", "title.identity", "Browser identity display", "Show the signed-in owner in the startup Work fixture. Account settings stay in Svelte.");
  element("history", "Back, Forward, Reload", "command.navigation", "Chromium", "Available from the first browser frame. Disabled state follows browser history.", base);
  element("omnibar", "Omnibar", "command.address", "Chromium / native intent", "Go remains available independently of Magician readiness.", base);
  element("verbs", "Go · Do · Teach", "command.intent", "Native intent router", "Keep the active verb discernible. Lite uses a compact selector; opting into title or inferred presentation moves the same control.", base);
  element("echo", "Command echo", "command.feedback", "Native intent and voice", "Only while a transcript, inferred intent, progress or acceptance needs acknowledgement.");
  element("mic", "Hold to talk", "command.mic", "Voice input", "Present when a platform supports voice entry. Show a truthful waiting state during startup.", base);
  element("doors", "Doors", "command.workspace", "Workspace navigation", "Stable workspace entry at every depth. Opens the Lite sheet or the Loom on desktop.", base);
  element("thread-trigger", "Thread", "command.context", "Contextual chat", "Persistent named entry. Open the Thread when requested; keep the active tab bound.", base);
  element("browser-menu", "Browser menu", "command.menu", "Chromium", "Stable access to Browser settings independently of Magician.", base);
  element("drop-page", "Drop page", "stage.shortcuts", "Page capture", "Contextual browser action. Can live in Doors or the page context menu without taking the Thread entry.");
  element("loom-trigger", "Loom toggle", "left.fold", "Workspace navigation", "Fold the rail from within the Loom. Doors remains the reopen path.");
  element("wheel", "Wheel strip", "status.wheel", "Browser input authority", "Show when authority changes, a driver is active or takeover is needed, in every mode.");
  element("submit-guard", "Submission guard", "status.wheel", "Browser input authority", "Use the driver strip’s guard state with approval access. Guard and ordinary Wheel have one strip, with guard taking priority.");
  element("capture", "Capture strip", "status.capture", "Browser capture", "Show during active or paused browser capture, with Pause, Resume and Stop.");
  element("receipt", "Request receipt", "overlay.receipt", "Startup request state", "Use the submitting region or command echo; expand Requests on demand.");
  element("loom", "Loom", "left.rail", "Workspace navigation", "Work and Power open it at Home; browsing can fold it. Lite reaches the same rooms via Doors.", { modes: deeper, base: true });
  element("rooms", "Workspace rooms", "left.rooms", "Workspace navigation", "Replace the current room content through a single route. Preserve reachable rooms when the rail is folded.");
  element("crew", "Crew and presence", "left.crew", "Agent directory", "Render when the workspace navigation surface is open. Distinguish saved presence, unconfirmed and live.");
  element("lanes", "Lanes and progress rings", "left.jobs", "Run view", "Show scoped jobs when present. Their status mirrors their tab and result, without changing the driver.");
  element("conversations", "Conversations and search", "left.conversations", "Chat history", "Keep saved search and results available as read-only when their snapshot is valid.");
  element("apps", "Apps", "left.apps", "Workspace navigation", "Show when the workspace has apps; a declared app may open as a tab.");
  element("page", "Page stage", "stage.content", "Browser page host", "Exactly one active page or room. Never replace a browsing tab due to a readiness event.", base);
  element("feed-status", "Readiness and new items", "stage.status", "Home feed", "Surface quiet startup status and pending updates beside the feed, in the region in use.");
  element("launch-mark", "Launch mark", "stage.mark", "Home feed / brand", "Place within the feed heading’s status group. The same mark settles across launches.");
  element("empty-star", "Empty-feed star", "stage.mark", "First days / Home", "Only in a newly onboarded workspace with an empty feed. The first card settles the mark in every mode.");
  element("drop-feed", "Drops", "stage.result", "Home / Drop review", "Lite Home shows Drops. Work and Power can open the same collection.");
  element("work-feed", "Work feed", "stage.result", "Home / work review", "Work and Power Home show work cards. They share results with Drops.", { modes: deeper });
  element("listen", "Listen to Drops", "stage.listen", "Drop playback", "Only on Drops. Spoken Yes opens the same decision as the visible card.");
  element("empty-prompts", "Empty Drops starters", "stage.shortcuts", "First days / Home", "Offer sample utterances while the feed is empty; show the living star only in that state.");
  element("drop-review", "Drop card and review", "stage.review", "Drop review", "Inline within the actual Drop. A generated middle stays inside the host’s review boundary.");
  element("connection-ask", "Connection request", "stage.shortcuts", "Connections", "Ask inside the Drop that needs it; keep access, skip and disconnect discoverable.");
  element("abilities", "What I can do", "stage.shortcuts", "Skills catalog", "Open as a Doors sheet or Loom room, grouped by what the user wants to do.");
  element("connections", "Connections", "stage.shortcuts", "Service accounts", "Open from a selected Drop or What I can do; keep one account status list.");
  element("settings", "Settings", "stage.shortcuts", "Browser / Magician settings", "One destination. Browser and device paths remain reachable offline; server-backed areas show when available.");
  element("theme", "Appearance and theme", "stage.shortcuts", "Appearance settings", "A shared theme palette applies to browser chrome and content; keep the review palette outside the window.");
  element("layout", "Tab and verb layout", "stage.shortcuts", "Browser settings", "Layout preferences move slots without changing display depth or behavior.");
  element("display-mode", "Lite · Work · Power", "stage.shortcuts", "Display preferences", "One display preference in Settings; samples may mirror it in the review controls. It does not change permissions.");
  element("thread", "Bound Thread", "right.context", "Contextual chat", "Open on request, restore focus on close; tab, task, meeting, lesson and app are binding labels.");
  element("doors-sheet", "Workspace sheet", "right.workspace", "Workspace navigation", "Lite opens a sheet on request. Its content includes the same routes as the Loom.");
  element("expert", "Run details", "right.expert", "Run inspection", "Use Power for detail when a run is selected. Operator and Expert trace are entries into this surface.", { modes: ["power"] });
  element("tape", "Tape", "bottom.tape", "Run history", "Show for a selected trace or reviewed run where supported. Keep Replay, Branch, Keep and Teach scoped to the run.", { modes: deeper });
  element("coach", "Explain marks and Tutor coach", "overlay.context", "Tutor", "Show only with a current page target. Keep marks in the browser-owned layer.");
  element("cursor", "Named cursor and control marks", "overlay.context", "Browser input authority", "Show when a browser-owned actor or coaching action needs a page marker.");
  element("context-menu", "Ask / Save selection", "overlay.context", "Browser context menu", "Open from a real selection; carry the selection into the Thread or Notes.");
  element("approval", "Approval sheet", "overlay.decision", "Trusted review host", "Open only for the pending action and bind that decision to the intended target.");
  element("palette", "Find anything / mentions", "overlay.search", "Workspace search", "Use an explicit command or input trigger. Share search destinations with the navigation surface.");
  element("orb", "Orb", "edge.presence", "Voice and presence", "Only the platform side notch is Orb. It can be available without an open browser window.");
  element("orb-drawer", "Orb drawer", "edge.drawer", "Voice and presence", "Open from the notch or the system shortcut. Keep Ask, Quick Automate and results scoped to that surface.");
  element("system-menu", "Magican menu bar / tray", "system.menu", "Platform integration", "Available where the platform supports it. Linux uses the tray instead of the macOS notch.");
  element("system-alert", "Needs you / notification", "system.alert", "Platform delivery", "Use OS notifications for deferred decisions; resolve the same pending action as in the window.");
  element("system-capture", "System voice capture", "system.capture", "Platform voice input", "Mac keyboard menu, iOS Action / Controls or Android assistant and Quick Settings.");
  element("system-live", "Live Activity / Live Update", "system.activity", "Mobile run progress", "One run identity across app, lock screen, Island, notification and Live Update.");
  element("system-widget", "Widget / lock-screen glance", "system.glance", "Mobile glance", "Counts match the feed; a tap deep-links to the same item or collection.");
  element("system-auth", "System confirmation", "system.confirm", "Platform authentication", "Use platform confirmation where required. Announce the pending action before opening it.");
  element("phone-status", "Phone system status", "handset.status", "iOS / Android", "OS owns time, connectivity, battery and system indicators.");
  element("phone-dock", "Phone browser dock", "handset.navigation", "Mobile browser", "iOS address capsule plus toolbar, Android bottom omnibox; same semantic affordances.");
  element("phone-tabs", "Phone tabs / switcher", "handset.tabs", "Mobile browser", "Tab switcher and count represent the same tab model as the browser window.");
  element("phone-run", "Run pill", "handset.activity", "Mobile run progress", "Show only for an active run; open its sheet through the same run identity.");
  element("setup-progress", "Welcome title and steps", "setup.title", "Setup", "Show during the setup path; use browser tabs when entering a full browser stage.");
  element("setup-nav", "Setup Back / Continue / Skip", "setup.navigation", "Setup", "Step navigation operates on setup state. Continue restores the same progress.");
  element("design-controls", "Scenario and Replay controls", "review.controls", "Design review", "Keep theme, platform, fixture, chapter and replay controls outside the product frame.");

  const features = {
    browse: { name: "Plain browsing", needs: ["tabs", "new-tab", "history", "omnibar", "page"] },
    intents: { name: "Go, Do and Teach", needs: ["omnibar", "verbs"] },
    purposes: { name: "Tab grouping and purpose", needs: ["tabs", "purpose-chips", "tab-overview"] },
    circle: { name: "Peers, remote handoff, shared Tape", needs: ["circle", "wheel", "tab-badges", "tape"] },
    circleStatus: { name: "Peer or device discovery", needs: ["circle"] },
    voice: { name: "Voice input", needs: [["mic", "system-capture"], "echo"] },
    rooms: { name: "Reach workspace rooms", needs: [["doors", "loom-trigger"], ["loom", "doors-sheet"], "rooms"] },
    crew: { name: "Crew and saved conversations", needs: [["loom", "doors-sheet"], "crew", "conversations"] },
    apps: { name: "Apps and room routes", needs: ["rooms", "apps"] },
    bound: { name: "Context-bound Thread", needs: ["thread-trigger", "thread"] },
    ask: { name: "Ask about a selection", needs: ["context-menu", "thread"] },
    run: { name: "Track a running browser task", needs: ["tab-badges", ["lanes", "wheel", "phone-run", "system-live"], "page"] },
    driver: { name: "Per-tab input handoff", needs: ["tab-badges", ["wheel", "submit-guard"], "page"] },
    capture: { name: "Browser capture controls", needs: ["capture", "tab-badges"] },
    tape: { name: "Review, branch or keep a run", needs: ["tape", "page"] },
    inspect: { name: "Trace, budget and retries", needs: ["expert", "page"] },
    teach: { name: "Teach against the current page", needs: ["verbs", "coach", "page"] },
    startup: { name: "Progressive startup", needs: ["page", "omnibar", "launch-mark", "feed-status", "receipt"] },
    startupWeb: { name: "Startup while browsing", needs: ["omnibar", "page", "orb", "receipt"] },
    empty: { name: "Start a first Drop", needs: [["drop-feed", "work-feed"], "empty-prompts", "omnibar", "empty-star"] },
    drops: { name: "Review Drops", needs: [["drop-feed", "work-feed"], "drop-review"] },
    work: { name: "Review the Work feed", needs: [["work-feed", "drop-feed"], "feed-status"] },
    dropPage: { name: "Capture this page", needs: ["drop-page", "page", "receipt"] },
    approve: { name: "Review and say yes", needs: ["drop-review", "approval"] },
    guard: { name: "Stop at the consequence boundary", needs: ["submit-guard", "approval"] },
    connect: { name: "Connect from the selected Drop", needs: ["drop-review", "connection-ask", "connections"] },
    discover: { name: "Discover abilities and connections", needs: ["abilities", "connections", ["doors-sheet", "loom", "page"]] },
    prefs: { name: "Configure browser and workspace", needs: ["settings", "display-mode"] },
    appearance: { name: "Place and theme browser surfaces", needs: ["settings", "theme", "layout"] },
    orb: { name: "Notice readiness or speak with windows closed", needs: ["orb", "orb-drawer", ["system-menu", "mic"]] },
    systemFallback: { name: "Platform notifications and confirmation", needs: ["system-menu", "system-alert", "system-auth"] },
    phone: { name: "Phone browser navigation", needs: ["phone-status", "phone-dock", "phone-tabs", "page"] },
    phoneLive: { name: "Phone run and lock-screen handoff", needs: ["system-live", "system-alert", "system-widget", "system-capture"] },
    phoneApproval: { name: "Phone confirmation", needs: ["approval", "system-auth"] },
    setup: { name: "Finish or resume setup", needs: ["setup-progress", "setup-nav", "page"] },
    search: { name: "Find a workspace destination", needs: ["palette", "rooms"] },
    author: { name: "Review design states", needs: ["design-controls"] }
  };
  for (const item of Object.values(elements)) {
    item.dependents = Object.values(features).filter(feature =>
      feature.needs.some(requirement => [requirement].flat().includes(item.id))).map(feature => feature.name);
  }

  // Page-level exceptions describe the actual consolidation. Per-scene
  // show/hide/move choices and the pre-consolidation evidence are in shell.js.
  const pages = {
    "study4-wheel-and-tape.html": { profile: "study4", overrides: [
      { element: "circle", op: "show", when: "Study 4 peer-connected fixtures", reason: "The original title bar exposes device and peer discovery across the study." },
      { element: "tabs", op: "move", when: "Left-tabs preference", reason: "Purpose and driver badges move with the same strip." },
      { element: "verbs", op: "move", when: "Title or inferred preference", reason: "The study compares intent placement with the same actions." },
      { element: "mic", op: "hide", reason: "System voice is illustrated separately in One app." }
    ] },
    "drop-lite.html": { profile: "lite", overrides: [
      { element: "circle", op: "show", when: "Drop-Lite browser fixtures", reason: "Keep the original workspace Circle faces. The fixture shows identity only." },
      { element: "thread-trigger", op: "hide", reason: "Chats are reachable through Doors. This sample has no context-bound Thread panel." },
      { element: "wheel", op: "show", when: "Run or held submit", reason: "Users need visible input authority at every depth." }
    ] },
    "production-ui-startup.html": { profile: "startup", overrides: [
      { element: "owner-avatar", op: "show", when: "Work", reason: "Keep the original signed-in owner face in its own title identity slot." },
      { element: "thread-trigger", op: "hide", reason: "This fixture compares Home, Drops and a web tab during readiness changes." },
      { element: "drop-page", op: "move", slot: "command.context", reason: "Keep the original direct Drop page action in startup. This scene has no contextual Thread pill." },
      { element: "mic", op: "hide", reason: "The study’s Orb carries voice-readiness cues." }
    ] },
    "first-days-living-star.html": { profile: "lite / study4 / setup", overrides: [
      { element: "thread-trigger", op: "hide", when: "Lite", reason: "Lite uses the original Drop frame. The Work fixture keeps the visual Thread pill; first-day Drops have no bound Thread in this scene." },
      { element: "circle", op: "show", when: "Drops scenes", reason: "The original Work and Lite chrome carries its Circle specimen without establishing a live peer session." },
      { element: "empty-star", op: "show", when: "Empty feed", reason: "The first card hands the mark slot back to the settled brand." },
      { element: "abilities", op: "move", when: "Lite / Work", reason: "Doors sheet or Loom room opens the same ability catalog." },
      { element: "connections", op: "move", when: "Lite / Work", reason: "Doors sheet or Loom room opens the same account list." }
    ] },
    "onboarding.html": { profile: "setup", overrides: [
      { element: "setup-progress", op: "show", when: "Setup path", reason: "Use the setup title and progress until entering a full browser page." },
      { element: "omnibar", op: "show", when: "Finish, remote setup or browse", reason: "The original settings/browse chrome is one tab and its visible address." }
    ] },
    "drop.html": { profile: "compact-reference", overrides: [
      { element: "doors", op: "move", slot: "command.leading", reason: "The compact concept keeps its original orange workspace orb and directs it to the same rooms." },
      { element: "orb", op: "show", when: "Outside the window", reason: "The concept also illustrates a separate OS voice and presence notch." }
    ] },
    "study5-mobile.html": { profile: "ios / android", overrides: [
      { element: "omnibar", op: "move", slot: "handset.navigation", reason: "Keep platform-native bottom navigation." },
      { element: "thread-trigger", op: "move", slot: "handset.navigation", when: "Work and Power browser scenes", reason: "The same contextual entry sits next to the native address." },
      { element: "system-live", op: "show", when: "Active platform run", reason: "Live Activity and Live Update reflect the same run state." }
    ] },
    "design-language.html": { profile: "component-samples", reason: "Illustrates specific shell regions and the window anatomy." },
    "motion-and-delight.html": { profile: "component-samples", reason: "Animates only the relevant slot in each moment." },
    "brand-mark.html": { profile: "asset-samples", reason: "Uses brand specimens and favicon samples without a mock browser window." },
    "reference/mobile-onboarding-prototype.html": { profile: "external-reference", reason: "External mobile setup reference retains its own host and controls." },
    "how-it-fits.html": { profile: "architecture-reference", reason: "Diagrams and ownership notes, with no product browser frame." },
    "roadmap.html": { profile: "architecture-reference", reason: "Phase and capability notes, with no product browser frame." },
    "shell.html": { profile: "review", reason: "One composed window with a registry and matrix outside the frame." }
  };

  return { modes, allModes, deeper, slots, elements, features, pages };
})();

if (typeof module !== "undefined" && module.exports) module.exports = MagicanShellRegistry;
