# Wheel strip motion

A Wheel row already visible while a run is driving settles from 8 DIP above when its driver first changes to needs-you, even when the number of visible rows is unchanged. A repeated needs-you update does not restart the arrival. Newly shown rows keep the usual row arrival. Full and Calm use the shared handoff duration and settle easing; Still shows the end state immediately. The common motion tests include the existing-row transition predicate. A packaged walk should cover the live driver transition, repeated status updates, interruption, and Full, Calm and Still.

Wheel chips observe the bound tab profile’s saved motion preference. A setting change updates the active handoff, Done draw and needs-you halo immediately; the observer is replaced on tab rebinding and released with the chip. OS preference changes while the saved preference is default still require separate host notification.

### Peer pointers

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
