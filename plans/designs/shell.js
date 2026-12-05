/* Design contract. A scene composes this registry into named slots. See shell.html. */
const MagicanShell = (() => {
  "use strict";
  const { modes, allModes, deeper, slots, elements, features, pages } = MagicanShellRegistry;

  const show = (id, reason, modes) => ({ id, op: "show", reason, modes });
  const hide = (id, reason, modes) => ({ id, op: "hide", reason, modes });
  const move = (id, slot, reason, modes) => ({ id, op: "move", slot, reason, modes });
  const name = (id, label, reason, modes) => ({ id, op: "name", label, reason, modes });
  const showAll = (ids, reason, modes) => ids.split(" ").map(id => show(id, reason, modes));
  const hideAll = (ids, reason, modes) => ids.split(" ").map(id => hide(id, reason, modes));

  const home = [
    ...showAll("feed-status launch-mark", "The Home header owns the launch mark and readiness."),
    ...showAll("drop-feed listen drop-review", "Lite opens the Drops collection.", ["lite"]),
    show("work-feed", "Work and Power open the Work feed.", deeper)
  ];
  const drops = [
    ...showAll("drop-feed listen drop-review", "This tab shows the shared Drops collection."),
    ...showAll("feed-status launch-mark", "Keep the status with the selected feed.")
  ];
  const sourceDrops = [...drops, hide("launch-mark", "The Drop-Lite specimen owns its Drops header.")];
  const run = [
    ...showAll("tab-badges wheel", "This tab has an active browser driver."),
    show("lanes", "A selected lane is listed when the Loom is on screen.", deeper),
    show("tape", "Selected trace where the full run layout is available.", deeper)
  ];
  const approval = [show("approval", "The user chose Yes on this specific Drop.")];
  const room = [
    show("doors-sheet", "Open the workspace sheet from Doors in Lite.", ["lite"]),
    ...showAll("rooms crew conversations", "The workspace navigation is open."),
    move("rooms", "right.rooms", "Lite carries the same routes in its open workspace sheet.", ["lite"]),
    move("crew", "right.crew", "Lite carries the roster in the workspace sheet.", ["lite"]),
    move("conversations", "right.conversations", "Lite carries conversation search in the workspace sheet.", ["lite"]),
    show("loom-trigger", "The open Loom owns its fold control.", deeper)
  ];
  const account = [
    ...room,
    ...showAll("abilities connections", "Two destinations in the same workspace navigation.")
  ];
  const detached = Object.keys(elements).filter(id => elements[id].base && id !== "page")
    .map(id => hide(id, "This surface is outside the desktop browser frame."));
  const reviewControl = show("design-controls", "Reviewer control outside the browser frame.");
  const s4Frame = [
    hide("doors", "Study 4 uses the Loom and the adjacent Thread control."),
    hide("mic", "The toolbar mock has no mic button."),
    hide("browser-menu", "The study omits native browser menus."),
    show("circle", "The original title bar shows peer and device faces."),
    show("brand-tab", "The example pins the Magican tab."),
    show("echo", "The omnibar carries the binding or run chip."),
    ...showAll("rooms crew lanes conversations apps loom-trigger", "Study 4 renders the open or folded Loom.")
  ];
  const liteFrame = [
    hide("thread-trigger", "Drop-Lite gives the adjacent area to its room entry."),
    hide("browser-menu", "The study omits native browser menus."),
    hide("verbs", "Lite uses the single say-or-type entry.", ["lite"]),
    show("circle", "The source title bar includes Circle faces."),
    name("doors", "Loom", "Work and Power relabel the same orb-mark button.", deeper),
    move("doors", "command.context", "The room button occupies the only trailing toolbar slot in the study.")
  ];
  const startupFrame = [
    hide("doors", "Startup uses a dedicated Loom button."),
    hide("thread-trigger", "The sample compares Home, web and Drop page first."),
    hide("mic", "Startup uses Orb for voice readiness."),
    hide("browser-menu", "The study omits native browser menus."),
    show("owner-avatar", "The original startup Work scene shows the signed-in owner.", ["work"]),
    ...showAll("drop-page loom-trigger", "Drop page and Loom use the trailing toolbar cluster."),
    move("drop-page", "command.context", "This study promotes page capture into the trailing command position."),
    move("loom-trigger", "command.context", "This study places Loom alongside Drop page in the same trailing cluster."),
    ...showAll("receipt orb orb-drawer feed-status launch-mark", "Startup supplies queued requests and separate readiness surfaces."),
    ...showAll("loom rooms crew conversations", "Work opens Loom on native pages.", ["work"])
  ];
  const firstDaysFrame = [
    hide("browser-menu", "The copied prototypes omit a native browser menu."),
    show("circle", "The copied Chrome includes a face cluster."),
    hide("thread-trigger", "Lite uses the copied Doors button.", ["lite"]),
    hide("doors", "Work uses its open Loom and adjacent Thread chrome.", ["work"]),
    hide("verbs", "Lite hides verbs beside the real Drop composer.", ["lite"]),
    move("doors", "command.context", "The Lite room button occupies the trailing chrome position.", ["lite"]),
    name("doors", "Doors / What I can do", "The visible label is Doors, but the handler opens What I can do.", ["lite"]),
    ...showAll("rooms", "Work shows Drops, What I can do and Connections rooms.", ["work"])
  ];
  const mobile = [
    ...detached,
    ...showAll("phone-status phone-dock phone-tabs omnibar thread-trigger", "The same window roles use the phone’s native dock and switcher."),
    move("omnibar", "handset.navigation", "The address field moves to the native bottom dock."),
    move("thread-trigger", "handset.navigation", "The bound Thread entry sits next to the phone address field.")
  ];
  const setup = [
    ...detached,
    ...showAll("setup-progress setup-nav", "This is the setup window, where flow navigation owns the progress and action slots.")
  ];
  const androidOrLinux = [
    ...showAll("system-menu system-alert system-auth", "The platform surfaces carry status and confirmation.")
  ];

  // Source exceptions describe what the page draws. Proposal exceptions are what each screen
  // needs from the common base. A feature can also be reachable behind a closed surface.
  const screens = [];
  function screen(id, label, source, group, options = {}) {
    screens.push({ id, label, source, group, modes: allModes, proposed: [], observed: [], features: [], ...options });
  }
  screen("base", "Base browser", "shell.html", "Core", {
    features: ["browse", "intents"], description: "One window with a page, stable entry points and a rail at deeper display levels.",
    proposed: [
      ...showAll("rooms crew conversations lanes apps loom-trigger work-feed", "The base opens the Study 4 Home feed and full workspace rail in Work and Power.", deeper)
    ],
    observed: [
      ...showAll("rooms crew conversations loom-trigger", "Compare against the base with the rail open at deeper levels.", deeper)
    ]
  });
  screen("s4-browse", "Wheel & Tape · Browse", "study4-wheel-and-tape.html#browse", "Wheel & Tape", {
    modes: deeper, features: ["browse", "intents", "bound"],
    proposed: [...showAll("rooms crew conversations lanes apps loom-trigger echo tab-badges", "Web browsing keeps the Study 4 icon rail and Reader context."),
      show("context-menu", "The example selection exposes Ask and Save.")],
    observed: [...s4Frame, show("context-menu", "The Browser scene shows Chromium’s menu and Magican actions."),
      show("tab-badges", "Every tab shows its current driver.")]
  });
  screen("s4-home", "Wheel & Tape · New tab", "study4-wheel-and-tape.html#home", "Wheel & Tape", {
    modes: deeper, features: ["browse", "work", "crew", "apps"],
    proposed: [...home, ...room, ...showAll("apps lanes echo tab-badges", "The full Loom and Home command context.")],
    observed: [...s4Frame, show("work-feed", "Study 4 shows the full paper feed; no startup readiness line.")]
  });
  screen("s4-thread", "Wheel & Tape · Thread and Do", "study4-wheel-and-tape.html#ask", "Wheel & Tape", {
    modes: deeper, features: ["bound", "ask", "intents"],
    proposed: [...showAll("thread rooms crew conversations lanes apps loom-trigger echo tab-badges", "Thread follows its Study 4 tab and the browser keeps the folded Loom.")],
    observed: [...s4Frame, show("thread", "The right panel includes binding, sources, model, composer and plan.")]
  });
  screen("s4-wheel", "Wheel & Tape · Lane and Wheel", "study4-wheel-and-tape.html#wheel", "Wheel & Tape", {
    modes: deeper, features: ["run", "driver", "bound"],
    proposed: [...run, show("thread", "Open the task Thread next to the currently driven tab.")],
    observed: [...s4Frame, ...showAll("tab-badges wheel tape thread cursor", "The running task uses lane, wheel, redacted tape and Thread."), move("loom-trigger", "left.rooms", "Fold is inline inside the rail.")]
  });
  screen("s4-tape", "Wheel & Tape · Tape and Keep", "study4-wheel-and-tape.html#tape", "Wheel & Tape", {
    modes: deeper, features: ["tape"],
    proposed: [show("tape", "The selected run has reviewable Tape.")],
    observed: [...s4Frame, show("tape", "Reel, selected snapshot, Branch from here and Keep as routine.")]
  });
  screen("s4-capture", "Wheel & Tape · Capture", "study4-wheel-and-tape.html#capture", "Wheel & Tape", {
    modes: deeper, features: ["capture", "bound"],
    proposed: [...showAll("capture tab-badges thread", "A capture has REC on its tab, controls and a meeting-bound Thread.")],
    observed: [...s4Frame, ...showAll("capture tab-badges thread", "The recording strip and meeting Thread appear together.")]
  });
  screen("s4-teach", "Wheel & Tape · Tutor", "study4-wheel-and-tape.html#tutor", "Wheel & Tape", {
    modes: deeper, features: ["teach", "bound"],
    proposed: [...showAll("coach thread tab-badges wheel", "Current lesson attaches coaching and visible input authority.")],
    observed: [...s4Frame, ...showAll("coach thread tab-badges wheel", "Tutor highlights and applies a lesson binding.")]
  });
  screen("s4-circle", "Wheel & Tape · Circle", "study4-wheel-and-tape.html#circle", "Wheel & Tape", {
    modes: deeper, features: ["circle"],
    proposed: [...run, show("circle", "Circle is the authority and sharing entry on a peer-enabled workspace.")],
    observed: [...s4Frame, ...showAll("wheel tape cursor tab-badges", "Peer badge, remote task, handoff, shared Tape and named cursor.")]
  });
  screen("s4-tabs", "Wheel & Tape · 40 tabs", "study4-wheel-and-tape.html#tabs", "Wheel & Tape", {
    modes: deeper, features: ["purposes"],
    proposed: [...showAll("purpose-chips tab-badges tab-overview", "This workspace has multiple tab purposes and opens the overview.")],
    observed: [...s4Frame, ...showAll("purpose-chips tab-badges tab-overview", "Study 4 groups tabs by purpose and shows the overview.")]
  });
  screen("s4-left", "Wheel & Tape · Left tabs / title verbs", "study4-wheel-and-tape.html?tabs=left&verbs=title#tabs", "Wheel & Tape", {
    modes: deeper, features: ["purposes", "intents"],
    proposed: [...showAll("purpose-chips tab-badges tab-overview", "The tab groups keep their purposes in the side rail."),
      ...["tabs", "purpose-chips", "tab-badges"].map(id => move(id, "rail.tabs", "Placement preference moves all tab affordances together.")),
      move("verbs", "title.intent", "The title-bar placement preference moves the same intent selector.")],
    observed: [...s4Frame, ...showAll("purpose-chips tab-overview", "Study 4 supports top or left tabs."),
      move("tabs", "rail.tabs", "A left strip is rendered in the Loom’s Tabs group."),
      move("purpose-chips", "rail.tabs", "Purpose chips use the left strip with the tabs."),
      move("verbs", "title.intent", "One of the three original verb layouts.")]
  });
  screen("s4-inferred", "Wheel & Tape · Inferred verbs", "study4-wheel-and-tape.html?verbs=infer#browse", "Wheel & Tape", {
    modes: deeper, features: ["intents"],
    proposed: [show("echo", "Keep inferred intent visible in the field, with the verb selector still available.")],
    observed: [...s4Frame, hide("verbs", "Inferred mode removes both explicit selectors."),
      show("echo", "An inferred Do or Teach indicator is shown; Go is implicit.")]
  });
  screen("lite-feed", "Drop · Lite · Front doors", "drop-lite.html?scene=front-doors", "Drop · Lite", {
    features: ["browse", "intents", "drops"], proposed: sourceDrops,
    observed: [...liteFrame, ...showAll("drop-feed drop-review listen tab-badges", "Lite uses Drops with Listen, cooking tabs and keyboard hints.", ["lite"]),
      show("work-feed", "Work and Power have their own card feed at the deeper depths.", deeper)]
  });
  screen("lite-door", "Drop · Lite · Behind the drops", "drop-lite.html?scene=doors", "Drop · Lite", {
    features: ["rooms", "crew", "prefs"], proposed: [...room, ...showAll("settings display-mode", "Settings uses the one display preference.")],
    observed: [...liteFrame, ...showAll("doors-sheet rooms crew apps settings", "The open Doors menu has Work, Chats, Crew, Wishes, Notes, Apps and Settings."),
      move("rooms", "right.rooms", "Room links are inside the Doors sheet in this scene.", ["lite"]),
      show("design-controls", "Lite, Work and Power selector is outside the window.")]
  });
  screen("lite-say", "Drop · Lite · Say it", "drop-lite.html?scene=say-it", "Drop · Lite", {
    features: ["browse", "voice", "intents"], proposed: [show("echo", "Show the spoken request and its interpretation.")],
    observed: [...liteFrame, show("echo", "The Drop bar echoes the transcript and interpreted action.")]
  });
  screen("lite-review", "Drop · Lite · Say yes", "drop-lite.html?scene=say-yes", "Drop · Lite", {
    features: ["drops", "approve"], proposed: [...sourceDrops, ...approval],
    observed: [...liteFrame, ...approval, show("drop-review", "The saved review context is shown at every depth."),
      ...showAll("drop-feed listen", "Only Lite uses the scrollable Drops feed and Listen here.", ["lite"]),
      show("system-auth", "The study shows Touch ID during gift approval.")]
  });
  screen("lite-cooking", "Drop · Lite · Cooking / Power", "drop-lite.html?scene=cooking", "Drop · Lite", {
    features: ["run", "driver"], proposed: [...run, show("expert", "Power can inspect the run trace.", ["power"])],
    observed: [...liteFrame, show("tab-badges", "Cooking has a ring and current step in the tab."),
      ...showAll("wheel tape lanes", "Deeper modes reveal wheel, tape and lanes.", deeper), show("expert", "Power reveals trace and budget.", ["power"])]
  });
  screen("lite-question", "Drop · Lite · Questions / generated surfaces", "drop-lite.html?scene=questions", "Drop · Lite", {
    features: ["approve", "connect"],
    proposed: [...sourceDrops, ...approval, ...showAll("connection-ask connections", "The result frame carries the pending decision and scoped sign-in.")],
    observed: [...liteFrame, ...approval, ...showAll("drop-review connection-ask", "The card holds sign-in and recommendation; generated controls stay in the middle.")]
  });
  screen("lite-guard", "Drop · Lite · Submit waits", "drop-lite.html?scene=the-line", "Drop · Lite", {
    features: ["guard"], proposed: [...approval, show("submit-guard", "Guard takes the driver strip during a held submission.")],
    observed: [...liteFrame, ...approval, ...showAll("submit-guard system-auth", "The held submission exposes the guard and an OS confirmation.")]
  });
  screen("lite-learn", "Drop · Lite · Learn", "drop-lite.html?scene=learn", "Drop · Lite", {
    features: ["teach"], proposed: [show("coach", "Explain anchors to the active worksheet.")],
    observed: [...liteFrame, show("coach", "Explain marks and Teach preview sit over the worksheet.")]
  });
  screen("lite-mac", "Outside on Mac", "drop-lite.html?scene=mac-outside", "Platform surfaces", {
    features: ["orb"], description: "OS-owned variant of the same Magican routes and run states.",
    proposed: [...detached, ...showAll("orb orb-drawer system-menu system-capture system-alert", "The helper exposes the notch, voice and Ask outside the window.")],
    observed: [...detached, ...showAll("orb orb-drawer system-menu system-capture system-alert", "The source illustrates menu bar, notch, quick voice and notifications.")]
  });
  screen("s4-oneapp", "Wheel & Tape · One app", "study4-wheel-and-tape.html#oneapp", "Platform surfaces", {
    modes: deeper, features: ["orb"],
    proposed: [...detached, ...showAll("orb orb-drawer system-menu system-capture system-alert", "The helper keeps the system entry points when windows close.")],
    observed: [...detached, ...showAll("orb orb-drawer system-menu system-capture", "Study 4 shows menu bar, notch, keyboard menu and Quick Automate.")]
  });
  screen("lite-linux", "Linux browser and tray", "drop-lite.html?scene=linux", "Platform surfaces", {
    features: ["browse", "systemFallback", "approve"],
    proposed: [...androidOrLinux, ...sourceDrops, ...approval],
    observed: [...liteFrame, hide("doors", "The study hides the labelled orb button in Linux."), ...androidOrLinux, ...drops, ...approval]
  });
  screen("startup-home", "Production startup · Home", "production-ui-startup.html", "Production startup", {
    modes: ["lite", "work"], features: ["browse", "startup", "crew", "dropPage"],
    proposed: [...home, ...room, ...showAll("echo receipt drop-page orb orb-drawer", "Readiness and queued work stay in their existing regions.")],
    observed: [...startupFrame, ...home, show("echo", "Submit control doubles as the trailing in-field label."),
      name("echo", "Submit · Go / Do / Teach", "Startup uses a send button in the same in-field space.")]
  });
  screen("startup-web", "Production startup · Browsing", "production-ui-startup.html", "Production startup", {
    modes: ["lite", "work"], features: ["browse", "dropPage", "startupWeb"],
    proposed: [
      ...showAll("rooms crew conversations lanes apps loom-trigger", "Plain browsing has the same Loom in folded form.", deeper),
      ...showAll("drop-page receipt orb orb-drawer", "The web page stays active; readiness can be read through Orb.")
    ],
    observed: [...startupFrame, hide("loom", "Normal web browsing starts with the rail folded."),
      hide("crew", "Presence is inside the folded Loom."),
      hide("conversations", "The conversation list is inside the folded Loom."),
      hide("feed-status", "Feed readiness lives on the separate Home tab."),
      hide("launch-mark", "The launch mark is in the Home feed heading.")
    ]
  });
  screen("first-empty", "First days · Empty Drops", "first-days-living-star.html?chapter=empty", "First days", {
    modes: ["lite", "work"], features: ["browse", "intents", "empty"],
    proposed: [...drops, ...hideAll("drop-review launch-mark", "The empty feed has no reviewed cards and the star owns the mark slot."),
      ...showAll("abilities empty-prompts empty-star", "The empty feed links to starter abilities.")],
    observed: [...firstDaysFrame, ...drops,
      ...hideAll("drop-review launch-mark", "Before the first card, the portrait owns the mark slot."),
      ...showAll("abilities empty-prompts empty-star", "The feed offers seven utterances and a route to What I can do."),
      move("empty-star", "stage.shortcuts", "The lively star sits inside the starter card.")]
  });
  screen("first-yes", "First days · First decision", "first-days-living-star.html?chapter=yes", "First days", {
    modes: ["lite", "work"], features: ["drops", "approve"],
    proposed: [...drops, ...approval],
    observed: [...firstDaysFrame, ...drops, ...approval]
  });
  screen("first-connect", "First days · In-Drop sign-in", "first-days-living-star.html?chapter=google", "First days", {
    modes: ["lite", "work"], features: ["drops", "connect"],
    proposed: [...drops, ...showAll("connection-ask connections", "The selected Drop carries the account access request and a route to Connections.")],
    observed: [...firstDaysFrame, ...drops, ...showAll("connection-ask connections", "Inline access, skip and Connections on a waiting Drop.")]
  });
  screen("first-rooms", "First days · Abilities and Connections", "first-days-living-star.html?chapter=abilities", "First days", {
    modes: ["lite", "work"], features: ["discover", "rooms"],
    proposed: account,
    observed: [...firstDaysFrame, ...account]
  });
  screen("first-later", "First days · Launch 2 and 10", "first-days-living-star.html?chapter=launch-ten", "First days", {
    modes: ["lite", "work"], features: ["drops"], proposed: drops,
    observed: [...firstDaysFrame, ...drops]
  });
  screen("onboard-flow", "Onboarding · Welcome and setup", "onboarding.html", "Onboarding", {
    features: ["setup"], proposed: setup,
    observed: [...setup, reviewControl]
  });
  screen("onboard-finish", "Onboarding · You’re set", "onboarding.html?scene=finish", "Onboarding", {
    features: ["browse", "prefs", "appearance"], proposed: [...showAll("settings display-mode theme layout setup-nav", "Onboarding finishes in Settings with one action into Home.")],
    observed: [...hideAll("verbs mic doors thread-trigger browser-menu", "A minimal onboarding Chrome stub wraps Settings."),
      ...showAll("settings setup-nav theme", "The settings summary, appearance and Open a new tab button complete setup."), reviewControl]
  });
  screen("onboard-browse", "Onboarding · Browse with setup paused", "onboarding.html?scene=browse", "Onboarding", {
    features: ["browse", "setup"],
    proposed: [...showAll("setup-progress setup-nav", "A native page keeps the resume path when setup is paused.")],
    observed: [...hideAll("verbs mic doors thread-trigger browser-menu", "The onboarding browser tab uses minimal chrome."),
      show("setup-nav", "Resume setup is the action in this tab."), reviewControl]
  });
  screen("mobile-go", "Mobile · Browser and Thread", "study5-mobile.html?mode=work#go", "Mobile", {
    modes: deeper, features: ["phone", "bound"], proposed: [...mobile, show("thread", "Phone Thread opens as an inset or a sheet.")],
    observed: [...mobile, show("thread", "Thread opens above the phone dock."), reviewControl]
  });
  screen("mobile-lite", "Mobile · Drops and Listen", "study5-mobile.html?mode=lite&drop=listen", "Mobile", {
    modes: ["lite"], features: ["phone", "drops", "voice", "phoneApproval"], proposed: [...mobile, ...drops, ...approval,
      ...showAll("system-auth echo mic", "Listen and capture reuse the pending decision."),
      move("echo", "handset.navigation", "The selected phone command is read back at the bottom."),
      move("mic", "handset.navigation", "Press the mic in the native dock.")],
    observed: [...mobile, ...drops, ...approval, ...showAll("system-auth echo mic", "Mobile Lite shows an echo and phone confirmation."),
      move("echo", "handset.navigation", "Phone capture echoes into the bottom command surface."),
      move("mic", "handset.navigation", "The mobile Drop bar contains Hold to answer."), reviewControl]
  });
  screen("mobile-run", "Mobile · Work / Power run", "study5-mobile.html?mode=work#run", "Mobile", {
    modes: deeper, features: ["phone", "phoneApproval"],
    proposed: [...mobile, ...approval,
      ...showAll("phone-run system-live system-auth", "The run and decision move to native phone surfaces."),
      show("expert", "Power shows trace detail on the selected run.", ["power"])],
    observed: [...mobile, ...approval, ...showAll("phone-run system-live system-auth", "The run pill expands into a progress and decision sheet."),
      show("expert", "Power shows extra depth about the selected run.", ["power"]), reviewControl]
  });
  screen("mobile-live", "Mobile · System and activity", "study5-mobile.html?mode=lite&drop=lock", "Mobile", {
    features: ["phoneLive"], proposed: [...detached, ...showAll("phone-status phone-run system-live system-alert system-widget system-capture", "OS owns live and lock-screen surfaces.")],
    observed: [...detached, ...showAll("phone-status phone-run system-live system-alert system-widget system-capture", "The studies demonstrate iOS and Android system equivalents."), reviewControl]
  });
  screen("drop-desktop", "Drop concept · Behind every Drop", "drop.html#behind", "References", {
    features: ["browse", "rooms", "search", "bound"], proposed: [...room, ...showAll("palette thread", "Search and chat use the same workspace destinations and binding.")],
    observed: [...hideAll("window-controls history verbs mic browser-menu thread-trigger", "The early concept draws a simplified command shell."),
      move("doors", "command.leading", "Its orb button opens chats, crew and work to the left of the Drop bar."),
      name("doors", "Orb", "The early concept uses the orb glyph and calls the control orb."),
      name("omnibar", "Drop bar", "The address and prompt share the Drop bar."),
      ...showAll("doors-sheet rooms crew conversations palette receipt", "The prototype shows the sidebar, Find anything, mentions and feedback.")]
  });
  screen("drop-phone", "Drop concept · Phone and lock screen", "drop.html", "References", {
    features: ["phone", "drops", "phoneLive"], proposed: [...mobile, ...drops,
      ...showAll("system-live system-alert system-widget system-capture", "Mobile system and browser entries share their Drop identity.")],
    observed: [...mobile, ...drops, ...showAll("system-live system-alert system-widget system-capture", "The original Drop shows lock, feed, run depth and widget."),
      name("omnibar", "Say it, or a URL", "The concept labels its combined command field by what it accepts.")]
  });

  const audits = [
    ["language", "Design language", "design-language.html", "Foundations", "Window anatomy diagram and component samples"],
    ["motion", "Motion & delight", "motion-and-delight.html", "Foundations", "Isolated tab, purpose, Loom, Thread, Orb and startup motion examples"],
    ["brand", "Brand mark", "brand-mark.html", "Foundations", "Mark, wordmark, motion and usage samples"],
    ["onboard-ref", "Onboarding reference", "reference/mobile-onboarding-prototype.html", "References", "External mobile onboarding reference"],
    ["how-it-fits", "How it fits", "how-it-fits.html", "Architecture", "Architecture diagrams and browser / helper contracts"],
    ["roadmap", "Roadmap", "roadmap.html", "Architecture", "Scope, ownership and phase maps"]
  ];
  const samples = {
    language: "tabs tab-badges circle omnibar verbs wheel capture loom lanes crew thread tape cursor coach work-feed theme layout",
    motion: "tabs purpose-chips tab-badges wheel loom lanes crew work-feed feed-status verbs omnibar thread orb orb-drawer launch-mark setup-progress tape",
    brand: "brand-tab launch-mark",
    "onboard-ref": "phone-status setup-progress setup-nav",
    "how-it-fits": "orb orb-drawer system-menu system-alert wheel tabs loom thread tape",
    roadmap: "tabs purpose-chips verbs loom crew conversations thread work-feed context-menu settings orb system-menu wheel tape circle"
  };
  for (const [id, label, source, group, description] of audits)
    screen(id, label, source, group, {
      description, audit: true, features: ["author"],
      observed: [reviewControl, ...showAll(samples[id], "Component sample, diagram or contract only.")],
      proposed: [reviewControl, ...showAll(samples[id], "This component is referenced independently of the window.")]
    });

  function pageOverrides(scene) {
    const source = scene.source.split(/[?#]/)[0];
    const changes = (pages[source]?.overrides || [])
      .filter(change => change.op === "hide" && !change.when)
      .map(change => hide(change.element, change.reason));
    if (source === "study4-wheel-and-tape.html" && scene.id !== "s4-oneapp")
      changes.push(show("circle", "The Study 4 peer-connected fixtures retain their title-bar Circle."),
        show("rooms", "The Study 4 Loom keeps its four rooms and their badges in the open and folded rail."));
    if (source === "drop-lite.html" && scene.id !== "lite-mac")
      changes.push(show("circle", "Drop-Lite retains the original Circle faces in its browser frame."));
    if (source === "production-ui-startup.html")
      changes.push(show("owner-avatar", "Startup Work retains the signed-in owner.", ["work"]));
    if (source === "first-days-living-star.html")
      changes.push(hide("thread-trigger", "Lite uses the original Drops toolbar.", ["lite"]),
        show("circle", "The original Drops fixture retains its visual Circle."));
    return changes;
  }

  function workspaceOverrides(scene, mode, model) {
    if (scene.audit || !model) return [];
    const changes = [];
    if (mode === "lite") changes.push(...["tabs", "purpose-chips", "tab-badges"].map(id =>
      move(id, "title.tabs", "Lite keeps the browser tabs visible above the workspace sheet.")));
    if (MagicanWorkspace.hasBrowserTabs(scene)) {
      changes.push(show("drop-page", "Drop page is a base browser action in its registered slot."),
        show("receipt", "The command bar has a receipt slot for submitted requests."),
        hide("orb-drawer", "The Orb notch stays available while browsing. Its readiness drawer opens on request."));
    }
    if (!scene.proposed.some(change => change.id === "loom" && change.op === "hide")) {
      changes.push(...showAll("rooms crew lanes conversations apps", "The shared fixture is available through Loom or Doors."));
      if (mode === "lite") {
        changes.push(hide("loom", "Lite opens workspace data through Doors."));
        changes.push(...[["rooms", "right.rooms"], ["crew", "right.crew"], ["lanes", "right.rooms"],
          ["conversations", "right.conversations"], ["apps", "right.rooms"]].map(([id, slot]) =>
          move(id, slot, "Lite opens the same workspace in a sheet.")));
      } else changes.push(show("loom-trigger", "The same rail can be opened or folded."));
    }
    if (!MagicanWorkspace.isHome(scene)) return changes;
    if (mode === "lite") changes.push(hide("doors-sheet", "Lite keeps the feed in view until Doors is opened."));
    const showIf = (id, condition, reason) => (condition ? show : hide)(id, reason);
    return [...changes,
      showIf("drop-feed", mode === "lite", "Lite presents the shared workspace items as Drops."),
      showIf("work-feed", mode !== "lite", "Work and Power present the shared workspace items as work cards."),
      show("feed-status", "The selected fixture supplies the same readiness and item counts."),
      showIf("listen", mode === "lite", "The playback control stays in the Lite Drops heading.")];
  }

  function workspaceStateOverrides(scene, mode, model) {
    if (!model || !MagicanWorkspace.isHome(scene)) return [];
    const showIf = (id, condition, reason) => (condition ? show : hide)(id, reason);
    const listenReason = MagicanWorkspace.listenUnavailable(model);
    return [
      showIf("launch-mark", Boolean(model.readiness) || scene.id === "startup-home" || (model.key !== "established" && model.items.length > 0),
        "The settled mark accompanies readiness and visible first-day items."),
      showIf("empty-star", model.key === "onboarded" && !model.items.length, "The lively star belongs to the empty new workspace."),
      showIf("empty-prompts", model.starters.length > 0, "The current fixture supplies the remaining starter prompts."),
      ...(mode === "lite" ? [{ id: "listen", op: listenReason ? "disable" : "enable", reason: listenReason || "The connected feed has Drops to play." }] : []),
      showIf("drop-review", model.items.length > 0, "Review is inside the card for the same record in every mode."),
      showIf("connection-ask", model.items.some(item => item.connection), "A connection request appears only on the item that needs it."),
      showIf("approval", model.items.some(item => item.confirm), "A decision stays bound to its item when presentation changes.")];
  }

  function compose(scene, mode, view = "proposed", extra = [], model) {
    if (view === "observed" && !scene.modes.includes(mode)) return null;
    // Preserve a hidden element’s last slot and label so the inspector can explain what moved.
    const entries = Object.fromEntries(Object.values(elements).map(item => [item.id, {
      id: item.id, label: item.name, slot: item.slot,
      visible: !scene.audit && !!item.base && item.modes.includes(mode), disabled: false, disabledReason: "",
      changes: []
    }]));
    const pageChanges = view === "proposed" && !scene.audit ? pageOverrides(scene) : [];
    const fixtureChanges = view === "proposed" ? [...workspaceOverrides(scene, mode, model), ...workspaceStateOverrides(scene, mode, model)] : [];
    for (const change of [...pageChanges, ...scene[view], ...fixtureChanges, ...extra]) {
      if (change.modes && !change.modes.includes(mode)) continue;
      const item = entries[change.id];
      item.changes.push(change);
      if (change.op === "show") item.visible = true;
      if (change.op === "hide") item.visible = false;
      if (change.op === "move") item.slot = change.slot;
      if (change.op === "name") item.label = change.label;
      if (change.op === "disable" || change.op === "enable") {
        item.disabled = change.op === "disable";
        item.disabledReason = item.disabled ? change.reason : "";
      }
    }
    const removed = new Set(extra.filter(change => change.test).map(change => change.id));
    const reachable = (id) => {
      if (removed.has(id) || scene.audit) return false;
      // Entries within closed surfaces remain reachable through their visible entry.
      if (id === "settings") return entries.doors.visible || entries["browser-menu"].visible;
      if (["display-mode", "theme", "layout"].includes(id)) return !removed.has("settings") &&
        (entries.settings.visible || entries.doors.visible || entries["browser-menu"].visible);
      if (id === "thread") return entries["thread-trigger"].visible;
      if (id === "doors-sheet") return mode === "lite" && entries.doors.visible;
      if (id === "loom") return mode !== "lite" && entries.doors.visible;
      return false;
    };
    const issues = [];
    for (const id of scene.features) {
      if (view === "proposed" && model && MagicanWorkspace.isHome(scene) &&
          ((id === "empty" && (model.key !== "onboarded" || model.items.length)) || (id === "drops" && !model.items.length) ||
          (id === "approve" && !model.items.some(item => item.confirm)) ||
          (id === "connect" && !model.items.some(item => item.connection)))) continue;
      for (const requirement of features[id].needs) {
        const alternatives = [requirement].flat();
        if (!alternatives.some(id => entries[id].visible || reachable(id)))
          issues.push({ type: "Dependency", ids: alternatives, message: features[id].name + " needs " + alternatives.map(id => elements[id].name).join(" or ") + "." });
      }
    }
    for (const [slot, [label, limit]] of Object.entries(slots)) {
      const visible = Object.values(entries).filter(entry => entry.visible && entry.slot === slot);
      if (!scene.audit && visible.length > limit)
        issues.push({ type: "Slot", ids: visible.map(item => item.id), message: label + " is claimed by " + visible.map(item => item.label).join(" and ") + "." });
      if (view === "observed" && slot === "command.context" && visible.length === 1 && visible[0].id !== "thread-trigger")
        issues.push({ type: "Slot", ids: [visible[0].id, "thread-trigger"], message:
          visible[0].label + " occupies the context entry used by Thread in Wheel & Tape." });
    }
    for (const entry of Object.values(entries)) {
      if (entry.visible && entry.label !== elements[entry.id].name)
        issues.push({ type: "Name", ids: [entry.id], message: elements[entry.id].name + " appears as “" + entry.label + "”." });
    }
    return { entries, issues, reachable };
  }

  // Review decisions describe distinct controls and cite the current assignments.
  const decisions = [
    ["Circle and the owner avatar", "Keep Circle in the title-bar context slot on peer-enabled fixtures. Startup keeps the signed-in owner in a dedicated identity slot. Account settings stay in Svelte.",
      "Wheel & Tape has device and peer faces; Drop-Lite has a face cluster; Startup draws an owner avatar inside the same container; onboarding has no Circle. Roadmap marks Circle and remote wheel deferred."],
    ["Doors, Loom, Thread and Drop page", "Doors opens the workspace sheet in Lite or Loom in Work and Power. Thread keeps its context slot. Drop page belongs beside browser navigation across user states and display modes.",
      "Wheel & Tape has Thread; Drop-Lite relabels Doors to Loom; Startup places Loom and Drop page together; First days uses Doors to open What I can do. Drop concept places an Orb-labelled rooms button before the field."],
    ["Orb and Listen", "Orb is the OS-side presence and voice notch. Listen belongs to the Drops feed. The mic starts input, while Listen reads reviewed results.",
      "Startup simulates the notch on the window edge. Drop-Lite uses the orb glyph for Doors and separately shows the macOS notch. Mobile uses native capture entry points and a feed Listen control."],
    ["Go, Do and Teach", "One intent selector, shown compactly in Lite. Default placement is the omnibar. Title or inferred layouts must keep the current verb perceivable and editable.",
      "Study 4 has three layouts. Drop-Lite and First days hide the selectors in Lite. Startup gives them to all its modes. iOS uses a dial; Android uses segments."],
    ["Tabs, purpose and run badges", "Default to top tabs. A left-tabs preference moves the whole strip including purpose and status, without duplicating it. A mobile switcher adapts the same roles.",
      "Study 4 includes purpose chips and an optional left strip; Drop-Lite uses cooking tabs, Startup and First days use simpler tabs; Motion illustrates purpose and run badges in isolation."],
    ["Loom, rooms and feeds", "Use one workspace directory for rooms, crew and conversation search. Lite Home shows Drops, Work and Power Home show the Work feed, with Drops reachable in either. Route labels identify destinations.",
      "Study 4’s Home, Projects, Capture and Inbox differ from Drop-Lite’s Work, Chats, Crew, Wishes, Notes, Apps and Settings. Startup has Home and Drops. First days adds What I can do and Connections."],
    ["Wheel, guard, capture and Tape", "Use at most two browser status strips. Guard takes the Wheel strip when it holds a submit. Any display mode keeps active authority or recording controls visible. Tape stays scoped to a selected run where supported.",
      "Study 4 has Wheel and Capture strips plus bottom Tape. Drop-Lite suppresses ordinary Wheel in Lite but preserves the submission guard. Startup’s request receipt belongs to its submitting region."],
    ["Setup and display preferences", "Expose one display preference under Settings with a shared route. Setup uses its own step navigation before it enters a browser window. Browser navigation and pending action rules remain independent of mode.",
      "Drop-Lite, First days, Startup and Mobile use external review switches; onboarding also chooses mode during setup; Study 4’s theme/layout controls are separate from display depth."],
    ["Platform substitutions", "Only substitute where the platform owns the affordance. Linux uses tray, notifications and omnibar mic. iOS and Android keep native system UI and mobile dock, with shared route and run identity.",
      "Study 4 and Drop-Lite show macOS external surfaces. Mobile has iOS Island/Live Activity and Android Live Update, assistant and Quick Settings. Reference pages remain reference material."]
  ];

  return { modes, slots, elements, features, screens, decisions, compose, pageOverrides, workspaceOverrides, workspaceStateOverrides };
})();
