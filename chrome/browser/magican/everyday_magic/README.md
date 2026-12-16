# Everyday Magic real-tab signals

The browser reports three moments from a regular tab: a selection (`select`),
a linger (`dwell`), and a finished article (`article_done`). It sends them
through the authenticated browser ingress. The engine decides the gate.

Dwell and article_done send the sanitized URL and the title. They send no
excerpt. The engine gates those two kinds on the URL and the title alone.
A selection still sends the selected text.

Contract, as published for this slice:

- `GET /api/magician/v2/magic/settings`
- `POST /api/magician/v2/magic/browser/moments`
- `POST /api/magician/v2/magic/browser/revoke`

The engine sets `source` to `browser` on the ingress route. Selections may
carry the existing optional `loudness` field with a choice made in the
Ear for the current verified session. The setting defaults to Graded.
Sensitive selections wait for the owner to answer in the signed-in chip or
Ear. Native capture has no consent write path.

An identical pending selection notification within the same gesture leaves
the settle timer alone. The automatic 60-second repeat filter compares the
entire normalized upload, capped at 1,500 scalars. Fresh gestures still open
local controls. On the host, a newer accepted selection in the same session
and tab stops unfinished automatic Graded or Bold suggestions before their
next stage. Published offers, Quiet delivery and existing consent prompts
survive replacement. Document revocation still applies.

## Who may run

Detectors run only after a positive settings read bound to the live session
authority and the admitted loopback origin: HTTP 200, `enabled: true`, and
`set_by` of `default` or `owner`. Unknown, unreadable, a failed read, a read
still in flight, auth loss, or a scope change means off. Starting a settings
read turns capture off at once, drops the unsent queue, and discards a
settings response already in flight. A same-scope re-read does not stay on
while the new body is in flight. A failed refresh stays off.

A positive result is bound to `StartupSession::SessionAuthority` (the live
grant, `v1:<process nonce>:<epoch>`) and to that loopback origin. A restored
scope record with no current grant is not verified. Replacing the bearer,
including a rotation that keeps the same labels, stays off until the new
settings body succeeds.

The scoped `/magic/stream` connection disarms capture on an off
`em_state`. It projects selection results only for the moment IDs the
browser uploaded in the current scope and document generation. A moment
response of 409 `em_disabled` takes the off path and reads settings again. A 401, or
a 403 of `scope_mismatch` or `not_admitted`, closes admission and reads
settings again. A 403 `denied_origin` drops that moment only.

The browser calls only a selected engine whose host is the literal loopback
address `127.0.0.1` or `::1`, with the existing engine-session bearer. A
hostname of `localhost`, a missing bearer, or an empty scope stays off.
Remote, dev-preview, and container engines are not called. Issuing that
session is unchanged.

The browser's effective Everyday Magic preference gates capture. Turning it
off disarms the detectors, discards queued uploads and revokes in-flight work.
The command-line override follows the same precedence as the browser host.

The browser side is macOS and Linux. The renderer agent is built on every
desktop so the mojom exists there, and nothing on Windows or ChromeOS arms it.

## Selection shimmer

The browser-owned selection shimmer follows the shared Full, Calm and Still
motion resolver. Full sweeps across each selected line; Calm fades in place;
Still draws no shimmer. Ask/Save stays immediate, and the shimmer retains the
approved roughly one-second delay after selection while the result surface
remains gated on its existing admission and result state.

## What is never sent

The denylist runs before a detector is installed and again before a send.
Incognito, guest, the automation profile, No AI, prerender, a subframe, an
error document, DevTools, an opaque origin, and anything that is not `http`
or `https` are out. That covers `file:`, `chrome:`, `chrome-untrusted:`, and
`magican:`. Private and internal hosts are out, including loopback,
link-local, unique-local, carrier-grade NAT, `localhost`, and names ending
in `.local`, `.localhost`, or `.internal`, and any DNS name with no dot.
An IP literal is judged after unmapping an IPv4-mapped IPv6 address. The
committed socket must be a public address before the page can arm. A commit
with an empty socket does not arm, including some back-forward cache
restores. A same-document navigation keeps the socket flag from the commit.
Hiding a tab pauses. It does not revoke. Leaving the activated pane or the
active window drops unsent bodies and does not revoke.

Select, linger, and article-done are authorized only by browser-sourced
input observed on the primary document's widget within the last 60 seconds.
The input types are mouse down, matching mouse up, raw key down, touch
start, gesture scroll begin, and mouse wheel. Gesture scroll begin, mouse
wheel and scroll keys can open the scroll credit article-done requires.
A keyboard-only visit does not finish an article. The renderer reports
geometry and, when asked, whether the selection is private. It does not
collect page text for a dwell or an article-done, and it does not
authorize a moment. A selection must sit still for about 450ms, the focused
element must not be a typing control, and the renderer must answer that the
selection is not private. A primary-widget drag starts its 1.5-second
selection credit at mouse-up, after a matching left-button press. Frames on
other widgets do not make the primary widget ambiguous. The renderer can still answer private=false. That
is a known limit. DevTools input that the browser forwards as a
browser-sourced event can still look like a user. `SimulateUserInteraction`
does not. A same-process subframe that shares the primary widget does not
count while that subframe is focused.

The queued body is pinned to the browser-owned document key (child id and
frame routing id) and generation. That key is not part of the JSON. Upload
and retry run the page exclusions again, so a denylist change drops a queued
body before it is sent.

The seed list lives in `em_denylist.cc` (`kSeed`): webmail and messaging,
banking and payment, health, identity and login, password vaults, and
private workspaces. It changes only by a reviewed edit of that list. It is
not fetched. Broad hosts such as `google.com` are not seeded; the specific
mail, account, and docs hosts are.

Two more lists are profile prefs, matched the same way, on a domain
boundary: `magican.everyday_magic.denied_hosts` and
`magican.everyday_magic.denied_hosts_admin`. An entry with a scheme, slash,
space, port, or no dot is ignored. The admin pref is an ordinary list pref.
A policy can set that pref name later.

A selection's text and the bearer stay in memory until the moment is sent
or dropped. Dwell and article_done do not copy page text. Dropped moments
are wiped. Nothing here is queued for a later delivery, and logs do not
carry page text or the page URL.

## Revoke

A committed navigation, a closed tab, a discard, an exclusion, EM off, or a
scope change revokes. The body is either one tab generation or `{all: true}`.
At most eight revokes are in flight. When that cap is full the oldest is
dropped so off and scope-change can still be sent. A failed revoke is not
retried.

The own-tab audio disclosure's Start listening and Cancel controls apply to
the disclosure the browser presented for the exact tab and navigation.
Replacing or clearing that disclosure retires both older controls. A callback
from the retired presentation cannot start audio or dismiss a newer prompt.
