# Presentation benchmarks

Compare EGFX native GPU presentation with its Emacs Native Canvas fallback
using the same Counter, Flutter Engine, Mac, viewport size and device pixel
ratio. The first experiment uses one five-second sample of each phase per
backend. Repeat in both backend orders before drawing conclusions about small
differences.

The phases are visible and idle, visible with a repeating Flutter ticker, and
hidden while the ticker remains enabled. The benchmark waits 650 ms before
sampling each phase. The working hypothesis is that native GPU presentation
uses less Emacs CPU for the same accepted frame throughput. Any complete
frames accepted during the settled idle and hidden phases would contradict
the no-idle-frames expectation. A run with different physical sizes across
backends cannot support a direct comparison.

Load tools/benchmark.el in graphical Emacs with EGFX, then call
emacs-flutter-benchmark-counter and select a current Counter bundle. For
example:

```elisp
(load "/path/to/Flutter-Canvas.el/tools/benchmark.el")
(emacs-flutter-benchmark-counter "/path/to/counter" 5)
```

Pass a non-nil third argument to measure Canvas first.

The result records first-frame time, physical geometry and device pixel ratio,
frames accepted by Emacs, skipped frame sequences, and CPU time for Emacs and
the Flutter host. CPU time measures process workload. Screen refresh, thermal
conditions, battery discharge and energy use require separate measurement.
Run in a separate window on a quiet machine and record the Emacs build and
bundle revision with the results.

## Exploratory macOS result

One run on an M2 Max with Emacs 32.0.50, EGFX 0.2.1 and Flutter 3.50.3 used
a 3572 × 1692 physical-pixel viewport at a device pixel ratio of 2. Canvas was
measured first. The visible animation phase yielded the following results.

| Presentation | First frame (s) | Accepted frames/s | Emacs CPU (s) | Host CPU (s) |
| --- | ---: | ---: | ---: | ---: |
| Native GPU | 0.48 | 60.1 | 2.23 | 1.70 |
| Emacs Canvas | 0.57 | 8.4 | 5.30 | 0.80 |

Both backends accepted zero frames during the five-second settled idle and
hidden phases. The hidden Flutter processes used at most 0.01 CPU seconds
at the resolution of `ps`. An earlier trial with a file-backed Canvas
image varied from 3.9 to 9.0 accepted frames/s and did not establish a
repeatable improvement, so the adapter uses EGFX's existing pixel API.
