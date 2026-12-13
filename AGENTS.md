# Developing emacs-flutter

- Use Flutter/Dart for new complex GUI surfaces. Reuse Flutter widgets and Dart
  libraries. Keep application logic and Emacs integrations outside the host.
- Keep Emacs commands and real text buffers available. Portal continues to host
  WebKit and Ghostty. The macOS native Flutter view is an optional backend.
- Start with a bounded latest-frame mailbox and upload pixels on the Emacs
  thread. A resize or close invalidates earlier frame generations. Input and RPC
  stay on separate event channels. Keep Engine work and synchronous RPC off the
  Emacs UI thread.
- Use matching prebuilt Flutter SDK and Engine artifacts and an existing Emacs
  app. Build and package native artifacts in macOS CI when possible. Keep local
  builds opt-in and limited to the code being debugged.
- Pin Emacs, SDK, Engine, headers, and runtime assets. Verify the actual ABI
  before using sample code from a different revision.
- Require measured evidence for performance claims. Direct Canvas-backed
  rendering needs a proven ownership and redisplay synchronization protocol.
- Expose explicit, versioned Dart–Elisp capabilities with asynchronous replies.
  A native module loaded into Emacs shares the process's permissions.

The [roadmap](docs/roadmap.md) records the main decisions. The [demo plan](docs/superpowers/plans/2026-12-13-macos-demos.md)
defines the first two deliverables.
