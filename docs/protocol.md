# Host protocol

A session owns one Engine sidecar, a Canvas buffer, and a directory of frame
files. Frames use native-endian ARGB32 by default. They carry a
viewport generation and a sequence number. Emacs publishes frames for the
current visible generation and requests the Cocoa window's physical pixel
size and device pixel ratio. Both sides drop obsolete frames.

The pipe carries UTF-8 lines. The host emits `READY 1` and
`FRAME sequence generation width height`. Emacs sends `VISIBLE`, `SIZE`,
`CLICK`, `POINTER`, `SCROLL`, `KEY`, `KEY-MOD` and `FOCUS`. Control events travel independently of
frame replacement. On EOF the Engine shuts down.

Emacs may send `FRAME-CREDIT 1` before the first viewport request. The
runner then publishes one frame at a time and keeps only the newest pending
frame while Emacs handles it. Emacs sends `FRAME-ACK sequence` after accepting
or dropping a frame. A visibility or viewport change releases the old credit.
Older runners ignore these optional commands.

`FRAME-RELEASE` advertises support for `VISIBLE 0 RELEASE`. This command
suspends presentation and releases the viewport's mapped files and render
buffers while keeping the Engine, Flutter widget state, and RPC channel
alive. To resume, send `VISIBLE 1` followed by `SIZE` with a fresh
generation even when the dimensions are unchanged.

`FRAME-MMAP` advertises a pair of shared raster buffers. After enabling
frame credit and before the first `SIZE`, Emacs may send `FRAME-MMAP 1`.
Each published line then carries a slot suffix, `FRAME sequence generation
width height slot`, with `a` or `b` naming `frame-generation-slot.argb`.
The published slot remains stable until Emacs acknowledges it. The Metal
runner keeps the newest rendered texture while it waits for the ACK and
then transfers that texture to the other slot. The software runner may
write unacknowledged updates to the other slot. Both paths avoid writing
and renaming a fresh file for every frame. Allocation failure falls back
to the atomic file format.

`METAL` indicates GPU rasterization and a BGRA transport. Emacs negotiates
shared slots by default with these runners. `TRANSFER METAL-BLIT` reports
the first completed GPU copy to a mapped slot. A compatible EGFX Metal
backend can copy that slot directly to its sampled texture. Its upload
must finish reading the slot before Emacs sends the ACK.

`CAPABILITIES` advertises optional features. After observing `RGBA8`, a
protocol client can request the Engine's unconverted RGBA bytes using
`PIXEL-FORMAT RGBA8` before the first `SIZE`. The EGFX host requests RGBA
when available and accepts BGRA from older runners.

`POINTER down|move|up|cancel button x y` uses physical pixel coordinates.
Button values are 1 for primary, 2 for secondary, and 4 for middle. Drag
ownership is released on focus loss, visibility changes, or resizing.
`SCROLL x y dx dy` uses physical pixels and accepts fractional deltas.
`KEY physical logical character` sends a synthesized down/up pair from an
Emacs command event. `KEY-MOD mask physical logical` adds Control (1), Shift
(2), Alt (4), or Command (8) for a modified keystroke. `FOCUS 1` and
`FOCUS 0` track the selected window.

`TEXTINPUT ` lines carry Flutter's JSON method codec on `flutter/textinput`.
The active Flutter field receives committed edits and selections indexed in
UTF-16. Emacs releases its field keymap when the client hides or closes.

`RPC ` lines transport a JSON object on the Flutter platform channel
`emacs-flutter/host.v1`. Each object has `v: 1`, a positive integer `id`,
and a `type` of `request`, `result`, `error` or `cancel`. The JSON
limit is 262139 UTF-8 bytes. Requests include `method` and `params`,
results include `value`, and errors include `code` and `message`.
`host/hello` returns the protocol version and Emacs method names.
`host/appearance` subscribes the bridge to the window's typography and
returns `fontFamily`, `fontSize` in logical pixels, a `lineHeight` ratio, and
`textScale`. The optional `fontFamilyFallback` array carries the distinct
font Emacs resolves for a representative Han character. Emacs invokes
`host/appearance-changed` with the same fields when they change. An app
with a paired text editor can pass `:appearance-buffer` to use its scale
and prefer its visible window for resolving the Han font.

A bridge accepts functions registered by the application. Calls are
asynchronous between processes. Emacs handlers run on the Elisp thread and
should return promptly. A handler that needs the minibuffer can return
`(emacs-flutter-deferred thunk)` to run outside the process filter.
Cancellation ends the local wait, skips a deferred action before it starts,
and can suppress its outstanding reply. An action already running may
complete a side effect.
The sidecar runs with the user's local permissions.
