# Developing WebView Canvas

- Keep the native WebView provider traceable to its EGFX upstream revision.
- Keep the application model and commands in their owning Emacs modules.
- Mount views through EGFX. The window owns its viewport and Emacs keeps its native editor.
- Define application capabilities through named handlers. Deliver calls and replies asynchronously.
- Verify the actual native ABI and run `make test` against the selected EGFX installation.
