# WebView Canvas for Emacs

WebView Canvas mounts a native WebView in a GNU Emacs window. It uses the EGFX native-container provider from [egfx-browser](https://github.com/emacs-gfx/egfx-browser). The Lisp entry is `lisp/webview-canvas.el`. Agent Shell is the first application.

## Build

Install EGFX and the headers for the running Emacs, then run `make`. In the AaronEmacs checkout the Makefile looks for EGFX under `../../elpa`. A standalone checkout can set `EGFX_DIR=/path/to/egfx`. The provider uses WKWebView on macOS, WebKitGTK on Linux and Edge WebView2 on Windows. Run `make test` to build the module and run the native and Lisp tests.

## Use from Emacs Lisp

Load the `lisp` directory and require `webview-canvas`. Pass trusted HTML and an Emacs window to `webview-canvas-open`. The host can reserve rows below the WebView for a native editor. A page can send messages through the installed EGFX bridge. The caller registers the named Elisp handlers and controls their arguments. Elisp invokes the application's `window.webviewCanvas.receive` and receives the JavaScript result asynchronously. Use `webview-canvas-close` to release the WebView.

For URL-based applications, require `ewv`. A URL-only view uses temporary website storage and opens through `display-buffer`. Grant a bridge to an exact origin when the page needs Emacs commands.

```elisp
(require 'ewv)
(let ((view (ewv-open :name "*Local App*"
                      :url "http://127.0.0.1:8080/"
                      :bridge-origin "http://127.0.0.1:8080")))
  (ewv-register-method view "app.echo"
                       (lambda (_view params reply) (funcall reply params))))
```

The page exposes `window.emacs` when it receives `ewv-ready`. It can then call `emacs.call("app.echo", value)`. Use `ewv-request` for calls in the other direction, `ewv-notify` and `ewv-subscribe` for events, and `ewv-close` or `C-x k` to close the application.

The bridge publishes the visible Emacs frame's colors and typography as CSS properties such as `--emacs-background`, `--emacs-foreground`, `--emacs-font-family`, `--emacs-font-size`, and `--emacs-line-height`. Use them in the application's CSS where appropriate.

`ewv-agent` offers optional, explicitly granted operations scoped to one view and origin. DOM key events from `view.press` and `ewv-send-key` are synthetic. Ordinary keyboard input and IME go through the native WebView.

See the [runtime design](docs/runtime.md), the [native source revision and license](vendor/egfx-browser/UPSTREAM.md), and the [Flutter archive](docs/flutter-archive.md). Run `make test-js` for the page-side protocol tests.
