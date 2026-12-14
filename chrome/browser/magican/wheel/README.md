# Wheel strip motion

Native Wheel handoff wipes reserve a one-shot from the same window motion
budget as the tab deck. If the window budget is full, the incoming driver
hue settles immediately. Completion, a hidden or detached view, and Still
release the reservation.

A Wheel row already visible while a run is driving settles from 8 DIP above when its driver first changes to needs-you, even when the number of visible rows is unchanged. A repeated needs-you update does not restart the arrival. Newly shown rows keep the usual row arrival. Full and Calm use the shared handoff duration and settle easing; Still shows the end state immediately. The common motion tests include the existing-row transition predicate. A packaged walk should cover the live driver transition, repeated status updates, interruption, and Full, Calm and Still.

Wheel chips observe the bound tab profile’s saved motion preference. A setting change updates the active handoff, Done draw and needs-you halo immediately; the observer is replaced on tab rebinding and released with the chip. OS preference changes while the saved preference is default still require separate host notification.

For You-to-agent handoffs the outgoing human ring keeps tracking the real pointer while the existing driver hue wipe runs, then its event monitor is released. It is never a stored or synthetic agent target.
During an agent-to-You handoff the last agent arrow and its Magican label wipe away for the handoff interval while the You ring follows the actual pointer. The outgoing point is a noninteractive visual only, and is discarded when the mark or handoff ends.

### Run finished identity

The tab's Run finished draw is keyed to the run's `executionId`, the id the
paper card's completion uses. `Magican.setLaneStatus` already carries it into
`LaneStatus::execution_id`. The host passes it to every tab the lane owns with
`TabInterface::MarkMagicanRunFinished(finished, executionId)`. A live status
names the run the tab shows. A `succeeded` status makes the tab Done only for
that run, or for the first run the tab hears of. The chip reads
`MagicanFinishedExecutionId()` and draws once per id. A finish with no id, a
finish for another or earlier run, and a repeat of a finish never draw. A tab
that arrives Done on restore has no id and paints settled. `executionId` alone
is the identity: a native window is bound to one profile and Workspace, and
each `executionId` belongs to one task. No contract field was added.

A live finish of a new run is pending until the tab's first edge into Done.
That edge is the finish itself, or the last driver clearing when a driver
still owns the chip. The edge spends the finish even when it paints settled
(the tab cannot be seen, or Still). Later edges never draw for that run: a
driver attaching and clearing again, or the same run re-finishing while a
driver owns the chip. A finish seeded when a tab view attaches counts as
settled.

### Peer pointers

An admitted peer pointer and its name reveal on the same Wheel handoff beat,
using the current driver colour without painting a previous driver at the
peer's location. Still shows the final mark immediately. Document, Wheel
revision and peer identity checks remain in force throughout the reveal.

The verified owner control session can read a peer target pin with
`Magican.peerPointer` and `lane`, `executionId`, `targetId` and `peer`.
The browser returns string-valued `navigationId` and `wheelRevision` for
that exact visible, owned target while the run names that peer. A sample
must echo both pins with normalized viewport fractions `x` and `y` in
[0, 1). The browser paints the peer name and colour for 600 ms. A peer change
invalidates the pin while the Wheel stays peer-driven. Painting rechecks
the live primary document, peer and Wheel revision.

Only a producer that has verified the peer and matched its sample to that
exact run and document may use this control seam. It is not a pointer input
route. Wheel input admission, the OS cursor and renderer events are unchanged.
