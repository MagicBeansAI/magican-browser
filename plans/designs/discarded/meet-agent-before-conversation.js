(() => {
  const names = ["Pip", "Vera", "Milo", "Nova"];
  const voices = [
    {name:"Breeze", tone:"Bright · gentle", pitch:1.13, rate:1.02, hue:326, wave:[8,16,23,12,19,9,5]},
    {name:"Dusk", tone:"Low · steady", pitch:.84, rate:.89, hue:262, wave:[5,11,17,21,16,10,6]},
    {name:"Sunny", tone:"Warm · upbeat", pitch:1.28, rate:1.09, hue:26, wave:[10,22,12,24,13,21,9]},
    {name:"Slate", tone:"Clear · measured", pitch:1, rate:.94, hue:191, wave:[7,15,15,21,15,15,7]}
  ];
  const traits = [
    ["Warmth","Reserved","Warm"], ["Humour","Straight","Playful"],
    ["Sarcasm","Earnest","Dry"], ["Bluntness","Gentle","Direct"], ["Reply length","Brief","Detailed"]
  ];
  const presets = {
    "Friendly":[78,42,5,30,54], "Quick":[48,20,3,73,18],
    "Playful":[72,83,22,38,52], "Dry":[44,69,78,64,28]
  };
  const focusKinds = ["Everyday admin", "Work", "Learning", "Making things"];
  const reactions = {
    Pip: "Pip. Small name, big plans.",
    Vera: "Vera. Sounds like someone who checks the details.",
    Milo: "Milo. I could get used to that.",
    Nova: "Nova. Let’s make something shine."
  };
  const stages = ["Name","Voice","About you","Personality"];
  const escape = text => String(text).replace(/[&<>"']/g, character => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"})[character]);
  const button = (action, text, style = "", pressed) =>
    `<button type="button" data-action="${action}" class="${style}"${pressed === undefined ? "" : ` aria-pressed="${pressed}"`}>${text}</button>`;
  const defaults = firstName => ({name:"Magican", voice:0, user:firstName, focus:[], traits:[...presets.Friendly], preset:"Friendly", sound:false});

  function reply(profile, moment) {
    const [warmth, humour, sarcasm, bluntness, length] = profile.traits;
    const user = profile.user ? `, ${profile.user}` : "";
    if (moment === "preview") {
      const start = sarcasm > 60 ? "The calendar remains optimistic." :
        humour > 62 ? "Time for a tiny calendar rescue." :
        warmth > 65 ? `I’ve got you${user}.` : bluntness > 60 ? "Send an ETA." : "I can draft an ETA.";
      return start + (length >= 45 ? " Try “I’ll be there in ten minutes.”" : "");
    }
    const start = sarcasm > 60 ? "A thoughtful farewell without a dramatic receipt." :
      humour > 62 ? "A little farewell magic, budget intact." :
      warmth > 65 ? `I found three thoughtful options${user}.` : bluntness > 60 ? "Three picks, all under budget." : "Here’s your shortlist.";
    return start + (length >= 45 ? " Start with the illustrated notebook." : "");
  }

  const sampleFact = {
    id:"gift-budget", label:"Farewell gift budget", value:"₹1,500 for this gift"
  };
  function factsPanel(fact, offering, control) {
    return `<section class="ma-facts" aria-label="What I learned about you"><h3>What I learned about you</h3>
      ${fact ? `<div class="ma-fact-row"><span><b>${sampleFact.label}</b><br>${sampleFact.value}</span>${control("forget-fact","Delete")}</div>` :
        `<p>${offering ? "Remember this budget for the farewell gift?" : "No details saved from this Drop."}</p>
        ${offering ? control("remember-fact","Remember") : ""}`}</section>`;
  }
  window.meetAgentPreview = {defaults, reply, factsPanel};

  const styles = `
  :host { display:block; min-width:0; color:var(--ma-ink,var(--ink,#2b2230)); font:700 15px/1.45 var(--ma-font);
    --ma-paper:var(--agent-paper,var(--paper,#fff9f4)); --ma-card:var(--agent-card,var(--card,#fff));
    --ma-line:var(--agent-line,var(--line,#e8d8cf)); --ma-dim:var(--agent-dim,var(--soft,#655569));
    --ma-violet:var(--agent-violet,var(--plum,#624498)); --ma-pink:var(--agent-pink,var(--pink,#ffe3e5));
    --ma-lilac:var(--agent-lilac,var(--lilac,#eee4ff)); --ma-ink:var(--agent-ink,var(--ink,#2b2230)); }
  * { box-sizing:border-box; } [hidden] { display:none!important; }
  h2,h3,p { margin:0; } h2 { font:500 var(--heading-size,3rem)/var(--heading-leading,1.05) var(--ma-display); letter-spacing:var(--heading-spacing,-.025em); overflow-wrap:anywhere; }
  h3 { font:800 1rem/1.2 var(--ma-display); overflow-wrap:anywhere; }
  p { margin-top:8px; } button,input,textarea { font:inherit; color:inherit; } button { cursor:pointer; } button:disabled { cursor:default; }
  button:focus-visible,input:focus-visible,textarea:focus-visible { outline:3px solid var(--focus); outline-offset:2px; }
  .layout { display:grid; grid-template-columns:minmax(0,1fr) minmax(0,.92fr); gap:clamp(22px,5vw,68px); align-items:center; min-height:470px; }
  .flow,.art { min-width:0; } .flow { display:grid; gap:12px; }
  .top, .actions, .pills { display:flex; align-items:center; flex-wrap:wrap; gap:7px; } .top { justify-content:space-between; }
  .step { color:var(--ma-violet); font-size:.78rem; letter-spacing:.07em; font-weight:800; text-transform:uppercase; }
  .lead { color:var(--ma-dim); font-size:1.05rem; max-width:41ch; margin:0; }
  button { color:var(--on-card); background:var(--ma-card); border:1px solid var(--control-border); border-radius:11px; min-height:40px; padding:7px 12px; font-weight:800; }
  button:not(:disabled):hover,button[aria-pressed="true"] { border-color:var(--ma-violet); }
  .primary { border-color:transparent; background:var(--action,#a92c45); color:var(--on-action,#fff7f5); }
  .quiet { background:transparent; border-color:transparent; color:var(--ma-dim); }
  .small { min-height:36px; font-size:.8rem; }
  .pill { border-radius:100px; min-height:35px; padding:5px 12px; font-size:.85rem; }
  button[aria-pressed="true"]:not(.primary) { background:var(--selected); color:var(--on-selected); border-color:var(--focus); }
  .field { display:grid; gap:4px; font-weight:800; font-size:.88rem; min-width:0; }
  .field input,.prompt { width:100%; min-width:0; min-height:42px; background:var(--ma-card); padding:8px 10px; border:1px solid var(--ma-line); border-radius:10px; }
  .phrase { padding:9px 10px; background:var(--selected); border-radius:10px; color:var(--on-selected); overflow-wrap:anywhere; }
  .phrase small { display:block; margin-top:2px; }
  .note { color:var(--ma-dim); font-size:.8rem; }
  .voices { display:grid; grid-template-columns:repeat(2,minmax(0,1fr)); gap:7px; }
  .voice { text-align:left; min-width:0; }
  .voice b,.voice small { display:block; }
  .voice small { color:var(--ma-dim); font-weight:700; }
  .wave { height:25px; display:flex; align-items:center; gap:3px; color:var(--ma-violet); }
  .wave i { display:block; width:3px; height:var(--bar); background:currentColor; border-radius:8px; }
  .art { position:relative; isolation:isolate; overflow:hidden; display:grid; place-items:center; align-content:center; gap:18px; border-radius:25px; border:1px solid var(--ma-line); min-height:416px; padding:24px;
    background:radial-gradient(at 13% 8%,var(--ma-lilac),transparent 65%),radial-gradient(at 87% 88%,var(--ma-pink),transparent 65%),var(--ma-paper); }
  .pointer-glow { position:absolute; z-index:-1; top:0; left:0; width:min(64%,270px); aspect-ratio:1; pointer-events:none;
    background:radial-gradient(circle,var(--ma-lilac),color-mix(in srgb,var(--ma-pink) 65%,transparent) 35%,transparent 70%);
    opacity:0; transition:opacity var(--dur-base,280ms) ease-out,transform var(--dur-quick,160ms) ease-out; }
  .art.is-pointer-lit .pointer-glow { opacity:.78; }
  .frame { display:grid; place-items:center; width:min(100%,290px); aspect-ratio:1; border-radius:50%; background:color-mix(in srgb,var(--ma-card) 40%,transparent); box-shadow:0 0 0 1px color-mix(in srgb,var(--ma-violet) 25%,transparent); position:relative; }
  .brand-mark { width:76%; height:auto; }
  .frame.build .brand-mark { animation:assemble-mark var(--dur-slow,520ms) var(--ease-settle,ease-out) both; }
  @keyframes assemble-mark { 0% { opacity:0; transform:translateY(14px) scale(.78); } 72% { opacity:1; transform:translateY(-4px) scale(1.03); } }
  .frame.speaking::after { content:""; position:absolute; inset:5%; border:2px solid color-mix(in srgb,var(--ma-violet) 40%,transparent); border-radius:50%; animation:voice-pulse var(--dur-halo,1600ms) ease-out infinite; pointer-events:none; }
  @keyframes voice-pulse { 0% { transform:scale(.94); opacity:0; } 25% { opacity:.85; } 100% { transform:scale(1.08); opacity:0; } }
  .caption { color:var(--on-card); width:min(100%,340px); min-height:55px; padding:9px 12px; border-radius:11px; background:var(--ma-card); border:1px solid var(--ma-line); text-align:center; font-size:.88rem; overflow-wrap:anywhere; }
  .meters { display:grid; gap:6px; margin:0; }
  .meter { display:grid; grid-template-columns:minmax(0,1fr) 3ch; gap:3px 11px; padding:5px 9px; border:1px solid var(--ma-line); background:var(--ma-card); border-radius:10px; }
  .meter label { font-size:.83rem; } .meter output { text-align:right; font-variant-numeric:tabular-nums; color:var(--ma-violet); font-size:.83rem; }
  .meter input { grid-column:1 / -1; width:100%; margin:2px 0; accent-color:var(--ma-violet); }
  .ends { display:flex; justify-content:space-between; grid-column:1 / -1; color:var(--ma-dim); font-size:.7rem; }
  .sample { padding:11px; border:1px solid var(--ma-line); border-radius:12px; background:var(--ma-card); }
  .sample h3,.sample p { font-size:.86rem; }
  .announcement { position:absolute;width:1px;height:1px;overflow:hidden;clip-path:inset(50%);white-space:nowrap; }
  @media(max-width:680px) { .layout { grid-template-columns:1fr; min-height:auto; gap:15px; } .art { min-height:230px; grid-row:1; } .frame { width:min(100%,200px); } }
  @media(prefers-reduced-motion:reduce) { *,*::before,*::after { animation:none!important; transition:none!important; } .pointer-glow { display:none!important; } }
  `;

  class MeetAgent extends HTMLElement {
    constructor() {
      super();
      this.root = this.attachShadow({mode:"open"});
      this.stage = "intro";
      this.caption = "";
      this.profile = defaults("");
      this.playToken = 0;
    }
    connectedCallback() {
      if (!this.initialized) {
        this.initialized = true;
        this.profile.user = this.getAttribute("given-name") || "";
        this.root.innerHTML = `<style>${styles}</style><div id="view"></div><div id="announcement" class="announcement" aria-live="polite"></div>`;
        this.root.addEventListener("click", event => {
          const control = event.target.closest("button[data-action]");
          if (control) this.act(control.dataset.action);
        });
        this.root.addEventListener("input", event => this.input(event.target));
        this.root.addEventListener("change", event => this.slideSpoken(event.target));
        }
      this.render();

    }
    disconnectedCallback() {
      clearTimeout(this.stageTimer);
      if (this.stage === "build") this.stage = "about";
      this.cancelSpeech();
    }
    say(text) {
      this.caption = text;
      const caption = this.root.querySelector(".caption");
      if (caption) caption.textContent = text;
      const synth = window.speechSynthesis;
      if (!this.profile.sound || !synth) return;
      this.cancelSpeech();
      const local = synth.getVoices().filter(voice => voice.localService && /^en\b/i.test(voice.lang));
      if (!local.length) {
        if (caption) caption.textContent = text + " · Audio isn’t available here.";
        return;
      }
      const token = ++this.playToken;
      const voice = voices[this.profile.voice];
      const line = new SpeechSynthesisUtterance(text);
      line.voice = local[this.profile.voice % local.length];
      line.pitch = voice.pitch;
      line.rate = voice.rate;
      line.onstart = () => {
        if (token === this.playToken) this.root.querySelector(".frame")?.classList.add("speaking");
      };
      line.onend = line.onerror = () => {
        if (token !== this.playToken) return;
        this.utterance = null;
        this.root.querySelector(".frame")?.classList.remove("speaking");
      };
      this.utterance = line;
      synth.speak(line);
    }
    cancelSpeech() {
      this.playToken++;
      if (this.utterance && window.speechSynthesis) window.speechSynthesis.cancel();
      this.utterance = null;
      this.root.querySelector(".speaking")?.classList.remove("speaking");
    }
    go(stage, caption = "") {
      clearTimeout(this.stageTimer);
      this.cancelSpeech();
      this.stage = stage;
      this.caption = caption;
      this.render(true);
    }
    finish(applyDefaults = false) {
      if (applyDefaults) this.profile = defaults(this.getAttribute("given-name") || "");
      this.dispatchEvent(new CustomEvent("agent-ready",{bubbles:true, detail:structuredClone(this.profile)}));
    }
    controls(main, label, previous) {
      return `<div class="actions">${button(main,label,"primary")}${previous ? button(`back:${previous}`,"Back","quiet") : ""}</div>`;
    }
    render(focus = false) {
      const p = this.profile;
      const title = {
        intro:"Meet your agent", name:"Make it yours", voice:"Find a voice", build:"Hello there!",
        about:"A little about you", traits:"Find your style"
      }[this.stage];
      const progress = {name:0,voice:1,build:1,about:2,traits:3}[this.stage];
      const defaultCaption = {
        intro:"“Hi. I’m here to help with whatever you need done.”",
        name:"“Give me a name that feels right to you.”", voice:"“Tap a voice and listen to a preview.”",
        build:`“Hi, I’m ${escape(p.name)}.”`, about:"“Tell me what to call you, if you like.”",
        traits:`“${escape(reply(p,"preview"))}”`
      }[this.stage];
      let body;
      if (this.stage === "intro") {
        body = `<p class="lead">Give your assistant a name, a voice and a way of talking that suits you.</p>
          <div class="actions">${button("begin","Personalize","primary")}${button("defaults","Use defaults","quiet")}</div>`;
      } else if (this.stage === "name") {
        body = `<p class="lead">Pick a name or type your own.</p>
          <div class="pills" role="group" aria-label="Suggested names">${names.map((name,index) => button(`name:${index}`,name,"pill",p.name===name)).join("")}</div>
          <label class="field">Agent name <input id="agent-name" value="${escape(p.name)}" maxlength="24" autocomplete="off"></label>
          <div class="phrase"><b id="phrase">“Hey ${escape(p.name)}”</b><small>You can turn this on in Settings if this device supports it.</small></div>
          <div class="actions">${button("hear-name","Hear the name","small")}${button("surprise","Surprise me","small")}</div>
          ${this.controls("to-voice","Continue","intro")}`;
      } else if (this.stage === "voice") {
        body = `<p class="lead">Tap a card to hear ${escape(p.name)} in that voice.</p>
          <div class="voices" role="group" aria-label="Agent voices">${voices.map((voice,index) => button(`voice:${index}`,`<span class="wave" aria-hidden="true">${voice.wave.map(bar => `<i style="--bar:${bar}px"></i>`).join("")}</span><b>${voice.name}</b><small>${voice.tone}</small>`,"voice",p.voice===index)).join("")}</div>
          <p class="note">The preview uses voices available on this device.</p>${this.controls("build","Continue","name")}`;
      } else if (this.stage === "build") {
        body = `<p class="lead">${escape(p.name)} is taking shape.</p><div class="actions">${button("skip-build","Skip animation","quiet")}</div>`;
      } else if (this.stage === "about") {
        body = `<p class="lead">Add a nickname and pick anything you’d like help with. Both are optional.</p>
          <label class="field">What should I call you? <input id="user-name" value="${escape(p.user)}" maxlength="30" autocomplete="off"></label>
          <div class="pills" role="group" aria-label="Areas of focus">${focusKinds.map((kind,index) => button(`focus:${index}`,kind,"pill",p.focus.includes(kind))).join("")}</div>
          ${this.controls("to-traits","Continue","voice")}`;
      } else if (this.stage === "traits") {
        body = `<p class="lead">Pick a style, then change anything you like.</p>
          <div class="pills" role="group" aria-label="Personality styles">${Object.keys(presets).map(preset => button(`preset:${preset}`,preset,"pill",p.preset===preset)).join("")}</div>
          <div class="meters">${traits.map(([label,low,high],index) => `<div class="meter"><label for="trait-${index}">${label}</label><output id="value-${index}" for="trait-${index}">${p.traits[index]}</output><input type="range" id="trait-${index}" data-trait="${index}" min="0" max="100" value="${p.traits[index]}"><span class="ends"><span>${low}</span><span>${high}</span></span></div>`).join("")}</div>
          <div class="sample"><h3>“I’m running late.”</h3><p id="style-sample">${escape(reply(p,"preview"))}</p>${button("hear-style","Hear sample","quiet small")}</div>
          <p class="note">You can say “be less sarcastic” anytime. Find more traits in Workspace settings.</p>
          ${this.controls("finish","Make a first Drop","about")}`;
      }
      const soundLabel = p.sound ? "Mute previews" : "Enable sound";
      const building = this.stage === "build";
      const art = `<div class="art"><span class="pointer-glow" aria-hidden="true"></span><div class="frame ${building ? "build" : ""}"><img class="brand-mark" src="brand/mark-onboarding-star.svg" alt=""></div><p class="caption" aria-live="polite">${this.caption ? escape(this.caption) : defaultCaption}</p></div>`;
      const step = progress === undefined ? "Your assistant" : `${stages[progress]} · ${progress+1} of ${stages.length}`;
      this.root.getElementById("view").outerHTML = `<div id="view" class="layout"><div class="flow"><div class="top"><span class="step">${step}</span>${button("sound",soundLabel,"quiet small",p.sound)}</div><h2 tabindex="-1">${title}</h2>${body}${this.stage!=="intro" ? button("defaults","Skip personalization","quiet small") : ""}</div>${art}</div>`;
      if (focus) {
        this.root.querySelector("h2").focus({preventScroll:true});
      }
    }
    input(target) {
      if (target.id === "user-name") { this.profile.user = target.value.trim(); return; }
      if (target.id === "agent-name") {
        this.profile.name = target.value.trim() || "Magican";
        this.root.getElementById("phrase").textContent = `“Hey ${this.profile.name}”`;
        for (const pill of this.root.querySelectorAll('[data-action^="name:"]')) {
          pill.setAttribute("aria-pressed", String(pill.textContent === this.profile.name));
        }
        return;
      }
      if (target.dataset.trait === undefined) return;
      const index = Number(target.dataset.trait);
      this.profile.preset = "";
      this.profile.traits[index] = Number(target.value);
      this.root.getElementById(`value-${index}`).value = target.value;
      this.root.getElementById("style-sample").textContent = reply(this.profile,"preview");
      for (const preset of this.root.querySelectorAll('[data-action^="preset:"]')) preset.setAttribute("aria-pressed","false");
    }
    slideSpoken(target) {
      if (target.dataset.trait === undefined) return;
      const index = Number(target.dataset.trait);
      this.say(`${traits[index][0]} at ${target.value}. ${reply(this.profile,"preview")}`);
    }
    redrawControl(action) {
      const scroll = this.root.getElementById("view").scrollTop;
      this.render();
      this.root.getElementById("view").scrollTop = scroll;
      [...this.root.querySelectorAll("[data-action]")].find(button => button.dataset.action === action)?.focus({preventScroll:true});
    }
    act(action) {
      const [kind,value] = action.split(":");
      const p = this.profile;
      if (kind === "back") { this.go(value); return; }
      if (kind === "sound") {
        p.sound = !p.sound;
        if (!p.sound) this.cancelSpeech();
        this.redrawControl(action);
        if (p.sound) this.say(`Hi, I’m ${p.name}. Captions are on.`);
        return;
      }
      if (kind === "begin") { this.go("name"); return; }
      if (kind === "defaults") { this.finish(true); return; }
      if (kind === "name" || kind === "surprise") {
        const alternatives = names.filter(name => name !== p.name);
        p.name = kind === "name" ? names[+value] : alternatives[Math.floor(Math.random() * alternatives.length)];
        this.redrawControl(action);
        this.say(reactions[p.name]);
        return;
      }
      if (kind === "hear-name") { this.say(reactions[p.name] || `${p.name}. I’ll answer to that.`); return; }
      if (kind === "to-voice") { this.go("voice"); return; }
      if (kind === "voice") { p.voice = +value; this.redrawControl(action); this.say(`Hi, I’m ${p.name}. This is ${voices[p.voice].name}.`); return; }
      if (kind === "build") {
        this.go("build");
        this.say(`Hi, I’m ${p.name}.`);
        this.stageTimer = setTimeout(() => this.go("about"), matchMedia("(prefers-reduced-motion: reduce)").matches ? 0 : 1070);
        return;
      }
      if (kind === "skip-build") { this.go("about"); return; }
      if (kind === "focus") {
        const label = focusKinds[+value];
        p.focus = p.focus.includes(label) ? p.focus.filter(item => item !== label) : [...p.focus,label];
        this.redrawControl(action); return;
      }
      if (kind === "to-traits") { this.go("traits"); return; }
      if (kind === "preset") {
        p.preset = value; p.traits = [...presets[value]]; this.redrawControl(action); this.say(reply(p,"preview")); return;
      }
      if (kind === "hear-style") { this.say(reply(p,"preview")); return; }
      if (kind === "finish") { this.finish(); return; }
    }
  }
  customElements.define("magican-meet-agent",MeetAgent);
})();
