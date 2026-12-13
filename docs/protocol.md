# Host protocol

A session owns one Engine sidecar, a Canvas buffer, and a directory of frame
files. Frames are published atomically in native-endian ARGB32. They carry a
viewport generation and a sequence number. Emacs publishes frames for the
current visible generation and requests the Cocoa window's physical pixel
size and device pixel ratio. Both sides drop obsolete frames.

The pipe carries UTF-8 lines. The host emits `READY 1` and
`FRAME sequence generation width height`. Emacs sends `VISIBLE`, `SIZE`,
`CLICK`, `SCROLL` and `KEY`. Control events travel independently of
frame replacement. On EOF the Engine shuts down.

`RPC ` lines transport a JSON object on the Flutter platform channel
`emacs-flutter/host.v1`. Each object has `v: 1`, a positive integer `id`,
and a `type` of `request`, `result`, `error` or `cancel`. The JSON
limit is 262139 UTF-8 bytes. Requests include `method` and `params`,
results include `value`, and errors include `code` and `message`.
`host/hello` returns the protocol version and Emacs method names.

A bridge accepts functions registered by the application. Calls are
asynchronous between processes. Emacs handlers run on the Elisp thread and
should return promptly. Cancellation ends the local wait and can suppress
an outstanding reply. A handler may already have completed a side effect.
The sidecar runs with the user's local permissions.
