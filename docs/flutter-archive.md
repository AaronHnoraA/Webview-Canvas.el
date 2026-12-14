# Flutter-Canvas for Emacs

This is the retired Flutter runner's README. The commands and files below describe the previous checkout.

Flutter-Canvas hosts ordinary Flutter widgets inside a GNU Emacs buffer.
Flutter handles layout, rendering and widget state. Emacs manages windows
and commands, with an asynchronous channel between Dart and Elisp.

The current preview targets Apple Silicon macOS, graphical GNU Emacs 32 with
[EGFX 0.2.1](https://github.com/emacs-gfx/egfx), and the pinned Flutter 3.50.3
engine. Flutter rasterizes with Impeller and Metal when a Metal device is
available. EGFX presents the resulting BGRA frames through its native GPU
canvas or the Emacs 32 Native Canvas fallback.

## Try the Counter

Download and unpack the `flutter-canvas-counter-macos-arm64` artifact from a
successful [Counter bundle run](https://github.com/AaronHnoraA/Flutter-Canvas.el/actions/workflows/counter.yml).
Install EGFX and open the unpacked bundle in graphical Emacs.

```sh
emacs -Q -L /path/to/egfx -l /path/to/counter/counter.el -f emacs-flutter-demo
```

To build from source, use the matching [Flutter SDK](https://docs.flutter.dev/install/archive).
The build uses Google's prebuilt Engine and compiles the small host.

```sh
tools/build-counter "$PWD/dist/counter"
emacs -Q -L /path/to/egfx -l "$PWD/dist/counter/counter.el" -f emacs-flutter-demo
```

In the Counter window, click **Increment** or press `SPC`. Resize the window
to see the Flutter viewport adapt. Press `q` to close the session.

## Host another app

Add the `lisp/` directory to `load-path` and require `emacs-flutter`.
Build your Flutter app's debug assets using the same Flutter SDK. Supply the
host executable, the generated assets directory and the framework's ICU file.
For a release bundle, build the host with `EMACS_FLUTTER_AOT`, place the
matching `FlutterMacOS.framework` next to it, and put the Flutter AOT ELF
snapshot at `app_elf_snapshot.so` inside the assets directory.

```elisp
(require 'emacs-flutter)
(setq my-flutter-session
      (emacs-flutter-open
       :runner "/path/to/emacs-flutter-host"
       :assets "/path/to/flutter_assets"
       :icu "/path/to/icudtl.dat"
       :methods '(("demo/echo" . (lambda (_session value) value)))))
```

In Dart, use the [Emacs host library](dart/emacs_host) as a path dependency.
`EmacsHost.call('demo/echo', 'hello')` calls an explicitly registered Elisp
capability. Emacs can call registered Dart methods using
`emacs-flutter-request`.

Use `:display-function` to place the buffer in a host-managed window or child
frame. Use `:exit-function` to offer a fallback if the Engine process exits.
Enable `emacs-flutter-keyboard-mode` in the buffer to pass common
letters, digits and navigation keys to Flutter. `C-c C-k` closes the buffer.

With a current runner, a focused Flutter text field takes text input while
Emacs keeps its global command keys. `C-y` pastes, `M-w` copies the field's
selection, and `C-c C-e` edits the field in an Emacs minibuffer with the
active input method.

The host uses a pair of shared frame slots with current Emacs clients. It
coalesces new Metal frames while waiting for an acknowledgement. Set
`EMACS_FLUTTER_SOFTWARE=1` in the host environment to exercise software
rasterization.

EGFX uses its native GPU backend when available and falls back to its
`emacs-canvas` backend. The fallback requires EGFX's native module built with
Emacs 32 Canvas headers. Check `(egfx-available-p 'emacs-canvas)` in graphical
Emacs. Set `emacs-flutter-egfx-backend` to `emacs-canvas` to test the fallback.
If the installed binary lacks Canvas support, build from a clean EGFX checkout
with the header from the running Emacs. This builds only the EGFX module.

```sh
make -C /path/to/egfx/native PORTABLE=0 \
  EMACS_INCLUDE=/Applications/Emacs.app/Contents/Resources/include
```

In a fresh Emacs process, set `egfx--native-module-file` to the resulting
`/path/to/egfx/native/egfx-core.dylib` before loading EGFX.

Apps can add `emacs-flutter-editor-methods` to their capability table for
clipboard access and `editor/read`. The latter opens an Emacs minibuffer and
returns the committed text using the active Emacs input method. Use
`emacs-flutter-deferred` for host actions that need to prompt the user.

## Development

Start a new app with `tools/new-app my_app`. Build its Dart assets with
`tools/build-assets my_app my_app/assets`. Load the generated Elisp entry
point and call `M-x my-app-open` with a prebuilt host bundle. Building an
app's assets reuses the host and Engine.

Run the host tests with graphical-capable Emacs 32 installed.

```sh
emacs -Q --batch -L /path/to/egfx -L lisp -l tests/emacs-flutter-canvas-tests.el \
  -l tests/emacs-flutter-host-tests.el -f ert-run-tests-batch-and-exit
```

See the [protocol](docs/protocol.md), [benchmarks](docs/benchmarks.md), and
[roadmap](docs/roadmap.md). Flutter text fields currently receive committed
text. The Emacs minibuffer provides input method composition through `C-c C-e`.

## License

GNU General Public License v3.0 or later. See [LICENSE](LICENSE).
