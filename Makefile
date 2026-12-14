EMACS ?= emacs
EGFX_DIR ?= $(firstword $(wildcard ../../elpa/egfx-* ../egfx))
EGFX_INCLUDE ?= $(if $(EGFX_DIR),$(abspath $(EGFX_DIR))/native/include)
PLATFORM := $(shell uname -s)
ifeq ($(PLATFORM),Darwin)
MODULE := egfx-browser-webview.dylib
else ifneq (,$(filter Windows_NT MINGW% MSYS%,$(OS) $(PLATFORM)))
MODULE := egfx-browser-webview.dll
else
MODULE := egfx-browser-webview.so
endif

.PHONY: all native test test-js
all: native

native:
	$(MAKE) -C vendor/egfx-browser/native EMACS="$(EMACS)" EGFX_INCLUDE="$(EGFX_INCLUDE)" $(MODULE)

test: native
	$(MAKE) -C vendor/egfx-browser/native EMACS="$(EMACS)" EGFX_INCLUDE="$(EGFX_INCLUDE)" test-native
	$(EMACS) -Q --batch -L "$(EGFX_DIR)" -L lisp -l tests/webview-canvas-tests.el -l tests/ewv-tests.el -f ert-run-tests-batch-and-exit

test-js:
	node --test tests/ewv-bridge.test.mjs tests/ewv-dom.test.mjs
