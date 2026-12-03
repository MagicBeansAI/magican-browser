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
    if (moment === "conversation") {
      const start = sarcasm > 60 ? "One thing at a time. The to-do list will survive." :
        humour > 62 ? "Let’s make a tiny plan with an outsized chance of working." :
        warmth > 65 ? `We can work through that together${user}.` :
        bluntness > 60 ? "Let’s pick the first thing to do." : "I can help you get started.";
      return start + (length >= 45 ? " What would a good result look like?" : "");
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

  const starOutline = "M88 12C98 12 103 36 113 48C121 57 143 51 151 60C161 72 139 85 128 98C118 109 137 132 127 142C116 152 99 132 88 132C76 132 59 152 48 142C38 132 56 110 47 99C37 86 16 74 22 63C28 52 53 57 63 48C74 37 78 12 88 12Z";
  function portrait(building) {
    const pixels = building ? Array.from({length:15},(_,row) =>
      `<g class="pixel-line" style="--row:${row}">${Array.from({length:14},(_,column) =>
        `<rect class="pixel" x="${18+column*10}" y="${6+row*10}" width="9" height="9" rx="2"/>`
      ).join("")}</g>`
    ).join("") : "";
    return `<svg class="pixel-face" viewBox="0 0 176 170" aria-hidden="true">
      <defs>
        <path id="mascot-outline" d="${starOutline}"/>
        <clipPath id="mascot-clip"><use href="#mascot-outline"/></clipPath>
        <linearGradient id="mascot-gold" x1="28%" y1="0%" x2="68%" y2="100%">
          <stop class="star-light" offset="0"/><stop class="star-gold" offset=".58"/><stop class="star-deep" offset="1"/>
        </linearGradient>
      </defs>
      <ellipse class="mascot-shadow" cx="88" cy="157" rx="39" ry="5.5"/>
      <g class="portrait-base">
        <path class="mascot-limbs" d="M52 103q-12 13-21 9m94-9q16 3 21-10m-82 35-2 21q-3 5-10 5m59-25 2 21q3 4 10 4"/>
        <use class="mascot-body" href="#mascot-outline"/>
        <path class="mascot-sheen" d="M81 26q-6 16-14 25M34 66q12 4 27 1"/>
      </g>
      ${building ? `<g class="portrait-pixels" clip-path="url(#mascot-clip)">${pixels}</g>` : ""}
      <g class="mascot-features">
        <g class="face-cheeks"><ellipse cx="56" cy="101" rx="8" ry="4.6"/><ellipse cx="120" cy="101" rx="8" ry="4.6"/></g>
        <path class="mascot-bridge" d="M79 77q9-8 18 0"/>
        <circle class="mascot-lens" cx="65" cy="78" r="16"/><circle class="mascot-lens" cx="111" cy="78" r="16"/>
        <g class="face-eyes">
          <circle cx="65" cy="79" r="7.6"/><circle cx="111" cy="79" r="7.6"/>
          <g class="eye-glint"><circle cx="62.7" cy="76.6" r="2.9"/><circle cx="108.7" cy="76.6" r="2.9"/><circle cx="67.3" cy="81.1" r="1.2"/><circle cx="113.3" cy="81.1" r="1.2"/></g>
        </g>
        <path class="face-blink" d="M58 80q7-8 14 0m32 0q7-8 14 0"/>
        <path class="face-smile" d="M79 99q9 12 18 0"/>
        <g class="face-mouth"><path d="M79 98q9 4 18 0c0 15-18 15-18 0Z"/><path class="mouth-rose" d="M84 106q4-4 8 0-4 4-8 0Z"/></g>
      </g>
      <g class="mascot-status">
        <g class="listen-glints"><path d="M149 51q7-8 8-16m-3 20q8-5 12-13"/><circle cx="150" cy="28" r="2"/></g>
        <g class="think-dots"><circle cx="145" cy="40" r="2.3"/><circle cx="153" cy="34" r="2.7"/><circle cx="162" cy="30" r="3"/></g>
        <g class="happy-sparks"><path d="M147 35v12m-6-6h12M28 42v8m-4-4h8"/><circle cx="156" cy="27" r="2"/></g>
      </g>
    </svg>`;
  }
  const styleRequests = [
    {pattern:/\b(shorter|short replies|brief|concise|fewer words)\b/i, index:4, value:20, acknowledgment:"I’ll keep it brief."},
    {pattern:/\b(longer|more detail|more detailed|explain more)\b/i, index:4, value:82, acknowledgment:"I’ll give you more detail."},
    {pattern:/\b(less sarcastic|no sarcasm|more sincere|more earnest)\b/i, index:2, value:5, acknowledgment:"I’ll keep it earnest."},
    {pattern:/\b(more sarcastic|drier|dry humour|dry humor)\b/i, index:2, value:77, acknowledgment:"I’ll use a little more dry humour."},
    {pattern:/\b(warmer|friendlier|more friendly|kinder)\b/i, index:0, value:84, acknowledgment:"I’ll be a little warmer."},
    {pattern:/\b(more direct|blunter|more blunt|get to the point)\b/i, index:3, value:79, acknowledgment:"I’ll get to the point."},
    {pattern:/\b(funnier|more playful|more humour|more humor)\b/i, index:1, value:78, acknowledgment:"I’ll make it more playful."}
  ];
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
  @keyframes assemble-mark { 0% { opacity:0; transform:translateY(14px) scale(.78); } 72% { opacity:1; transform:translateY(-4px) scale(1.03); } }
  .frame.speaking::after { content:""; position:absolute; inset:5%; border:2px solid color-mix(in srgb,var(--ma-violet) 40%,transparent); border-radius:50%; animation:voice-pulse var(--dur-halo,1600ms) ease-out infinite; pointer-events:none; }
  @keyframes voice-pulse { 0% { transform:scale(.94); opacity:0; } 25% { opacity:.85; } 100% { transform:scale(1.08); opacity:0; } }
  .pixel-face { width:85%; height:auto; overflow:visible;
    --mascot-ink:color-mix(in srgb,#442935 83%,var(--ma-violet));
    --mascot-rouge:color-mix(in srgb,#f58c92 89%,var(--action)); }
  .star-light { stop-color:color-mix(in srgb,#fff2b4 87%,var(--ma-pink)); }
  .star-gold { stop-color:color-mix(in srgb,#ffd971 91%,var(--action)); }
  .star-deep { stop-color:color-mix(in srgb,#f3ad49 87%,var(--action)); }
  .mascot-shadow { fill:var(--ma-violet); opacity:.14; }
  .mascot-limbs,.mascot-bridge,.face-smile,.face-blink { fill:none; stroke:var(--mascot-ink); stroke-linecap:round; }
  .mascot-limbs { stroke-width:5; }
  .mascot-bridge { stroke-width:3; }
  .mascot-body { fill:url(#mascot-gold); stroke:color-mix(in srgb,#d88f37 76%,var(--ma-violet)); stroke-width:1.5; }
  .mascot-sheen { fill:none; stroke:#fff9d9; opacity:.71; stroke-width:3; stroke-linecap:round; }
  .mascot-lens { fill:#fff7e4; stroke:var(--mascot-ink); stroke-width:3.1; }
  .face-eyes,.face-mouth { fill:var(--mascot-ink); }
  .face-blink { display:none; stroke-width:2.7; }
  .face-smile { stroke-width:3.1; }
  .eye-glint { fill:#fffdf7; }
  .mouth-rose { fill:var(--mascot-rouge); }
  .face-cheeks { fill:var(--mascot-rouge); opacity:.78; }
  .face-mouth { opacity:0; transform-box:fill-box; transform-origin:center 20%; }
  .frame.blink .face-eyes { display:none; }
  .frame.blink .face-blink { display:block; }
  .frame.speaking .face-smile { opacity:0; }
  .frame.speaking .face-mouth { opacity:1; animation:syllables 475ms ease-in-out infinite; }
  @keyframes syllables { 0%,100% { transform:scale(.94,.7); } 48% { transform:scale(1.03,1); } 72% { transform:scale(.95,.84); } }
  .mascot-status { color:var(--ma-violet); fill:currentColor; }
  .mascot-status path { fill:none; stroke:currentColor; stroke-width:1.9; stroke-linecap:round; }
  .listen-glints,.think-dots,.happy-sparks { opacity:0; }
  .frame[data-expression="listening"] .listen-glints,
  .frame[data-expression="thinking"] .think-dots,
  .frame.is-happy .happy-sparks { opacity:.83; }
  .frame.is-happy .pixel-face { animation:mascot-bounce var(--dur-handoff,350ms) var(--ease-settle,ease-out) both; }
  @keyframes mascot-bounce { 45% { transform:translateY(-5px) rotate(-2deg); } }
  .portrait-pixels { display:none; }
  .pixel { fill:url(#mascot-gold); }
  .frame.build .portrait-pixels { display:block; animation:tiles-settle 220ms 620ms forwards; }
  .frame.build .pixel-line { animation:assemble-mark 260ms var(--ease-settle,ease-out) both; animation-delay:calc(var(--row)*30ms); }
  .frame.build .portrait-base,.frame.build .mascot-features { animation:assemble-mark 330ms 400ms both; }
  @keyframes tiles-settle { to { opacity:0; } }
  .conversation { width:min(100%,400px); display:grid; gap:8px; }
  .conversation .caption { width:100%; text-align:left; margin:0; }
  .heard { margin:0; color:var(--ma-dim); font-size:.81rem; overflow-wrap:anywhere; }
  .name-row { display:grid; grid-template-columns:minmax(0,1fr) auto; gap:6px; align-items:end; }
  .talk-form { display:grid; grid-template-columns:minmax(0,1fr) auto auto; gap:6px; align-items:center; }
  .talk-form input { min-width:0; width:100%; min-height:40px; padding:8px 9px; border:1px solid var(--control-border); border-radius:9px; background:var(--ma-card); color:var(--on-card); }
  .talk-form input::placeholder { color:var(--muted-card); opacity:1; }
  .voice-status { margin:0; color:var(--ma-dim); font-size:.79rem; }
  .art.conversation-art { align-content:center; gap:13px; }
  .art.conversation-art .frame { width:min(100%,188px); }
  .caption { color:var(--on-card); width:min(100%,340px); min-height:55px; padding:9px 12px; border-radius:11px; background:var(--ma-card); border:1px solid var(--ma-line); text-align:center; font-size:.88rem; overflow-wrap:anywhere; }
  .meters { display:grid; gap:6px; margin:0; }
  .meter { display:grid; grid-template-columns:minmax(0,1fr) 3ch; gap:3px 11px; padding:5px 9px; border:1px solid var(--ma-line); background:var(--ma-card); border-radius:10px; }
  .meter label { font-size:.83rem; } .meter output { text-align:right; font-variant-numeric:tabular-nums; color:var(--ma-violet); font-size:.83rem; }
  .meter input { grid-column:1 / -1; width:100%; margin:2px 0; accent-color:var(--ma-violet); }
  .ends { display:flex; justify-content:space-between; grid-column:1 / -1; color:var(--ma-dim); font-size:.7rem; }
  .announcement { position:absolute;width:1px;height:1px;overflow:hidden;clip-path:inset(50%);white-space:nowrap; }
  @media(max-width:680px) { .layout { grid-template-columns:1fr; min-height:auto; gap:15px; } .art { min-height:230px; grid-row:1; } .frame { width:min(100%,200px); } }
  @media(prefers-reduced-motion:reduce) { *,*::before,*::after { animation:none!important; transition:none!important; } .pointer-glow,.frame.build .portrait-pixels { display:none!important; } }
  `;

  class MeetAgent extends HTMLElement {
    constructor() {
      super();
      this.root = this.attachShadow({mode:"open"});
      this.stage = "intro";
      this.caption = "";
      this.profile = {...defaults(""),sound:true};
      this.playToken = 0;
      this.captureToken = 0;
      this.draft = "";
      this.heard = "";
      this.voiceStatus = "";
      this.hotkeys = event => this.onVoiceKey(event);
      this.cancelOnLeave = () => { if (document.hidden) this.stopListening(true); };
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
        this.root.addEventListener("change", event => {
          if (event.target.id === "user-name") this.confirmName();
          else this.slideSpoken(event.target);
        });
        this.root.addEventListener("keydown", event => {
          if (event.target.id === "user-name" && event.key === "Enter" && !event.isComposing) this.confirmName();
        });
        this.root.addEventListener("submit", event => {
          if (event.target.id !== "talk-form") return;
          event.preventDefault();
          this.send(this.draft);
        });
      }
      window.addEventListener("keydown",this.hotkeys);
      window.addEventListener("keyup",this.hotkeys);
      document.addEventListener("visibilitychange",this.cancelOnLeave);
      this.render();
      this.blinkTimer = setInterval(() => {
        const frame = this.root.querySelector(".frame");
        if (!frame?.querySelector(".pixel-face") || this.stage === "build" || document.hidden ||
            matchMedia("(prefers-reduced-motion: reduce)").matches) return;
        frame.classList.add("blink");
        setTimeout(() => frame.classList.remove("blink"),145);
      },4100);
    }
    disconnectedCallback() {
      clearTimeout(this.stageTimer);
      clearInterval(this.blinkTimer);
      clearTimeout(this.happyTimer);
      this.happy = false;
      window.removeEventListener("keydown",this.hotkeys);
      window.removeEventListener("keyup",this.hotkeys);
      document.removeEventListener("visibilitychange",this.cancelOnLeave);
      clearTimeout(this.nameTimer);
      this.stopListening(true);
      if (this.stage === "build") this.stage = "about";
      this.cancelSpeech();
    }
    say(text) {
      this.caption = text;
      const caption = this.root.querySelector(".caption");
      if (caption) caption.textContent = text;
      const synth = window.speechSynthesis;
      this.cancelSpeech();
      if (!this.profile.sound || !synth || this.listening) return;
      const available = synth.getVoices();
      const local = available.filter(voice => voice.localService);
      const english = local.filter(voice => /^en\b/i.test(voice.lang));
      const candidates = english.length ? english : local;
      if (available.length && !candidates.length) {
        this.root.getElementById("announcement").textContent = "Audio isn’t available here. Captions show the reply.";
        return;
      }
      const token = ++this.playToken;
      const voice = voices[this.profile.voice];
      const line = new SpeechSynthesisUtterance(text);
      line.lang = "en-US";
      if (candidates.length) line.voice = candidates[this.profile.voice % candidates.length];
      line.pitch = voice.pitch;
      line.rate = voice.rate;
      line.onstart = () => {
        if (token !== this.playToken) return;
        this.talking = true;
        this.syncFace();
      };
      const finishPlayback = () => {
        if (token !== this.playToken) return;
        this.utterance = null;
        this.talking = false;
        this.syncFace();
      };
      line.onend = finishPlayback;
      line.onerror = () => {
        if (token !== this.playToken) return;
        finishPlayback();
        this.root.getElementById("announcement").textContent = "Audio isn’t available here. Captions show the reply.";
      };
      this.utterance = line;
      synth.speak(line);
    }
    cancelSpeech() {
      this.playToken++;
      if (this.utterance && window.speechSynthesis) window.speechSynthesis.cancel();
      this.utterance = null;
      this.talking = false;
      this.syncFace();
    }
    go(stage, caption = "") {
      clearTimeout(this.stageTimer);
      clearTimeout(this.nameTimer);
      this.stopListening(true);
      this.cancelSpeech();
      this.stage = stage;
      this.caption = caption;
      this.render(true);
      if (caption) this.say(caption);
    }
    greeting() {
      return this.profile.user ? `Nice to meet you, ${this.profile.user}. I’ll call you ${this.profile.user}.` : "That’s okay. You can tell me your name anytime.";
    }
    expression() {
      if (this.talking) return "speaking";
      if (this.checkingVoice) return "thinking";
      if (this.listening) return "listening";
      return this.happy ? "happy" : "rest";
    }
    syncFace() {
      const frame = this.root.querySelector(".frame");
      if (!frame) return;
      frame.dataset.expression = this.expression();
      frame.classList.toggle("speaking",Boolean(this.talking));
      frame.classList.toggle("is-happy",Boolean(this.happy));
    }
    celebrate() {
      this.happy = true;
      this.syncFace();
      clearTimeout(this.happyTimer);
      this.happyTimer = setTimeout(() => {
        this.happy = false;
        this.syncFace();
      },1150);
    }
    confirmName() {
      clearTimeout(this.nameTimer);
      if (this.stage !== "about" || this.lastNameSpoken === this.profile.user) return;
      this.lastNameSpoken = this.profile.user;
      if (this.profile.user) this.celebrate();
      this.say(this.greeting());
    }
    meetYou() {
      return this.profile.user ? `Is ${this.profile.user} what I should call you?` : "What should I call you?";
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
          <div class="name-row"><label class="field">What should I call you? <input id="user-name" value="${escape(p.user)}" maxlength="30" autocomplete="off"></label>
          ${button("talk",this.listening ? "Stop" : "Talk","small")}
          </div><p class="voice-status" id="voice-status" role="status">${escape(this.voiceStatus || "Try saying “Call me Sam.”")}</p>
          <div class="pills" role="group" aria-label="Areas of focus">${focusKinds.map((kind,index) => button(`focus:${index}`,kind,"pill",p.focus.includes(kind))).join("")}</div>
          ${this.controls("to-traits","Continue","voice")}`;
      } else if (this.stage === "traits") {
        body = `<p class="lead">Pick a style, then change anything you like.</p>
          <div class="pills" role="group" aria-label="Personality styles">${Object.keys(presets).map(preset => button(`preset:${preset}`,preset,"pill",p.preset===preset)).join("")}</div>
          <div class="meters">${traits.map(([label,low,high],index) => `<div class="meter"><label for="trait-${index}">${label}</label><output id="value-${index}" for="trait-${index}">${p.traits[index]}</output><input type="range" id="trait-${index}" data-trait="${index}" min="0" max="100" value="${p.traits[index]}"><span class="ends"><span>${low}</span><span>${high}</span></span></div>`).join("")}</div>
          <p class="note">Try asking me to be less sarcastic or to keep it brief.</p>
          ${this.controls("finish","Continue","about")}`;
      }
      const soundLabel = p.sound ? "Mute voice" : "Unmute voice";
      const building = this.stage === "build";
      const showsFace = ["build","about","traits"].includes(this.stage);
      const conversation = this.stage === "traits";
      const caption = `<p class="caption"${conversation ? ' id="style-sample"' : ""} aria-live="polite">${this.caption ? escape(this.caption) : defaultCaption}</p>`;
      const art = `<div class="art ${conversation ? "conversation-art" : ""}"><span class="pointer-glow" aria-hidden="true"></span>
        <div class="frame ${building ? "build" : ""}">${showsFace ? portrait(building) : '<img class="brand-mark" src="brand/mark-onboarding-star.svg" alt="">'}</div>
        ${conversation ? this.conversation(caption) : caption}</div>`;
      const step = progress === undefined ? "Your assistant" : `${stages[progress]} · ${progress+1} of ${stages.length}`;
      this.root.getElementById("view").outerHTML = `<div id="view" class="layout"><div class="flow"><div class="top"><span class="step">${step}</span>${button("sound",soundLabel,"quiet small",!p.sound)}</div><h2 tabindex="-1">${title}</h2>${body}${this.stage!=="intro" ? button("defaults","Skip personalization","quiet small") : ""}</div>${art}</div>`;
      this.syncFace();
      if (focus) {
        this.root.querySelector("h2").focus({preventScroll:true});
      }
    }
    conversation(caption) {
      return `<section class="conversation" aria-label="Try a conversation">
        <h3>Talk to ${escape(this.profile.name)}</h3>
        ${this.heard ? `<p class="heard"><b>You</b> · ${escape(this.heard)}</p>` : ""}
        ${caption}
        <form class="talk-form" id="talk-form"><input id="talk-input" aria-label="Message to your agent" maxlength="200" autocomplete="off"
          placeholder="Say or type something…" value="${escape(this.draft)}">
          ${button("talk",this.listening ? "Stop" : "Talk","small")}
          <button class="primary small" type="submit">Send</button>
        </form>
        <div class="pills" aria-label="Things to try">${button("example:brief","Keep it brief","pill")}${button("example:warm","Be warmer","pill")}</div>
        <p class="voice-status" id="voice-status" role="status">${escape(this.voiceStatus || "Hold Option to talk, or type a message. This is a preview.")}</p>
      </section>`;
    }
    send(input) {
      const message = input.trim().slice(0,200);
      if (!message || this.stage !== "traits") return;
      if (this.listening || this.checkingVoice) this.stopListening(true);
      this.heard = message;
      this.draft = "";
      this.voiceStatus = "";
      const adjustment = styleRequests.find(request => request.pattern.test(message));
      if (adjustment) {
        this.profile.traits[adjustment.index] = adjustment.value;
        this.profile.preset = "";
      }
      this.render();
      this.root.getElementById("talk-input").focus({preventScroll:true});
      this.say(adjustment ? `${adjustment.acknowledgment} ${reply(this.profile,"preview")}` : reply(this.profile,"conversation"));
    }
    setVoiceStatus(message) {
      this.voiceStatus = message;
      this.syncFace();
      const status = this.root.getElementById("voice-status");
      if (status) status.textContent = message || (this.stage === "about" ? "Try saying “Call me Sam.”" : "Hold Option to talk, or type a message. This is a preview.");
      const talk = this.root.querySelector('[data-action="talk"]');
      if (talk) talk.textContent = this.listening ? "Stop" : "Talk";
    }
    async listen() {
      if (!["traits","about"].includes(this.stage) || this.listening || this.checkingVoice) return;
      const recognition = window.SpeechRecognition;
      if (typeof recognition?.available !== "function" || !("processLocally" in recognition.prototype)) {
        this.setVoiceStatus("Voice input isn’t ready here. You can type or try an example.");
        return;
      }
      this.cancelSpeech();
      const token = ++this.captureToken;
      this.checkingVoice = true;
      this.setVoiceStatus("Checking voice input…");
      const lang = "en-US";
      try {
        const status = await recognition.available({langs:[lang],processLocally:true});
        if (token !== this.captureToken || !this.isConnected) return;
        this.checkingVoice = false;
        if (status !== "available") {
          this.setVoiceStatus("Voice input on this device isn’t ready. You can type instead.");
          return;
        }
        const session = new recognition();
        session.lang = lang;
        session.processLocally = true;
        session.onstart = () => {
          if (token !== this.captureToken) return;
          this.setVoiceStatus("Listening…");
        };
        session.onresult = event => {
          if (token !== this.captureToken) return;
          const message = event.results[event.resultIndex]?.[0]?.transcript;
          this.stopListening(true);
          if (!message) return;
          if (this.stage === "about") {
            const name = message.replace(/^(?:(?:please )?call me|my name is|i(?:’|')?m|i am)\s+/i,"").trim().replace(/[.!?]+$/,"").slice(0,30);
            if (!name) return;
            this.profile.user = name;
            this.root.getElementById("user-name").value = name;
            this.confirmName();
          } else this.send(message);
        };
        session.onerror = () => {
          if (token !== this.captureToken) return;
          this.stopListening(true);
          this.setVoiceStatus("I couldn’t hear you. Try again or type your message.");
        };
        session.onend = () => {
          if (token !== this.captureToken) return;
          this.listening = false;
          this.recognizer = null;
          this.setVoiceStatus("You can talk again or type a message.");
        };
        this.recognizer = session;
        this.listening = true;
        this.setVoiceStatus("Starting the microphone…");
        session.start();
      } catch {
        if (token === this.captureToken) {
          this.stopListening(true);
          this.setVoiceStatus("I couldn’t start the microphone. You can type instead.");
        }
      }
    }
    stopListening(abort = false) {
      clearTimeout(this.holdTimer);
      this.holdTimer = null;
      this.holdActive = false;
      const session = this.recognizer;
      if (session && !abort) {
        try { session.stop(); return; }
        catch { /* The recognition session has already ended. */ }
      }
      this.captureToken++;
      this.recognizer = null;
      this.listening = false;
      this.checkingVoice = false;
      if (session) {
        try { session.abort(); }
        catch { /* No audio capture remains active. */ }
      }
      this.setVoiceStatus("");
    }
    onVoiceKey(event) {
      if (!["traits","about"].includes(this.stage) || event.isComposing) return;
      if (event.type === "keyup" && event.key === "Alt" && (this.holdTimer || this.holdActive)) {
        if (this.holdActive) this.stopListening();
        else clearTimeout(this.holdTimer);
        this.holdTimer = null;
        this.holdActive = false;
      } else if (event.type === "keydown" && event.key === "Alt" && !event.repeat && !event.metaKey && !event.ctrlKey && !event.shiftKey) {
        this.holdTimer = setTimeout(() => {
          this.holdActive = true;
          this.listen();
        },250);
      } else if (event.type === "keydown" && !this.holdActive) {
        clearTimeout(this.holdTimer);
        this.holdTimer = null;
      }
    }
    input(target) {
      if (target.id === "talk-input") { this.draft = target.value; return; }
      if (target.id === "user-name") {
        this.profile.user = target.value.trim();
        clearTimeout(this.nameTimer);
        if (this.profile.user) this.nameTimer = setTimeout(() => this.confirmName(),850);
        return;
      }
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
      this.cancelSpeech();
      this.caption = reply(this.profile,"preview");
      this.root.getElementById("style-sample").textContent = this.caption;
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
      if (kind === "back") { this.go(value,value === "about" ? this.meetYou() : ""); return; }
      if (kind === "sound") {
        p.sound = !p.sound;
        if (!p.sound) this.cancelSpeech();
        this.redrawControl(action);
        if (p.sound) this.say(this.caption || (this.stage === "about" ? this.meetYou() : `Hi, I’m ${p.name}.`));
        return;
      }
      if (kind === "begin") { this.go("name","Give me a name that feels right to you."); return; }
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
        this.go("build",`Hi, I’m ${p.name}.`);
        this.stageTimer = setTimeout(() => this.go("about",this.meetYou()), matchMedia("(prefers-reduced-motion: reduce)").matches ? 0 : 1540);
        return;
      }
      if (kind === "skip-build") { this.go("about",this.meetYou()); return; }
      if (kind === "focus") {
        const label = focusKinds[+value];
        p.focus = p.focus.includes(label) ? p.focus.filter(item => item !== label) : [...p.focus,label];
        this.redrawControl(action); return;
      }
      if (kind === "to-traits") { this.go("traits",this.greeting() + " Tell me how you’d like me to sound."); return; }
      if (kind === "preset") {
        p.preset = value; p.traits = [...presets[value]]; this.redrawControl(action); this.say(reply(p,"preview")); return;
      }
      if (kind === "talk") { if (this.listening) this.stopListening(); else this.listen(); return; }
      if (kind === "example") { this.send(value === "brief" ? "Keep it brief" : "Be warmer"); return; }
      if (kind === "finish") { this.finish(); return; }
    }
  }
  customElements.define("magican-meet-agent",MeetAgent);
})();
