# Magican frame motion

When a visible horizontal tab strip moves from Lite to Work or Power, the strip enters from above on the shared gentle motion stops. Lite retains the tabs. Calm uses the shorter 8 DIP settle; Still is immediate and cancels an active arrival. A rapid return to Lite also settles immediately. A strip whose layer is already owned elsewhere is left alone. Verify hit testing, rapid mode changes and Full/Calm/Still in a packaged window.

## Ambient state

The browser tells each admitted Magican document whether it may run the window's one ambient layer (`MagicanThemeObserver.OnAmbientStateChanged`; the renderer writes `data-magican-ambient`). `AmbientStateFor()` in `magican_theme_document.h` is the rule: only the active tab of an attached tab owns the slot, so a background or detached tab and contents outside a tab, such as Composer, get `inactive` and keep the layer hidden. The owner gets `running` while Chromium reports its contents `VISIBLE` and `paused` when the window is hidden or minimised (`HIDDEN`), covered by other windows (`OCCLUDED`) or Battery Saver is on. Activation, detach, insert, visibility, Battery Saver and primary page changes recompute it; an unchanged state is not resent. Battery Saver and Reduce Motion do not change the Full, Calm or Still level: macOS Reduce Motion starts an unsaved level in Still and a saved choice wins (`magican_motion.h` `ResolveLevel`), and the document keeps the layer still outside Full. The document's own rules decide which surfaces mount a layer; Trust and Operator pages mount none. Desktop helper panels set the same attribute from AppKit occlusion (`../helpers/README.md`). `magican_theme_document_unittest.cc` covers the rule; the packaged walk (cover, minimise, Cmd+H, Battery Saver, split) is still to do.

## Window reservations

A packaged document in a normal browser window can request a window motion
slot before it starts an effect. The window-motion probe advertises
`reservation_version: 1`. Acquire with `flourish=<id>`, `ambient=<id>`, or
`moment=<id>`; release with `release=<id>`. All mutations take the exact
`document` from the probe. IDs are positive decimal request identifiers
owned by that document. Reservations are additive to native starts and
legacy reported moments, and a document's repeat request returns the
existing admission for that slot. Release is idempotent. Inactive, hidden,
and retired documents no longer occupy a reservation.
