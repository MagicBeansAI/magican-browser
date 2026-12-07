# Everyday Magic real-tab signals

The browser reports three moments from a regular tab: a selection (`select`),
a linger (`dwell`), and a finished article (`article_done`). It sends them
through the authenticated browser ingress. The engine decides the gate.

Contract, as published for this slice:

- `GET /api/magician/v2/magic/settings`
- `POST /api/magician/v2/magic/browser/moments`
- `POST /api/magician/v2/magic/browser/revoke`

The in-app route `POST /magic/moments` is not this path. The body does not
carry `source`, `offer_id`, or `loudness`. The engine sets `source` to
`browser` itself. This module never PUTs the setting and has no consent
method. Sensitive selections wait for the owner in the signed-in host. The
browser never answers `POST /magic/moments/{id}/consent`, and it never
auto-answers.

## Who may run

Detectors run only after a positive settings read for the current verified
scope: HTTP 200, `enabled: true`, and `set_by` of `default` or `owner`.
Unknown, unreadable, a failed read, a read still in flight with no earlier
success, or a scope change means off. Turning it off stops the detectors at
once and drops the unsent queue. A re-read of the same scope keeps the last
positive answer until the new body arrives. A failed refresh turns capture
off.

The browser calls only a selected engine whose host is the literal loopback
address `127.0.0.1` or `::1`, with the existing engine-session bearer. A
hostname of `localhost`, a missing bearer, or an empty scope stays off.
Remote, dev-preview, and container engines are not called. Issuing that
session is unchanged.

The browser side is macOS and Linux. The renderer agent is built on every
desktop so the mojom exists there, and nothing on Windows or ChromeOS arms it.

## What is never sent

The denylist runs before a detector is installed and again before a send.
Incognito, guest, the automation profile, No AI, prerender, a subframe, an
error document, DevTools, an opaque origin, and anything that is not `http`
or `https` are out. That covers `file:`, `chrome:`, `chrome-untrusted:`, and
`magican:`. Private and internal hosts are out, including loopback,
link-local, unique-local, carrier-grade NAT, `localhost`, and names ending
in `.local`, `.localhost`, or `.internal`. Hiding a tab pauses. It does not
revoke.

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

Page text and the bearer stay in memory. Dropped moments are wiped. Nothing
here is queued for a later delivery, and logs do not carry page text or the
page URL.

## Revoke

A committed navigation, a closed tab, a discard, an exclusion, EM off, or a
scope change revokes. The body is either one tab generation or `{all: true}`.
At most eight revokes are in flight. When that cap is full the oldest is
dropped so off and scope-change can still be sent. A failed revoke is not
retried.
