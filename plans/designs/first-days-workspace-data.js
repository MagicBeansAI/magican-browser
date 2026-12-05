/* First-day prompts and their existing connection disclosures. */
const MagicanFirstDaysData = (() => {
  "use strict";
  const prompts = {
    reminder: {
      say: "Remind me at 6 to call Mom", who: "Mira", title: "Call Mom at 6:00 pm",
      summary: "Ready to set one reminder for today at 6:00 pm.",
      result: ["Today · 6:00 pm", "Call Mom", "One reminder on this device."],
      yes: "Yes, set reminder", confirm: "Set a reminder for today", receipt: "Reminder set for today at 6:00 pm."
    },
    learn: {
      say: "Teach me how compound interest works", who: "Mira", title: "How compound interest works",
      summary: "A two-minute lesson with a small example.",
      result: ["₹1,000 at 10% a year", "₹1,100 after year one. ₹1,210 after year two.", "The second year earns ₹110 because interest is calculated on the new balance."]
    },
    gift: {
      say: "Find a farewell gift under ₹1,500", who: "Sleuth", title: "Three farewell gifts under ₹1,500",
      summary: "Three ideas for a colleague, with room for a handwritten note.",
      result: ["Gift shortlist", "Jasmine tea tin · ₹890", "Studio mug · ₹1,180 • Pocket notebook set · ₹740"],
      yes: "Yes, keep shortlist", confirm: "Keep the gift shortlist in Drops", receipt: "Shortlist kept in Drops."
    },
    trip: {
      say: "Plan a weekend trip to Pondicherry", who: "Sleuth", title: "A weekend in Pondicherry",
      summary: "A two-day outline you can adapt before choosing travel dates.",
      result: ["Weekend itinerary", "Saturday in White Town and along the promenade", "Sunday at the botanical garden and a long lunch before heading home."],
      yes: "Yes, keep itinerary", confirm: "Keep the itinerary in Drops", receipt: "Itinerary kept in Drops."
    },
    inbox: {
      say: "Check my inbox for anything urgent", who: "Vera", service: "google",
      title: "One email needs you today", summary: "Vera checked the sample inbox and found one time-sensitive message.",
      result: ["School office · Today, 10:04 am", "Pickup moved to 4:30 pm", "Please confirm today’s revised pickup time by 2:00 pm."],
      receipt: "Mailbox checked. No messages sent."
    },
    whatsapp: {
      say: "Tell me when Riya replies on WhatsApp", who: "Vera", service: "whatsapp",
      title: "Watch for Riya’s next reply", summary: "The sample chat with Riya is ready to watch.",
      result: ["Riya · Personal WhatsApp", "Notify me when Riya replies", "Watch this chat until her next reply."],
      yes: "Yes, watch for her reply", confirm: "Start watching the Riya chat", receipt: "Watching Riya’s chat. Stop it in Connections."
    },
    telegram: {
      say: "Message the team on Telegram", who: "Vera", service: "telegram",
      title: "Add a message for the team", summary: "The sample Team chat is selected. Add a message to review before sending.",
      result: ["Team · Personal Telegram", "What would you like to say?", "You’ll review the recipient and message before sending."],
      yes: "Yes, send to Team", confirm: "Send this message to Team", receipt: "Message sent to Team in this preview."
    }
  };
  const services = {
    google: {
      name: "Google Workspace", how: "Continue to Google",
      why: "Vera paused before checking your inbox. Sign in to check it now, or skip this Drop.",
      grant: "The managed Google profile may access Gmail, Drive, Calendar, Docs, Sheets, Tasks and Pub/Sub, plus basic account identity. Review the exact grant on Google. This Drop checks your selected inbox for urgent mail.",
      signIn: "Choose the mailbox you want checked and review the access on Google.",
      revoke: "Disconnect here, then remove Magican in your Google account’s connected apps to revoke its access."
    },
    whatsapp: {
      name: "personal WhatsApp", how: "Show WhatsApp QR",
      why: "Vera needs access to the Riya chat to watch for her reply.",
      grant: "Linking a device to your personal account with wu CLI can give it access to chats and contacts and let it act as you. This Drop asks for a separate yes to watch Riya’s chat.",
      signIn: "In WhatsApp on your phone, open Linked devices, tap Link a device and scan the QR.",
      revoke: "Disconnect here to stop watching, then remove the linked device in WhatsApp on your phone."
    },
    telegram: {
      name: "personal Telegram", how: "Show Telegram QR",
      why: "Vera needs to connect your personal Telegram account before you can choose the team chat.",
      grant: "The personal tgcli session can read chats and act as you. This Drop waits for you to write and approve the message before sending it to the team.",
      signIn: "In Telegram on your phone, open Settings → Devices → Link Desktop Device and scan the QR.",
      revoke: "Disconnect here, then end the session under Settings → Devices in Telegram."
    }
  };
  const portrait = `<svg class="portrait" viewBox="0 0 176 170" aria-hidden="true">
<defs>
<linearGradient id="mira-portrait" x1="28%" y1="0%" x2="68%" y2="100%">
<stop stop-color="#fff2b4" offset="0" />
<stop stop-color="#ffd971" offset=".58" />
<stop stop-color="#f3ad49" offset="1" />
</linearGradient>
</defs>
<ellipse class="shadow" cx="88" cy="156" rx="39" ry="5.5" />
<g class="face">
<path class="limbs" d="M52 103q-12 13-21 9m94-9q16 3 21-10m-82 35-2 21q-3 5-10 5m59-25 2 21q3 4 10 4" />
<path class="body" fill="url(#mira-portrait)" d="M88 12C98 12 103 36 113 48C121 57 143 51 151 60C161 72 139 85 128 98C118 109 137 132 127 142C116 152 99 132 88 132C76 132 59 152 48 142C38 132 56 110 47 99C37 86 16 74 22 63C28 52 53 57 63 48C74 37 78 12 88 12Z" />
<path class="sheen" d="M81 26q-6 16-14 25M34 66q12 4 27 1" />
<g class="cheeks"><ellipse cx="56" cy="101" rx="8" ry="4.6" /><ellipse cx="120" cy="101" rx="8" ry="4.6" /></g>
<path class="bridge" d="M79 77q9-8 18 0" />
<circle class="lens" cx="65" cy="78" r="16" />
<circle class="lens" cx="111" cy="78" r="16" />
<g class="eyes">
<circle cx="65" cy="79" r="7.6" /><circle cx="111" cy="79" r="7.6" />
<g class="glint"><circle cx="62.7" cy="76.6" r="2.9" /><circle cx="108.7" cy="76.6" r="2.9" /><circle cx="67.3" cy="81.1" r="1.2" /><circle cx="113.3" cy="81.1" r="1.2" /></g>
</g>
<path class="smile" d="M79 99q9 12 18 0" />
<g class="mouth"><path d="M79 98q9 4 18 0c0 15-18 15-18 0Z" /><path class="cheeks" d="M84 106q4-4 8 0-4 4-8 0Z" /></g>
</g>
<g class="spark listening"><path d="M149 51q7-8 8-16m-3 20q8-5 12-13" /><circle cx="150" cy="28" r="2" /></g>
<g class="spark thinking"><circle cx="145" cy="40" r="2.3" /><circle cx="153" cy="34" r="2.7" /><circle cx="162" cy="30" r="3" /></g>
</svg>`;
  return { prompts, services, portrait };
})();
