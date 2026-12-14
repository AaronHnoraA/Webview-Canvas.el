# WebView Canvas for Emacs

WebView Canvas mounts a native WebView in a GNU Emacs window. It uses the EGFX native-container provider from [egfx-browser](https://github.com/emacs-gfx/egfx-browser). The Lisp entry is `lisp/webview-canvas.el`. Agent Shell is the first application.

## Build

Install EGFX and the headers for the running Emacs, then run `make`. In the AaronEmacs checkout the Makefile looks for EGFX under `../../elpa`. A standalone checkout can set `EGFX_DIR=/path/to/egfx`. The provider uses WKWebView on macOS, WebKitGTK on Linux and Edge WebView2 on Windows. Run `make test` to build the module and run the native and Lisp tests.

## Use from Emacs Lisp

Load the `lisp` directory and require `webview-canvas`. Pass trusted HTML and an Emacs window to `webview-canvas-open`. The host can reserve rows below the WebView for a native editor. A page can send messages through the installed EGFX bridge. The caller registers the named Elisp handlers and controls their arguments. Elisp invokes the application's `window.webviewCanvas.receive` and receives the JavaScript result asynchronously. Use `webview-canvas-close` to release the WebView.

The native source revision and license are in [vendor/egfx-browser/UPSTREAM.md](vendor/egfx-browser/UPSTREAM.md). The [Flutter archive](docs/flutter-archive.md) records the retired renderer.
