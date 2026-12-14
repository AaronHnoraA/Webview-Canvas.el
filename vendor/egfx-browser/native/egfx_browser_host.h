/* egfx_browser_host.h --- Standalone persistent WebView host contract  -*- c-file-style: "linux" -*-

   Standalone native WebView host (`egfx-browser-host') supervised by
   `egfx_browserd.py' via stdin/stdout NDJSON with zero listening network
   ports.  Reuses `egfx_webview_common.o' and `egfx_webview_<platform>.o'
   directly without linking Emacs or `egfx-core'.

   Copyright (C) 2026  Emacs GFX contributors
   SPDX-License-Identifier: GPL-3.0-or-later  */

#ifndef EGFX_BROWSER_HOST_H
#define EGFX_BROWSER_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "egfx_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct egfx_host_win egfx_host_win_t;

/* OS platform windowing & run-loop contract implemented per platform. */
bool             egfx_host_platform_init (int *argc, char ***argv);
egfx_host_win_t *egfx_host_win_create (const char *tab_id,
                                       bool headless,
                                       const char *title,
                                       int width,
                                       int height,
                                       egfx_raw_window_handle_t *out_raw);
void             egfx_host_win_set_title (egfx_host_win_t *win,
                                          const char *title);
void             egfx_host_win_set_nav_state (egfx_host_win_t *win,
                                              const char *url,
                                              bool loading,
                                              bool can_back,
                                              bool can_fwd);
void             egfx_host_win_resize (egfx_host_win_t *win,
                                       int width,
                                       int height);
void             egfx_host_win_focus (egfx_host_win_t *win);
void             egfx_host_win_destroy (egfx_host_win_t *win);
int              egfx_host_platform_run (void);
void             egfx_host_platform_quit (void);

/* Core NDJSON dispatcher entrypoints invoked on the OS main thread. */
void             egfx_host_handle_stdin_line (const char *line);
void             egfx_host_handle_stdin_eof (void);
void             egfx_host_on_user_close_window (const char *tab_id);
void             egfx_host_on_user_nav_action (const char *tab_id,
                                               const char *action,
                                               const char *arg);
void             egfx_host_on_window_resize (const char *tab_id,
                                             int phys_w, int phys_h);
void             egfx_host_shutdown_all (void);

#ifdef __cplusplus
}
#endif

#endif /* EGFX_BROWSER_HOST_H */
