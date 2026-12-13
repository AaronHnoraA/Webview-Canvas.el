# Counter example

The Counter demonstrates a Flutter Widget, Emacs Canvas viewport updates and
async RPC in both directions. The native host is shared by all applications.

Build the bundle with `tools/build-counter "$PWD/dist/counter"` from the
repository root. The bundle includes the Elisp host, the app's debug
assets and the prebuilt Embedder.

Click **Increment** or press `SPC` to increment. Resize the window to change
the Flutter viewport. Press `q` to close the session.
