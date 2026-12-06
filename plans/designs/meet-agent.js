/*
  meet-agent.js — "Meet your agent" for onboarding (motion-and-delight v0.2).
  The agent is the living star rig from magic-motion.js. A host page can lend its
  own star: append the star's host element with slot="star" and set element.star
  before connecting, so one character carries through the whole first run.
  Without one, the element makes its own. Static authored markup only: names,
  messages and anything else a person types are set with textContent or .value.
*/
(() => {
  const MM = () => window.MagicMotion;
  const level = () => (MM() ? MM().level() : matchMedia("(prefers-reduced-motion: reduce)").matches ? "still" : "full");
  const mount = (node, markup) => node.replaceChildren(document.createRange().createContextualFragment(markup));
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
  .flow,.art { min-width:0; } .flow,.body { display:grid; gap:12px; }
  .top, .actions, .pills { display:flex; align-items:center; flex-wrap:wrap; gap:7px; } .top { justify-content:space-between; }
  .step { color:var(--ma-violet); font-size:.78rem; letter-spacing:.07em; font-weight:800; text-transform:uppercase; }
  .prog { display:grid; grid-template-columns:repeat(4,minmax(0,1fr)); gap:5px; max-width:240px; }
  .prog i { position:relative; height:5px; border-radius:9px; overflow:hidden; background:color-mix(in srgb,var(--ma-violet) 16%,transparent); }
  .prog i::after { content:""; position:absolute; inset:0; border-radius:inherit; background:var(--ma-violet); transform-origin:left; transform:scaleX(var(--f,0));
    transition:transform var(--dur-slow,560ms) var(--spring-bouncy,cubic-bezier(.34,1.56,.64,1)); }
  .lead { color:var(--ma-dim); font-size:1.05rem; max-width:41ch; margin:0; }
  button { color:var(--on-card); background:var(--ma-card); border:1px solid var(--control-border); border-radius:11px; min-height:40px; padding:7px 12px; font-weight:800;
    transition:transform var(--dur-press,110ms) var(--spring-pop,ease-out), border-color var(--dur-quick,160ms); }
  button:not(:disabled):active { transform:scale(.96); }
  button:not(:disabled):hover,button[aria-pressed="true"] { border-color:var(--ma-violet); }
  .primary { border-color:transparent; background:var(--action,#a92c45); color:var(--on-action,#fff7f5); }
  .quiet { background:transparent; border-color:transparent; color:var(--ma-dim); }
  .small { min-height:36px; font-size:.8rem; }
  .pill { border-radius:100px; min-height:35px; padding:5px 12px; font-size:.85rem; }
  button[aria-pressed="true"]:not(.primary) { background:var(--selected); color:var(--on-selected); border-color:var(--focus); }
  .pill[aria-pressed="true"] { animation:ma-pop var(--dur-base,320ms) var(--spring-pop,ease-out); }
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
  .wave i { display:block; width:3px; height:var(--bar); background:currentColor; border-radius:8px; transform-origin:center; }
  .voice.live .wave i { animation:ma-eq 420ms ease-in-out infinite alternate; }
  .voice.live .wave i:nth-child(2n) { animation-delay:-140ms; } .voice.live .wave i:nth-child(3n) { animation-delay:-260ms; }
  @keyframes ma-eq { from { transform:scaleY(.4); } }
  .art { position:relative; isolation:isolate; overflow:hidden; display:grid; place-items:center; align-content:center; gap:14px; border-radius:25px; border:1px solid var(--ma-line); min-height:416px; padding:24px;
    background:radial-gradient(at 13% 8%,var(--ma-lilac),transparent 65%),radial-gradient(at 87% 88%,var(--ma-pink),transparent 65%),var(--ma-paper); }
  .pointer-glow { position:absolute; z-index:-1; top:0; left:0; width:min(64%,270px); aspect-ratio:1; pointer-events:none;
    background:radial-gradient(circle,var(--ma-lilac),color-mix(in srgb,var(--ma-pink) 65%,transparent) 35%,transparent 70%);
    opacity:0; transition:opacity var(--dur-base,280ms) ease-out,transform var(--dur-quick,160ms) ease-out; }
  .art.is-pointer-lit .pointer-glow { opacity:.78; }
  .frame { display:grid; place-items:center; width:min(100%,270px); aspect-ratio:1; border-radius:50%; background:color-mix(in srgb,var(--ma-card) 40%,transparent); box-shadow:0 0 0 1px color-mix(in srgb,var(--ma-violet) 25%,transparent); position:relative;
    transition:width var(--dur-slow,560ms) var(--spring-gentle,ease-out); }
  ::slotted([slot="star"]) { display:block; position:relative; width:80%; aspect-ratio:260/250; }
  .frame.speaking::after { content:""; position:absolute; inset:5%; border:2px solid color-mix(in srgb,var(--ma-violet) 40%,transparent); border-radius:50%; animation:voice-pulse var(--dur-halo,1600ms) ease-out infinite; pointer-events:none; }
  @keyframes voice-pulse { 0% { transform:scale(.94); opacity:0; } 25% { opacity:.85; } 100% { transform:scale(1.08); opacity:0; } }
  .frame[data-expression="listening"] { box-shadow:0 0 0 2px color-mix(in srgb,var(--ma-violet) 55%,transparent); }
  .nametag { margin:0; min-height:1.3em; font:500 clamp(1.3rem,2.4vw,1.8rem)/1.2 var(--ma-display); color:var(--ma-ink); letter-spacing:-.01em; text-align:center; overflow-wrap:anywhere; }
  .nametag span { display:inline-block; animation:ma-letter var(--dur-base,320ms) var(--spring-pop,ease-out) both; animation-delay:calc(var(--i,0) * 32ms); }
  .nametag span.stay { animation:none; }
  @keyframes ma-letter { from { opacity:0; transform:translateY(10px) scale(.6); } }
  @keyframes ma-pop { 40% { transform:scale(1.07); } }
  .art-extra { width:100%; display:grid; justify-items:center; gap:13px; }
  .body.enter > * { animation:ma-rise var(--dur-slow,560ms) var(--spring-bouncy,ease-out) both; animation-delay:calc(var(--i,0) * var(--stagger,80ms)); }
  @keyframes ma-rise { from { opacity:0; transform:translateY(var(--rise,18px)); } }
  .conversation { width:min(100%,400px); display:grid; gap:8px; }
  .conversation .caption { width:100%; text-align:left; margin:0; }
  .heard { margin:0; color:var(--ma-dim); font-size:.81rem; overflow-wrap:anywhere; }
  .name-row { display:grid; grid-template-columns:minmax(0,1fr) auto; gap:6px; align-items:end; }
  .talk-form { display:grid; grid-template-columns:minmax(0,1fr) auto auto; gap:6px; align-items:center; }
  .talk-form input { min-width:0; width:100%; min-height:40px; padding:8px 9px; border:1px solid var(--control-border); border-radius:9px; background:var(--ma-card); color:var(--on-card); }
  .talk-form input::placeholder { color:var(--muted-card); opacity:1; }
  .voice-status { margin:0; color:var(--ma-dim); font-size:.79rem; }
  .art.conversation-art { align-content:center; gap:13px; }
  .art.conversation-art .frame { width:min(100%,176px); }
  .caption { color:var(--on-card); width:min(100%,340px); min-height:55px; padding:9px 12px; border-radius:11px; background:var(--ma-card); border:1px solid var(--ma-line); text-align:center; font-size:.88rem; overflow-wrap:anywhere; }
  .caption.said { animation:ma-said var(--dur-base,320ms) var(--ease-settle,ease-out); }
  @keyframes ma-said { from { opacity:.3; transform:translateY(5px); } }
  .meters { display:grid; gap:6px; margin:0; }
  .meter { display:grid; grid-template-columns:minmax(0,1fr) 3ch; gap:3px 11px; padding:5px 9px; border:1px solid var(--ma-line); background:var(--ma-card); border-radius:10px; }
  .meter label { font-size:.83rem; } .meter output { text-align:right; font-variant-numeric:tabular-nums; color:var(--ma-violet); font-size:.83rem; }
  .meter input { grid-column:1 / -1; width:100%; margin:2px 0; accent-color:var(--ma-violet); }
  .ends { display:flex; justify-content:space-between; grid-column:1 / -1; color:var(--ma-dim); font-size:.7rem; }
  .announcement { position:absolute;width:1px;height:1px;overflow:hidden;clip-path:inset(50%);white-space:nowrap; }
  :host([data-motion="still"]) *, :host([data-motion="still"]) *::before, :host([data-motion="still"]) *::after { animation-duration:1ms!important; animation-iteration-count:1!important; transition-duration:1ms!important; }
  :host([data-motion="still"]) .pointer-glow, :host([data-motion="calm"]) .pointer-glow { display:none; }
  @media(max-width:680px) { .layout { grid-template-columns:1fr; min-height:auto; gap:15px; } .art { min-height:250px; grid-row:1; } .frame { width:min(100%,190px); } }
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
        const style = document.createElement("style");
        style.textContent = styles;
        const view = document.createElement("div");
        view.id = "view";
        view.className = "layout";
        mount(view, `<div class="flow"><div class="top"><span class="step" id="step"></span><button type="button" data-action="sound" class="quiet small" id="sound"></button></div>
          <div class="prog" aria-hidden="true"><i></i><i></i><i></i><i></i></div><div class="body" id="body"></div></div>
          <div class="art" id="art"><span class="pointer-glow" aria-hidden="true"></span><div class="frame" id="frame"><slot name="star"></slot></div>
          <p class="nametag" id="nametag" aria-hidden="true"></p><div class="art-extra" id="extra"></div></div>`);
        const announcement = document.createElement("div");
        announcement.id = "announcement";
        announcement.className = "announcement";
        announcement.setAttribute("aria-live", "polite");
        this.root.append(style, view, announcement);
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
      // The star: lent by the host page (one character for the whole first run), or our own.
      if (!this.querySelector('[slot="star"]')) {
        const host = document.createElement("div");
        host.slot = "star";
        host.className = "ma-star";
        this.append(host);
      }
      this.starHost = this.querySelector('[slot="star"]');
      if (!this.star && MM()) this.star = new (MM().Star)(this.starHost, {});
      this.dataset.motion = level();
      this.offLevel = MM()?.onLevel?.(value => { this.dataset.motion = value; });
      window.addEventListener("keydown",this.hotkeys);
      window.addEventListener("keyup",this.hotkeys);
      document.addEventListener("visibilitychange",this.cancelOnLeave);
      this.render();
      this.enterStage();
    }
    disconnectedCallback() {
      clearTimeout(this.stageTimer);
      clearTimeout(this.happyTimer);
      clearTimeout(this.thinkTimer);
      clearTimeout(this.finishTimer);
      clearTimeout(this.flapStop);
      clearTimeout(this.agentNameTimer);
      clearInterval(this.flapTimer);
      this.flapTimer = 0;
      this.happy = false;
      this.offLevel?.();
      window.removeEventListener("keydown",this.hotkeys);
      window.removeEventListener("keyup",this.hotkeys);
      document.removeEventListener("visibilitychange",this.cancelOnLeave);
      clearTimeout(this.nameTimer);
      this.stopListening(true);
      if (this.stage === "build") this.stage = "about";
      this.cancelSpeech();
    }
    // A transient reaction that returns the star to rest when it ends.
    react(state) {
      const star = this.star;
      if (!star) return;
      star.play(state).then(() => {
        if (star.state !== state || !this.isConnected) return;
        star.play("idle").then(() => this.traitFace());
      });
    }
    say(text) {
      this.caption = text;
      const caption = this.root.querySelector(".caption");
      if (caption) {
        caption.textContent = text;
        caption.classList.remove("said");
        void caption.offsetWidth;
        caption.classList.add("said");
      }
      const synth = window.speechSynthesis;
      this.cancelSpeech();
      if (!this.profile.sound || this.listening) return;
      this.mouthFor(text);
      if (!synth) return;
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
    // Mouth movement. Real speech drives it while it plays; otherwise the star mouths
    // the caption briefly so a muted or voiceless device still sees who is talking.
    flap(on) {
      clearInterval(this.flapTimer);
      this.flapTimer = 0;
      const pressed = this.root.querySelector(".voice[aria-pressed=\"true\"]");
      pressed?.classList.toggle("live", on);
      const star = this.star;
      if (!star) return;
      if (!on) {
        if (this.stage === "traits") this.traitFace();
        else star.setExpr({mouth:"smile"});
        return;
      }
      if (level() === "still") { star.setExpr({mouth:"o"}); return; }
      let beat = 0;
      this.flapTimer = setInterval(() => star.setExpr({mouth: ++beat % 2 ? "o" : "smile"}), 170);
    }
    mouthFor(text) {
      if (this.talking) return;
      this.flap(true);
      clearTimeout(this.flapStop);
      this.flapStop = setTimeout(() => { if (!this.talking) this.flap(false); }, Math.min(2200, 300 + text.length * 34));
    }
    go(stage, caption = "") {
      clearTimeout(this.stageTimer);
      clearTimeout(this.nameTimer);
      this.stopListening(true);
      this.cancelSpeech();
      this.stage = stage;
      this.caption = caption;
      this.render(true);
      this.enterStage();
      if (caption) this.say(caption);
    }
    // Each stage arrives as a staggered assemble, and the star greets it.
    enterStage() {
      const body = this.root.getElementById("body");
      [...body.children].forEach((child, index) => child.style.setProperty("--i", index));
      body.classList.remove("enter");
      void body.offsetWidth;
      body.classList.add("enter");
      if (!this.star) return;
      if (this.stage === "intro") this.react("wave");
      else if (this.stage === "name") this.react("notice");
      else if (this.stage === "voice") this.react("present");
      else if (this.stage === "build") this.assemble();
      else if (this.stage === "about") this.react("notice");
      else if (this.stage === "traits") this.star.play("idle").then(() => this.traitFace());
    }
    // "Taking shape": the star gathers itself from particles, then presents.
    assemble() {
      const M = MM(), host = this.starHost, star = this.star;
      if (!M || !star) return;
      if (level() === "still") { star.setExpr({eyes:"happy", mouth:"grin"}); return; }
      host.animate([{transform:"scale(.2) rotate(-24deg)", opacity:0}, {transform:"none", opacity:1}],
        {duration:780, easing:M.css("--spring-jelly") || "ease-out", fill:"backwards"});
      if (level() === "full") {
        const {width, height} = host.getBoundingClientRect(), cx = width / 2, cy = height / 2;
        [[-width*.7, -height*.4], [width*1.6, -height*.3], [-width*.6, height*1.3], [width*1.7, height*1.2], [cx, -height*.9]]
          .forEach(([x, y], index) => setTimeout(() => M.trail(host, x, y, cx, cy, 14), index * 90));
        setTimeout(() => M.burst(host, cx, cy, "ring", width * 1.5), 640);
      }
      setTimeout(() => { if (this.stage === "build") star.play("present"); }, 560);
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
      const frame = this.root.getElementById("frame");
      if (!frame) return;
      const expression = this.expression();
      frame.dataset.expression = expression;
      frame.classList.toggle("speaking",Boolean(this.talking));
      if (expression === this.lastExpression) return;
      const previous = this.lastExpression;
      this.lastExpression = expression;
      const star = this.star;
      if (!star) return;
      if (expression === "speaking") this.flap(true);
      else if (previous === "speaking") this.flap(false);
      if (expression === "listening") star.setExpr({eyes:"wide", brows:"up", mouth:"smile"});
      if (expression === "thinking") star.play("think");
      if (expression === "rest" && (previous === "listening" || previous === "thinking")) star.play("idle").then(() => this.traitFace());
    }
    // In the personality step the face follows the sliders, live.
    traitFace() {
      const star = this.star;
      if (!star || this.stage !== "traits") return;
      const [warmth, humour, sarcasm, bluntness] = this.profile.traits;
      star.setExpr({
        blush: warmth > 65,
        mouth: sarcasm > 60 ? "flat" : humour > 62 ? "grin" : "smile",
        eyes: sarcasm > 60 ? "squint" : bluntness > 60 ? "open" : "happy",
        brows: bluntness > 60 ? "focus" : "none"
      });
    }
    celebrate() {
      this.happy = true;
      this.react("delight");
      clearTimeout(this.happyTimer);
      this.happyTimer = setTimeout(() => { this.happy = false; }, 1150);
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
      const detail = structuredClone(this.profile);
      const done = () => this.dispatchEvent(new CustomEvent("agent-ready",{bubbles:true, detail}));
      if (applyDefaults || !this.star || level() === "still") { done(); return; }
      this.star.play("delight");
      clearTimeout(this.finishTimer);
      this.finishTimer = setTimeout(done, 720);
    }
    controls(main, label, previous) {
      return `<div class="actions">${button(main,label,"primary")}${previous ? button(`back:${previous}`,"Back","quiet") : ""}</div>`;
    }
    defaultCaption() {
      const p = this.profile;
      return {
        intro:"“Hi. I’m here to help with whatever you need done.”",
        name:"“Give me a name that feels right to you.”", voice:"“Tap a voice and listen to a preview.”",
        build:`“Hi, I’m ${p.name}.”`, about:"“Tell me what to call you, if you like.”",
        traits:`“${reply(p,"preview")}”`
      }[this.stage];
    }
    render(focus = false) {
      const p = this.profile;
      const root = this.root;
      const title = {
        intro:"Meet your agent", name:"Make it yours", voice:"Find a voice", build:"Hello there.",
        about:"A little about you", traits:"Find your style"
      }[this.stage];
      const progress = {name:0,voice:1,build:1,about:2,traits:3}[this.stage];
      let body;
      if (this.stage === "intro") {
        body = `<p class="lead">Give your assistant a name, a voice and a way of talking that suits you.</p>
          <div class="actions">${button("begin","Personalize","primary")}${button("defaults","Use defaults","quiet")}</div>`;
      } else if (this.stage === "name") {
        body = `<p class="lead">Pick a name or type your own.</p>
          <div class="pills" role="group" aria-label="Suggested names">${names.map((name,index) => button(`name:${index}`,name,"pill",p.name===name)).join("")}</div>
          <label class="field">Agent name <input id="agent-name" maxlength="24" autocomplete="off"></label>
          <div class="phrase"><b id="phrase"></b><small>You can turn this on in Settings if this device supports it.</small></div>
          <div class="actions">${button("hear-name","Hear the name","small")}${button("surprise","Surprise me","small")}</div>
          ${this.controls("to-voice","Continue","intro")}`;
      } else if (this.stage === "voice") {
        body = `<p class="lead">Tap a card to hear <span data-t="name"></span> in that voice.</p>
          <div class="voices" role="group" aria-label="Agent voices">${voices.map((voice,index) => button(`voice:${index}`,`<span class="wave" aria-hidden="true">${voice.wave.map(bar => `<i style="--bar:${bar}px"></i>`).join("")}</span><b>${voice.name}</b><small>${voice.tone}</small>`,"voice",p.voice===index)).join("")}</div>
          <p class="note">The preview uses voices available on this device.</p>${this.controls("build","Continue","name")}`;
      } else if (this.stage === "build") {
        body = `<p class="lead"><span data-t="name"></span> is taking shape.</p><div class="actions">${button("skip-build","Skip animation","quiet")}</div>`;
      } else if (this.stage === "about") {
        body = `<p class="lead">Add a nickname and pick anything you’d like help with. Both are optional.</p>
          <div class="name-row"><label class="field">What should I call you? <input id="user-name" maxlength="30" autocomplete="off"></label>
          ${button("talk",this.listening ? "Stop" : "Talk","small")}
          </div><p class="voice-status" id="voice-status" role="status"></p>
          <div class="pills" role="group" aria-label="Areas of focus">${focusKinds.map((kind,index) => button(`focus:${index}`,kind,"pill",p.focus.includes(kind))).join("")}</div>
          ${this.controls("to-traits","Continue","voice")}`;
      } else if (this.stage === "traits") {
        body = `<p class="lead">Pick a style, then change anything you like.</p>
          <div class="pills" role="group" aria-label="Personality styles">${Object.keys(presets).map(preset => button(`preset:${preset}`,preset,"pill",p.preset===preset)).join("")}</div>
          <div class="meters">${traits.map(([label,low,high],index) => `<div class="meter"><label for="trait-${index}">${label}</label><output id="value-${index}" for="trait-${index}">${p.traits[index]}</output><input type="range" id="trait-${index}" data-trait="${index}" min="0" max="100" value="${p.traits[index]}"><span class="ends"><span>${low}</span><span>${high}</span></span></div>`).join("")}</div>
          <p class="note">Try asking me to be less sarcastic or to keep it brief.</p>
          ${this.controls("finish","Continue","about")}`;
      }
      root.getElementById("step").textContent = progress === undefined ? "Your assistant" : `${stages[progress]} · ${progress+1} of ${stages.length}`;
      const sound = root.getElementById("sound");
      sound.textContent = p.sound ? "Mute voice" : "Unmute voice";
      sound.setAttribute("aria-pressed", String(!p.sound));
      root.querySelectorAll(".prog i").forEach((bar, index) =>
        bar.style.setProperty("--f", progress === undefined ? 0 : index < progress ? 1 : index === progress ? .5 : 0));
      mount(root.getElementById("body"), `<h2 tabindex="-1">${title}</h2>${body}${this.stage!=="intro" ? button("defaults","Skip personalization","quiet small") : ""}`);
      const conversation = this.stage === "traits";
      root.getElementById("art").classList.toggle("conversation-art", conversation);
      mount(root.getElementById("extra"), conversation ? this.conversation() : '<p class="caption" aria-live="polite"></p>');
      this.bind();
      this.setNameTag();
      this.lastExpression = undefined;
      this.syncFace();
      if (focus) root.querySelector("h2").focus({preventScroll:true});
    }
    // Everything a person typed goes in as text, never as markup.
    bind() {
      const root = this.root, p = this.profile;
      root.querySelectorAll('[data-t="name"]').forEach(node => { node.textContent = p.name; });
      const value = (id, text) => { const field = root.getElementById(id); if (field) field.value = text; };
      value("agent-name", p.name);
      value("user-name", p.user);
      value("talk-input", this.draft);
      const phrase = root.getElementById("phrase");
      if (phrase) phrase.textContent = `“Hey ${p.name}”`;
      const status = root.getElementById("voice-status");
      if (status) status.textContent = this.voiceStatus || (this.stage === "about" ? "Try saying “Call me Sam.”" : "Hold Option to talk, or type a message. This is a preview.");
      const heard = root.getElementById("heard-text");
      if (heard) heard.textContent = this.heard;
      const caption = root.querySelector(".caption");
      if (caption) caption.textContent = this.caption || this.defaultCaption();
    }
    // The name assembles letter by letter under the star; only new letters pop.
    setNameTag() {
      const tag = this.root.getElementById("nametag");
      const show = ["name","voice","build"].includes(this.stage);
      tag.hidden = !show;
      if (!show) return;
      const name = this.profile.name, before = tag.dataset.name || "";
      if (name === before) return;
      let keep = 0;
      while (keep < name.length && name[keep] === before[keep]) keep++;
      tag.dataset.name = name;
      tag.replaceChildren(...[...name].map((letter, index) => {
        const span = document.createElement("span");
        span.textContent = letter === " " ? " " : letter;
        if (index < keep) span.className = "stay";
        else span.style.setProperty("--i", index - keep);
        return span;
      }));
    }
    conversation() {
      return `<section class="conversation" aria-label="Try a conversation">
        <h3>Talk to <span data-t="name"></span></h3>
        ${this.heard ? '<p class="heard"><b>You</b> · <span id="heard-text"></span></p>' : ""}
        <p class="caption" id="style-sample" aria-live="polite"></p>
        <form class="talk-form" id="talk-form"><input id="talk-input" aria-label="Message to your agent" maxlength="200" autocomplete="off" placeholder="Say or type something…">
          ${button("talk",this.listening ? "Stop" : "Talk","small")}
          <button class="primary small" type="submit">Send</button>
        </form>
        <div class="pills" aria-label="Things to try">${button("example:brief","Keep it brief","pill")}${button("example:warm","Be warmer","pill")}</div>
        <p class="voice-status" id="voice-status" role="status"></p>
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
      const answer = adjustment ? `${adjustment.acknowledgment} ${reply(this.profile,"preview")}` : reply(this.profile,"conversation");
      // Acknowledge at once, think briefly, then answer.
      clearTimeout(this.thinkTimer);
      if (!this.star || level() === "still") { this.traitFace(); this.say(answer); return; }
      this.star.squash(.14);
      this.star.play("think");
      this.thinkTimer = setTimeout(() => {
        this.star.play("idle").then(() => this.traitFace());
        this.say(answer);
      }, 560);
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
        this.react("shrug");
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
      if (target.id === "talk-input") { this.draft = target.value; this.star?.squash(.08); return; }
      if (target.id === "user-name") {
        this.profile.user = target.value.trim();
        this.star?.squash(.1);
        if (this.profile.user && !this.userTyping) { this.userTyping = true; this.react("notice"); }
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
        this.setNameTag();
        this.star?.squash(.12);
        clearTimeout(this.agentNameTimer);
        this.agentNameTimer = setTimeout(() => this.react("notice"), 600);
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
      this.traitFace();
      this.star?.squash(.05);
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
        if (kind === "surprise") {
          this.react("delight");
          const M = MM(), host = this.starHost;
          if (M && host) { const {width, height} = host.getBoundingClientRect(); M.burst(host, width / 2, height / 2, "burst", width * 1.6); }
        } else this.react("present");
        return;
      }
      if (kind === "hear-name") { this.say(reactions[p.name] || `${p.name}. I’ll answer to that.`); return; }
      if (kind === "to-voice") { this.go("voice"); return; }
      if (kind === "voice") { p.voice = +value; this.redrawControl(action); this.react("notice"); this.say(`Hi, I’m ${p.name}. This is ${voices[p.voice].name}.`); return; }
      if (kind === "build") {
        this.go("build",`Hi, I’m ${p.name}.`);
        this.stageTimer = setTimeout(() => this.go("about",this.meetYou()), level() === "still" ? 0 : 1640);
        return;
      }
      if (kind === "skip-build") { this.go("about",this.meetYou()); return; }
      if (kind === "focus") {
        const label = focusKinds[+value];
        p.focus = p.focus.includes(label) ? p.focus.filter(item => item !== label) : [...p.focus,label];
        this.redrawControl(action);
        if (p.focus.includes(label)) this.react("notice");
        return;
      }
      if (kind === "to-traits") { this.go("traits",this.greeting() + " Tell me how you’d like me to sound."); return; }
      if (kind === "preset") {
        p.preset = value; p.traits = [...presets[value]]; this.redrawControl(action); this.react("notice"); this.say(reply(p,"preview")); return;
      }
      if (kind === "talk") { if (this.listening) this.stopListening(); else this.listen(); return; }
      if (kind === "example") { this.send(value === "brief" ? "Keep it brief" : "Be warmer"); return; }
      if (kind === "finish") { this.finish(); return; }
    }
  }
  customElements.define("magican-meet-agent",MeetAgent);
})();
