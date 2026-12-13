# Host protocol

A session owns one Engine sidecar, a Canvas buffer, and a directory of frame
files. Frames are published atomically in native-endian ARGB32. They carry a
viewport generation and a sequence number. Emacs publishes frames for the
current visible generation and requests the Cocoa window's physical pixel
size and device pixel ratio. Both sides drop obsolete frames.

The pipe carries UTF-8 lines. The host emits `READY 1` and
`FRAME sequence generation width height`. Emacs sends `VISIBLE`, `SIZE`,
`CLICK`, `SCROLL`, `KEY` and `FOCUS`. Control events travel independently of
frame replacement. On EOF the Engine shuts down.

Emacs may send `FRAME-CREDIT 1` before the first viewport request. The
runner then publishes one frame at a time and keeps only the newest pending
frame while Emacs handles it. Emacs sends `FRAME-ACK sequence` after accepting
or dropping a frame. A visibility or viewport change releases the old credit.
Older runners ignore these optional commands.

`SCROLL x y dx dy` uses physical pixels and accepts fractional deltas.
`KEY physical logical character` sends a synthesized down/up pair from an
Emacs command event. `FOCUS 1` and `FOCUS 0` track the selected window.

`RPC ` lines transport a JSON object on the Flutter platform channel
`emacs-flutter/host.v1`. Each object has `v: 1`, a positive integer `id`,
and a `type` of `request`, `result`, `error` or `cancel`. The JSON
limit is 262139 UTF-8 bytes. Requests include `method` and `params`,
results include `value`, and errors include `code` and `message`.
`host/hello` returns the protocol version and Emacs method names.

A bridge accepts functions registered by the application. Calls are
asynchronous between processes. Emacs handlers run on the Elisp thread and
should return promptly. A handler that needs the minibuffer can return
`(emacs-flutter-deferred thunk)` to run outside the process filter.
Cancellation ends the local wait, skips a deferred action before it starts,
and can suppress its outstanding reply. An action already running may
complete a side effect.
The sidecar runs with the user's local permissions.
