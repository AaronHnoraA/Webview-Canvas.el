# EGFX WebView provider

The native source is from `emacs-gfx/egfx-browser` at `9478c0d30e5f0392ca5ab77fccab5882a3035752`. It is distributed under GPL-3.0-or-later. See [LICENSE](LICENSE).

On macOS, build `egfx-browser-webview.dylib` using `make -C native EGFX_INCLUDE=/path/to/egfx/native/include egfx-browser-webview.dylib`. The WebView is mounted through EGFX's `native-container` backend.
