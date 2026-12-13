# Flutter Canvas for Emacs

Flutter Canvas hosts ordinary Flutter widgets inside a GNU Emacs buffer.
Flutter handles layout, rendering and widget state. Emacs manages windows
and commands, with an asynchronous channel between Dart and Elisp.

The current preview targets Apple Silicon macOS, graphical Emacs 32 with
Native Canvas, and the pinned Flutter 3.50.3 debug Embedder.

## Try the Counter

Build the Counter bundle with the matching [Flutter SDK](https://docs.flutter.dev/install/archive).
The build uses Google's prebuilt Engine and compiles the small host.

```sh
tools/build-counter "$PWD/dist/counter"
emacs -Q -l "$PWD/dist/counter/counter.el" -f emacs-flutter-demo
```

In the Counter window, click **Increment** or press `SPC`. Resize the window
to see the Flutter viewport adapt. Press `q` to close the session.

## Host another app

Add the `lisp/` directory to `load-path` and require `emacs-flutter`.
Build your Flutter app's debug assets using the same Flutter SDK. Supply the
host executable, the generated assets directory and the framework's ICU file.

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

## Development

Run the host tests with graphical-capable Emacs 32 installed.

```sh
emacs -Q --batch -L lisp -l tests/emacs-flutter-canvas-tests.el \
  -l tests/emacs-flutter-host-tests.el -f ert-run-tests-batch-and-exit
```

See the [protocol](docs/protocol.md) and [roadmap](docs/roadmap.md). System IME
preedit, arbitrary Flutter plugins, and the native AppKit backend are future
work.

## License

GNU General Public License v3.0 or later. See [LICENSE](LICENSE).
