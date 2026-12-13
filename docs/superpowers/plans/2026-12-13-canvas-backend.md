# Canvas backend implementation plan

**Goal** Ship an embeddable Canvas host for ordinary Flutter bundles on Apple
Silicon macOS and use the existing Counter to validate it end to end.

**Architecture** Keep the event-driven Engine sidecar and the buffer-local
Canvas mode. Move the runner out of the example and move application-independent
lifecycle and RPC into the Elisp host. Use the Flutter platform messenger for
async Dart requests and keep Control commands in Emacs.

**Technical stack** Emacs 32, C/Core Foundation, the pinned Flutter 3.50.3 Engine,
and Dart. [Roadmap](../../roadmap.md).

## Constraints

Use the official prebuilt Engine. Match a Cocoa window's physical size and
DPR. Bound the frame mailbox and the control line length. Failed or closed
sessions invalidate their callbacks. Optional AppKit View and OS preedit
are separate milestones.

- [ ] Native runner and protocol. Verify an app with a different background,
  two viewport dimensions, suspension and reopening. Build just the C host.
- [ ] Emacs host. Test stale frame rejection, split and resize geometry,
  cleanup, and bidirectional request completion, timeout and cancellation.
- [ ] Dart bridge. Test application registration and a round trip through the
  standalone Engine using the Counter. Verify malformed messages are ignored
  and only registered methods are callable.
- [ ] Package and graphical verification. Stage a relocatable artifact. Run
  ERT, the sidecar integration test, and the latest build in graphical Emacs
  when available.
