/* egfx_webview_win32.c --- Pure C COM Windows WebView2 backend (zero SDK headers)  -*- c-file-style: "linux" -*-

   Hosts Microsoft Edge WebView2 inside `egfx''s pure native Win32 child `HWND'
   (`EGFX_PLATFORM_WIN32' / `EGFX_GPU_NONE').  Requires zero external WebView2
   SDK headers and zero bundled NuGet DLLs: loads `WebView2Loader.dll' if
   present, otherwise locates the installed Edge WebView2 Runtime directly via
   the official Windows Registry client key (`{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}')
   and invokes `CreateWebViewEnvironmentWithOptionsInternal'.

   Copyright (C) 2026  ETAF contributors
   SPDX-License-Identifier: GPL-3.0-or-later  */

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#ifndef COBJMACROS
#  define COBJMACROS
#endif

#include <windows.h>
#include <objbase.h>
#include <shlwapi.h>

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "egfx_webview_internal.h"
#include "egfx_webview_common.h"

/* -------------------------------------------------------------------------
   Minimal official WebView2 COM interface definitions (exact vtable order)
   ------------------------------------------------------------------------- */

typedef struct EventRegistrationToken { int64_t value; } EventRegistrationToken;

typedef struct ICoreWebView2Environment   ICoreWebView2Environment;
typedef struct ICoreWebView2Environment10 ICoreWebView2Environment10;
typedef struct ICoreWebView2EnvironmentOptions ICoreWebView2EnvironmentOptions;
typedef struct ICoreWebView2ControllerOptions  ICoreWebView2ControllerOptions;
typedef struct ICoreWebView2Controller    ICoreWebView2Controller;
typedef struct ICoreWebView2Controller2   ICoreWebView2Controller2;
typedef struct COREWEBVIEW2_COLOR { BYTE A; BYTE R; BYTE G; BYTE B; } COREWEBVIEW2_COLOR;
typedef struct ICoreWebView2              ICoreWebView2;
typedef struct ICoreWebView2_4            ICoreWebView2_4;
typedef struct ICoreWebView2_8            ICoreWebView2_8;
typedef struct ICoreWebView2_10           ICoreWebView2_10;
typedef struct ICoreWebView2_13           ICoreWebView2_13;
typedef struct ICoreWebView2Profile       ICoreWebView2Profile;
typedef struct ICoreWebView2Profile2      ICoreWebView2Profile2;
typedef struct ICoreWebView2Settings      ICoreWebView2Settings;
typedef struct ICoreWebView2Settings2     ICoreWebView2Settings2;
typedef struct ICoreWebView2Deferral      ICoreWebView2Deferral;
typedef struct ICoreWebView2WebResourceRequest            ICoreWebView2WebResourceRequest;
typedef struct ICoreWebView2WebResourceRequestedEventArgs ICoreWebView2WebResourceRequestedEventArgs;
typedef struct ICoreWebView2NavigationStartingEventArgs ICoreWebView2NavigationStartingEventArgs;
typedef struct ICoreWebView2NavigationCompletedEventArgs ICoreWebView2NavigationCompletedEventArgs;
typedef struct ICoreWebView2ProcessFailedEventArgs       ICoreWebView2ProcessFailedEventArgs;
typedef struct ICoreWebView2NewWindowRequestedEventArgs  ICoreWebView2NewWindowRequestedEventArgs;
typedef struct ICoreWebView2AcceleratorKeyPressedEventArgs ICoreWebView2AcceleratorKeyPressedEventArgs;
typedef struct ICoreWebView2WebMessageReceivedEventArgs  ICoreWebView2WebMessageReceivedEventArgs;
typedef struct ICoreWebView2ScriptDialogOpeningEventArgs ICoreWebView2ScriptDialogOpeningEventArgs;
typedef struct ICoreWebView2PermissionRequestedEventArgs ICoreWebView2PermissionRequestedEventArgs;
typedef struct ICoreWebView2DownloadStartingEventArgs    ICoreWebView2DownloadStartingEventArgs;
typedef struct ICoreWebView2DownloadOperation            ICoreWebView2DownloadOperation;
typedef struct ICoreWebView2BasicAuthenticationRequestedEventArgs ICoreWebView2BasicAuthenticationRequestedEventArgs;
typedef struct ICoreWebView2BasicAuthenticationResponse  ICoreWebView2BasicAuthenticationResponse;

typedef struct wv2_handler_env   wv2_handler_env_t;
typedef struct wv2_handler_ctrl  wv2_handler_ctrl_t;
typedef struct wv2_handler_ev    wv2_handler_ev_t;
typedef struct wv2_handler_js    wv2_handler_js_t;
typedef struct wv2_handler_dl    wv2_handler_dl_t;

#define WV2_ENV1_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(T *, REFIID, void **); \
	ULONG   (STDMETHODCALLTYPE *AddRef)(T *); \
	ULONG   (STDMETHODCALLTYPE *Release)(T *); \
	HRESULT (STDMETHODCALLTYPE *CreateCoreWebView2Controller)(T *, HWND, void *); \
	HRESULT (STDMETHODCALLTYPE *CreateWebResourceResponse)(T *, void *, int, LPCWSTR, LPCWSTR, void **); \
	HRESULT (STDMETHODCALLTYPE *get_BrowserVersionString)(T *, LPWSTR *); \
	HRESULT (STDMETHODCALLTYPE *add_NewBrowserVersionAvailable)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_NewBrowserVersionAvailable)(T *, EventRegistrationToken);

typedef struct { WV2_ENV1_METHODS(ICoreWebView2Environment) } ICoreWebView2EnvironmentVtbl;
struct ICoreWebView2Environment { const ICoreWebView2EnvironmentVtbl *lpVtbl; };

typedef struct {
	WV2_ENV1_METHODS(ICoreWebView2Environment10)
	/* Env2 */
	HRESULT (STDMETHODCALLTYPE *CreateWebResourceRequest)(ICoreWebView2Environment10 *, LPCWSTR, LPCWSTR, void *, LPCWSTR, void **);
	/* Env3 */
	HRESULT (STDMETHODCALLTYPE *CreateCoreWebView2CompositionController)(ICoreWebView2Environment10 *, HWND, void *);
	HRESULT (STDMETHODCALLTYPE *CreateCoreWebView2PointerInfo)(ICoreWebView2Environment10 *, void **);
	/* Env4 */
	HRESULT (STDMETHODCALLTYPE *GetAutomationProviderForWindow)(ICoreWebView2Environment10 *, HWND, void **);
	/* Env5 */
	HRESULT (STDMETHODCALLTYPE *add_BrowserProcessExited)(ICoreWebView2Environment10 *, void *, EventRegistrationToken *);
	HRESULT (STDMETHODCALLTYPE *remove_BrowserProcessExited)(ICoreWebView2Environment10 *, EventRegistrationToken);
	/* Env6 */
	HRESULT (STDMETHODCALLTYPE *CreatePrintSettings)(ICoreWebView2Environment10 *, void **);
	/* Env7 */
	HRESULT (STDMETHODCALLTYPE *get_UserDataFolder)(ICoreWebView2Environment10 *, LPWSTR *);
	/* Env8 */
	HRESULT (STDMETHODCALLTYPE *add_ProcessInfosChanged)(ICoreWebView2Environment10 *, void *, EventRegistrationToken *);
	HRESULT (STDMETHODCALLTYPE *remove_ProcessInfosChanged)(ICoreWebView2Environment10 *, EventRegistrationToken);
	HRESULT (STDMETHODCALLTYPE *GetProcessInfos)(ICoreWebView2Environment10 *, void **);
	/* Env9 */
	HRESULT (STDMETHODCALLTYPE *CreateContextMenuItem)(ICoreWebView2Environment10 *, LPCWSTR, void *, int, void **);
	/* Env10 */
	HRESULT (STDMETHODCALLTYPE *CreateCoreWebView2ControllerOptions)(ICoreWebView2Environment10 *, ICoreWebView2ControllerOptions **);
	HRESULT (STDMETHODCALLTYPE *CreateCoreWebView2ControllerWithOptions)(ICoreWebView2Environment10 *, HWND, ICoreWebView2ControllerOptions *, void *);
	HRESULT (STDMETHODCALLTYPE *CreateCoreWebView2CompositionControllerWithOptions)(ICoreWebView2Environment10 *, HWND, ICoreWebView2ControllerOptions *, void *);
} ICoreWebView2Environment10Vtbl;
struct ICoreWebView2Environment10 { const ICoreWebView2Environment10Vtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2ControllerOptions *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2ControllerOptions *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2ControllerOptions *);
	HRESULT (STDMETHODCALLTYPE *get_ProfileName)(ICoreWebView2ControllerOptions *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_ProfileName)(ICoreWebView2ControllerOptions *, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *get_IsInPrivateModeEnabled)(ICoreWebView2ControllerOptions *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *put_IsInPrivateModeEnabled)(ICoreWebView2ControllerOptions *, BOOL);
} ICoreWebView2ControllerOptionsVtbl;
struct ICoreWebView2ControllerOptions { const ICoreWebView2ControllerOptionsVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2EnvironmentOptions *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2EnvironmentOptions *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2EnvironmentOptions *);
	HRESULT (STDMETHODCALLTYPE *get_AdditionalBrowserArguments)(ICoreWebView2EnvironmentOptions *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_AdditionalBrowserArguments)(ICoreWebView2EnvironmentOptions *, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *get_Language)(ICoreWebView2EnvironmentOptions *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_Language)(ICoreWebView2EnvironmentOptions *, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *get_TargetCompatibleBrowserVersion)(ICoreWebView2EnvironmentOptions *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_TargetCompatibleBrowserVersion)(ICoreWebView2EnvironmentOptions *, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *get_AllowSingleSignOnUsingOSPrimaryAccount)(ICoreWebView2EnvironmentOptions *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *put_AllowSingleSignOnUsingOSPrimaryAccount)(ICoreWebView2EnvironmentOptions *, BOOL);
} ICoreWebView2EnvironmentOptionsVtbl;
struct ICoreWebView2EnvironmentOptions { const ICoreWebView2EnvironmentOptionsVtbl *lpVtbl; };

#define WV2_CTRL1_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(T *, REFIID, void **); \
	ULONG   (STDMETHODCALLTYPE *AddRef)(T *); \
	ULONG   (STDMETHODCALLTYPE *Release)(T *); \
	HRESULT (STDMETHODCALLTYPE *get_IsVisible)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *put_IsVisible)(T *, BOOL); \
	HRESULT (STDMETHODCALLTYPE *get_Bounds)(T *, RECT *); \
	HRESULT (STDMETHODCALLTYPE *put_Bounds)(T *, RECT); \
	HRESULT (STDMETHODCALLTYPE *get_ZoomFactor)(T *, double *); \
	HRESULT (STDMETHODCALLTYPE *put_ZoomFactor)(T *, double); \
	HRESULT (STDMETHODCALLTYPE *add_ZoomFactorChanged)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_ZoomFactorChanged)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *SetBoundsAndZoomFactor)(T *, RECT, double); \
	HRESULT (STDMETHODCALLTYPE *MoveFocus)(T *, int); \
	HRESULT (STDMETHODCALLTYPE *add_MoveFocusRequested)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_MoveFocusRequested)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_GotFocus)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_GotFocus)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_LostFocus)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_LostFocus)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_AcceleratorKeyPressed)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_AcceleratorKeyPressed)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *get_ParentWindow)(T *, HWND *); \
	HRESULT (STDMETHODCALLTYPE *put_ParentWindow)(T *, HWND); \
	HRESULT (STDMETHODCALLTYPE *NotifyParentWindowPositionChanged)(T *); \
	HRESULT (STDMETHODCALLTYPE *Close)(T *); \
	HRESULT (STDMETHODCALLTYPE *get_CoreWebView2)(T *, ICoreWebView2 **);

typedef struct { WV2_CTRL1_METHODS(ICoreWebView2Controller) } ICoreWebView2ControllerVtbl;
struct ICoreWebView2Controller { const ICoreWebView2ControllerVtbl *lpVtbl; };

typedef struct {
	WV2_CTRL1_METHODS(ICoreWebView2Controller2)
	HRESULT (STDMETHODCALLTYPE *get_DefaultBackgroundColor)(ICoreWebView2Controller2 *, COREWEBVIEW2_COLOR *);
	HRESULT (STDMETHODCALLTYPE *put_DefaultBackgroundColor)(ICoreWebView2Controller2 *, COREWEBVIEW2_COLOR);
} ICoreWebView2Controller2Vtbl;
struct ICoreWebView2Controller2 { const ICoreWebView2Controller2Vtbl *lpVtbl; };

#define WV2_SETTINGS1_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(T *, REFIID, void **); \
	ULONG   (STDMETHODCALLTYPE *AddRef)(T *); \
	ULONG   (STDMETHODCALLTYPE *Release)(T *); \
	HRESULT (STDMETHODCALLTYPE *get_IsScriptEnabled)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *put_IsScriptEnabled)(T *, BOOL); \
	HRESULT (STDMETHODCALLTYPE *get_IsWebMessageEnabled)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *put_IsWebMessageEnabled)(T *, BOOL); \
	HRESULT (STDMETHODCALLTYPE *get_AreDefaultScriptDialogsEnabled)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *put_AreDefaultScriptDialogsEnabled)(T *, BOOL); \
	HRESULT (STDMETHODCALLTYPE *get_IsStatusBarEnabled)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *put_IsStatusBarEnabled)(T *, BOOL); \
	HRESULT (STDMETHODCALLTYPE *get_AreDevToolsEnabled)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *put_AreDevToolsEnabled)(T *, BOOL); \
	HRESULT (STDMETHODCALLTYPE *get_AreDefaultContextMenusEnabled)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *put_AreDefaultContextMenusEnabled)(T *, BOOL); \
	HRESULT (STDMETHODCALLTYPE *get_AreHostObjectsAllowed)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *put_AreHostObjectsAllowed)(T *, BOOL); \
	HRESULT (STDMETHODCALLTYPE *get_IsZoomControlEnabled)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *put_IsZoomControlEnabled)(T *, BOOL); \
	HRESULT (STDMETHODCALLTYPE *get_IsBuiltInErrorPageEnabled)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *put_IsBuiltInErrorPageEnabled)(T *, BOOL);

typedef struct { WV2_SETTINGS1_METHODS(ICoreWebView2Settings) } ICoreWebView2SettingsVtbl;
struct ICoreWebView2Settings { const ICoreWebView2SettingsVtbl *lpVtbl; };

typedef struct {
	WV2_SETTINGS1_METHODS(ICoreWebView2Settings2)
	HRESULT (STDMETHODCALLTYPE *get_UserAgent)(ICoreWebView2Settings2 *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_UserAgent)(ICoreWebView2Settings2 *, LPCWSTR);
} ICoreWebView2Settings2Vtbl;
struct ICoreWebView2Settings2 { const ICoreWebView2Settings2Vtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2Deferral *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2Deferral *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2Deferral *);
	HRESULT (STDMETHODCALLTYPE *Complete)(ICoreWebView2Deferral *);
} ICoreWebView2DeferralVtbl;
struct ICoreWebView2Deferral { const ICoreWebView2DeferralVtbl *lpVtbl; };

#define WV2_CORE_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(T *, REFIID, void **); \
	ULONG   (STDMETHODCALLTYPE *AddRef)(T *); \
	ULONG   (STDMETHODCALLTYPE *Release)(T *); \
	HRESULT (STDMETHODCALLTYPE *get_Settings)(T *, ICoreWebView2Settings **); \
	HRESULT (STDMETHODCALLTYPE *get_Source)(T *, LPWSTR *); \
	HRESULT (STDMETHODCALLTYPE *Navigate)(T *, LPCWSTR); \
	HRESULT (STDMETHODCALLTYPE *NavigateToString)(T *, LPCWSTR); \
	HRESULT (STDMETHODCALLTYPE *add_NavigationStarting)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_NavigationStarting)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_ContentLoading)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_ContentLoading)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_SourceChanged)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_SourceChanged)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_HistoryChanged)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_HistoryChanged)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_NavigationCompleted)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_NavigationCompleted)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_FrameNavigationStarting)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_FrameNavigationStarting)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_FrameNavigationCompleted)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_FrameNavigationCompleted)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_ScriptDialogOpening)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_ScriptDialogOpening)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_PermissionRequested)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_PermissionRequested)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_ProcessFailed)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_ProcessFailed)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *AddScriptToExecuteOnDocumentCreated)(T *, LPCWSTR, void *); \
	HRESULT (STDMETHODCALLTYPE *RemoveScriptToExecuteOnDocumentCreated)(T *, LPCWSTR); \
	HRESULT (STDMETHODCALLTYPE *ExecuteScript)(T *, LPCWSTR, void *); \
	HRESULT (STDMETHODCALLTYPE *CapturePreview)(T *, int, void *, void *); \
	HRESULT (STDMETHODCALLTYPE *Reload)(T *); \
	HRESULT (STDMETHODCALLTYPE *PostWebMessageAsJson)(T *, LPCWSTR); \
	HRESULT (STDMETHODCALLTYPE *PostWebMessageAsString)(T *, LPCWSTR); \
	HRESULT (STDMETHODCALLTYPE *add_WebMessageReceived)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_WebMessageReceived)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *CallDevToolsProtocolMethod)(T *, LPCWSTR, LPCWSTR, void *); \
	HRESULT (STDMETHODCALLTYPE *get_BrowserProcessId)(T *, UINT32 *); \
	HRESULT (STDMETHODCALLTYPE *get_CanGoBack)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *get_CanGoForward)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *GoBack)(T *); \
	HRESULT (STDMETHODCALLTYPE *GoForward)(T *); \
	HRESULT (STDMETHODCALLTYPE *GetDevToolsProtocolEventReceiver)(T *, LPCWSTR, void **); \
	HRESULT (STDMETHODCALLTYPE *Stop)(T *); \
	HRESULT (STDMETHODCALLTYPE *add_NewWindowRequested)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_NewWindowRequested)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_DocumentTitleChanged)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_DocumentTitleChanged)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *get_DocumentTitle)(T *, LPWSTR *); \
	HRESULT (STDMETHODCALLTYPE *AddHostObjectToScript)(T *, LPCWSTR, void *); \
	HRESULT (STDMETHODCALLTYPE *RemoveHostObjectFromScript)(T *, LPCWSTR); \
	HRESULT (STDMETHODCALLTYPE *OpenDevToolsWindow)(T *); \
	HRESULT (STDMETHODCALLTYPE *add_ContainsFullScreenElementChanged)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_ContainsFullScreenElementChanged)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *get_ContainsFullScreenElement)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *add_WebResourceRequested)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_WebResourceRequested)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *AddWebResourceRequestedFilter)(T *, LPCWSTR, int); \
	HRESULT (STDMETHODCALLTYPE *RemoveWebResourceRequestedFilter)(T *, LPCWSTR, int); \
	HRESULT (STDMETHODCALLTYPE *add_WindowCloseRequested)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_WindowCloseRequested)(T *, EventRegistrationToken);

#define WV2_2_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *add_WebResourceResponseReceived)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_WebResourceResponseReceived)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *NavigateWithWebResourceRequest)(T *, void *); \
	HRESULT (STDMETHODCALLTYPE *add_DOMContentLoaded)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_DOMContentLoaded)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *get_CookieManager)(T *, void **); \
	HRESULT (STDMETHODCALLTYPE *get_Environment)(T *, void **);

#define WV2_3_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *TrySuspend)(T *, void *); \
	HRESULT (STDMETHODCALLTYPE *Resume)(T *); \
	HRESULT (STDMETHODCALLTYPE *get_IsSuspended)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *SetVirtualHostNameToFolderMapping)(T *, LPCWSTR, LPCWSTR, int); \
	HRESULT (STDMETHODCALLTYPE *ClearVirtualHostNameToFolderMapping)(T *, LPCWSTR);

#define WV2_4_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *add_FrameCreated)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_FrameCreated)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_DownloadStarting)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_DownloadStarting)(T *, EventRegistrationToken);

#define WV2_5_TO_7_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *add_ClientCertificateRequested)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_ClientCertificateRequested)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *OpenTaskManagerWindow)(T *); \
	HRESULT (STDMETHODCALLTYPE *PrintToPdf)(T *, LPCWSTR, void *, void *);

#define WV2_8_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *add_IsMutedChanged)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_IsMutedChanged)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *get_IsMuted)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *put_IsMuted)(T *, BOOL); \
	HRESULT (STDMETHODCALLTYPE *add_IsDocumentPlayingAudioChanged)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_IsDocumentPlayingAudioChanged)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *get_IsDocumentPlayingAudio)(T *, BOOL *);

#define WV2_9_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *add_IsDefaultDownloadDialogOpenChanged)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_IsDefaultDownloadDialogOpenChanged)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *get_IsDefaultDownloadDialogOpen)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *OpenDefaultDownloadDialog)(T *); \
	HRESULT (STDMETHODCALLTYPE *CloseDefaultDownloadDialog)(T *); \
	HRESULT (STDMETHODCALLTYPE *get_DefaultDownloadDialogCornerAlignment)(T *, int *); \
	HRESULT (STDMETHODCALLTYPE *put_DefaultDownloadDialogCornerAlignment)(T *, int); \
	HRESULT (STDMETHODCALLTYPE *get_DefaultDownloadDialogMargin)(T *, POINT *); \
	HRESULT (STDMETHODCALLTYPE *put_DefaultDownloadDialogMargin)(T *, POINT);

#define WV2_10_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *add_BasicAuthenticationRequested)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_BasicAuthenticationRequested)(T *, EventRegistrationToken);

#define WV2_11_TO_13_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *CallDevToolsProtocolMethodForSession)(T *, LPCWSTR, LPCWSTR, LPCWSTR, void *); \
	HRESULT (STDMETHODCALLTYPE *add_ContextMenuRequested)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_ContextMenuRequested)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *add_StatusBarTextChanged)(T *, void *, EventRegistrationToken *); \
	HRESULT (STDMETHODCALLTYPE *remove_StatusBarTextChanged)(T *, EventRegistrationToken); \
	HRESULT (STDMETHODCALLTYPE *get_StatusBarText)(T *, LPWSTR *); \
	HRESULT (STDMETHODCALLTYPE *get_Profile)(T *, ICoreWebView2Profile **);

typedef struct { WV2_CORE_METHODS(ICoreWebView2) } ICoreWebView2Vtbl;
struct ICoreWebView2 { const ICoreWebView2Vtbl *lpVtbl; };

typedef struct {
	WV2_CORE_METHODS(ICoreWebView2_4)
	WV2_2_METHODS(ICoreWebView2_4)
	WV2_3_METHODS(ICoreWebView2_4)
	WV2_4_METHODS(ICoreWebView2_4)
} ICoreWebView2_4Vtbl;
struct ICoreWebView2_4 { const ICoreWebView2_4Vtbl *lpVtbl; };

typedef struct {
	WV2_CORE_METHODS(ICoreWebView2_8)
	WV2_2_METHODS(ICoreWebView2_8)
	WV2_3_METHODS(ICoreWebView2_8)
	WV2_4_METHODS(ICoreWebView2_8)
	WV2_5_TO_7_METHODS(ICoreWebView2_8)
	WV2_8_METHODS(ICoreWebView2_8)
} ICoreWebView2_8Vtbl;
struct ICoreWebView2_8 { const ICoreWebView2_8Vtbl *lpVtbl; };

typedef struct {
	WV2_CORE_METHODS(ICoreWebView2_10)
	WV2_2_METHODS(ICoreWebView2_10)
	WV2_3_METHODS(ICoreWebView2_10)
	WV2_4_METHODS(ICoreWebView2_10)
	WV2_5_TO_7_METHODS(ICoreWebView2_10)
	WV2_8_METHODS(ICoreWebView2_10)
	WV2_9_METHODS(ICoreWebView2_10)
	WV2_10_METHODS(ICoreWebView2_10)
} ICoreWebView2_10Vtbl;
struct ICoreWebView2_10 { const ICoreWebView2_10Vtbl *lpVtbl; };

typedef struct {
	WV2_CORE_METHODS(ICoreWebView2_13)
	WV2_2_METHODS(ICoreWebView2_13)
	WV2_3_METHODS(ICoreWebView2_13)
	WV2_4_METHODS(ICoreWebView2_13)
	WV2_5_TO_7_METHODS(ICoreWebView2_13)
	WV2_8_METHODS(ICoreWebView2_13)
	WV2_9_METHODS(ICoreWebView2_13)
	WV2_10_METHODS(ICoreWebView2_13)
	WV2_11_TO_13_METHODS(ICoreWebView2_13)
} ICoreWebView2_13Vtbl;
struct ICoreWebView2_13 { const ICoreWebView2_13Vtbl *lpVtbl; };

#define WV2_PROFILE1_METHODS(T) \
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(T *, REFIID, void **); \
	ULONG   (STDMETHODCALLTYPE *AddRef)(T *); \
	ULONG   (STDMETHODCALLTYPE *Release)(T *); \
	HRESULT (STDMETHODCALLTYPE *get_ProfileName)(T *, LPWSTR *); \
	HRESULT (STDMETHODCALLTYPE *get_IsInPrivateModeEnabled)(T *, BOOL *); \
	HRESULT (STDMETHODCALLTYPE *get_ProfilePath)(T *, LPWSTR *); \
	HRESULT (STDMETHODCALLTYPE *get_DefaultDownloadFolderPath)(T *, LPWSTR *); \
	HRESULT (STDMETHODCALLTYPE *put_DefaultDownloadFolderPath)(T *, LPCWSTR); \
	HRESULT (STDMETHODCALLTYPE *get_PreferredColorScheme)(T *, int *); \
	HRESULT (STDMETHODCALLTYPE *put_PreferredColorScheme)(T *, int);

typedef struct { WV2_PROFILE1_METHODS(ICoreWebView2Profile) } ICoreWebView2ProfileVtbl;
struct ICoreWebView2Profile { const ICoreWebView2ProfileVtbl *lpVtbl; };

typedef struct {
	WV2_PROFILE1_METHODS(ICoreWebView2Profile2)
	HRESULT (STDMETHODCALLTYPE *ClearBrowsingData)(ICoreWebView2Profile2 *, uint32_t, void *);
	HRESULT (STDMETHODCALLTYPE *ClearBrowsingDataInTimeRange)(ICoreWebView2Profile2 *, uint32_t, double, double, void *);
	HRESULT (STDMETHODCALLTYPE *ClearBrowsingDataAll)(ICoreWebView2Profile2 *, void *);
} ICoreWebView2Profile2Vtbl;
struct ICoreWebView2Profile2 { const ICoreWebView2Profile2Vtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2WebResourceRequest *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2WebResourceRequest *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2WebResourceRequest *);
	HRESULT (STDMETHODCALLTYPE *get_Uri)(ICoreWebView2WebResourceRequest *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_Uri)(ICoreWebView2WebResourceRequest *, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *get_Method)(ICoreWebView2WebResourceRequest *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_Method)(ICoreWebView2WebResourceRequest *, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *get_Content)(ICoreWebView2WebResourceRequest *, void **);
	HRESULT (STDMETHODCALLTYPE *put_Content)(ICoreWebView2WebResourceRequest *, void *);
	HRESULT (STDMETHODCALLTYPE *get_Headers)(ICoreWebView2WebResourceRequest *, void **);
} ICoreWebView2WebResourceRequestVtbl;
struct ICoreWebView2WebResourceRequest { const ICoreWebView2WebResourceRequestVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2WebResourceRequestedEventArgs *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2WebResourceRequestedEventArgs *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2WebResourceRequestedEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_Request)(ICoreWebView2WebResourceRequestedEventArgs *, ICoreWebView2WebResourceRequest **);
	HRESULT (STDMETHODCALLTYPE *get_Response)(ICoreWebView2WebResourceRequestedEventArgs *, void **);
	HRESULT (STDMETHODCALLTYPE *put_Response)(ICoreWebView2WebResourceRequestedEventArgs *, void *);
	HRESULT (STDMETHODCALLTYPE *GetDeferral)(ICoreWebView2WebResourceRequestedEventArgs *, ICoreWebView2Deferral **);
	HRESULT (STDMETHODCALLTYPE *get_ResourceContext)(ICoreWebView2WebResourceRequestedEventArgs *, int *);
} ICoreWebView2WebResourceRequestedEventArgsVtbl;
struct ICoreWebView2WebResourceRequestedEventArgs { const ICoreWebView2WebResourceRequestedEventArgsVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2NavigationStartingEventArgs *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2NavigationStartingEventArgs *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2NavigationStartingEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_Uri)(ICoreWebView2NavigationStartingEventArgs *, LPWSTR *);
} ICoreWebView2NavigationStartingEventArgsVtbl;
struct ICoreWebView2NavigationStartingEventArgs { const ICoreWebView2NavigationStartingEventArgsVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2NavigationCompletedEventArgs *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2NavigationCompletedEventArgs *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2NavigationCompletedEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_IsSuccess)(ICoreWebView2NavigationCompletedEventArgs *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *get_WebErrorStatus)(ICoreWebView2NavigationCompletedEventArgs *, int *);
	HRESULT (STDMETHODCALLTYPE *get_NavigationId)(ICoreWebView2NavigationCompletedEventArgs *, uint64_t *);
} ICoreWebView2NavigationCompletedEventArgsVtbl;
struct ICoreWebView2NavigationCompletedEventArgs { const ICoreWebView2NavigationCompletedEventArgsVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2ProcessFailedEventArgs *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2ProcessFailedEventArgs *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2ProcessFailedEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_ProcessFailedKind)(ICoreWebView2ProcessFailedEventArgs *, int *);
} ICoreWebView2ProcessFailedEventArgsVtbl;
struct ICoreWebView2ProcessFailedEventArgs { const ICoreWebView2ProcessFailedEventArgsVtbl *lpVtbl; };

typedef struct ICoreWebView2WindowFeatures ICoreWebView2WindowFeatures;
typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2WindowFeatures *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2WindowFeatures *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2WindowFeatures *);
	HRESULT (STDMETHODCALLTYPE *get_HasPosition)(ICoreWebView2WindowFeatures *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *get_HasSize)(ICoreWebView2WindowFeatures *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *get_Left)(ICoreWebView2WindowFeatures *, UINT32 *);
	HRESULT (STDMETHODCALLTYPE *get_Top)(ICoreWebView2WindowFeatures *, UINT32 *);
	HRESULT (STDMETHODCALLTYPE *get_Height)(ICoreWebView2WindowFeatures *, UINT32 *);
	HRESULT (STDMETHODCALLTYPE *get_Width)(ICoreWebView2WindowFeatures *, UINT32 *);
	HRESULT (STDMETHODCALLTYPE *get_ShouldDisplayMenuBar)(ICoreWebView2WindowFeatures *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *get_ShouldDisplayStatus)(ICoreWebView2WindowFeatures *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *get_ShouldDisplayToolbar)(ICoreWebView2WindowFeatures *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *get_ShouldDisplayScrollBars)(ICoreWebView2WindowFeatures *, BOOL *);
} ICoreWebView2WindowFeaturesVtbl;
struct ICoreWebView2WindowFeatures { const ICoreWebView2WindowFeaturesVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2NewWindowRequestedEventArgs *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2NewWindowRequestedEventArgs *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2NewWindowRequestedEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_Uri)(ICoreWebView2NewWindowRequestedEventArgs *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_NewWindow)(ICoreWebView2NewWindowRequestedEventArgs *, ICoreWebView2 *);
	HRESULT (STDMETHODCALLTYPE *get_NewWindow)(ICoreWebView2NewWindowRequestedEventArgs *, ICoreWebView2 **);
	HRESULT (STDMETHODCALLTYPE *put_Handled)(ICoreWebView2NewWindowRequestedEventArgs *, BOOL);
	HRESULT (STDMETHODCALLTYPE *get_Handled)(ICoreWebView2NewWindowRequestedEventArgs *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *get_IsUserInitiated)(ICoreWebView2NewWindowRequestedEventArgs *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *GetDeferral)(ICoreWebView2NewWindowRequestedEventArgs *, ICoreWebView2Deferral **);
	HRESULT (STDMETHODCALLTYPE *get_WindowFeatures)(ICoreWebView2NewWindowRequestedEventArgs *, ICoreWebView2WindowFeatures **);
} ICoreWebView2NewWindowRequestedEventArgsVtbl;
struct ICoreWebView2NewWindowRequestedEventArgs { const ICoreWebView2NewWindowRequestedEventArgsVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2AcceleratorKeyPressedEventArgs *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2AcceleratorKeyPressedEventArgs *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2AcceleratorKeyPressedEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_KeyEventKind)(ICoreWebView2AcceleratorKeyPressedEventArgs *, int *);
	HRESULT (STDMETHODCALLTYPE *get_VirtualKey)(ICoreWebView2AcceleratorKeyPressedEventArgs *, UINT *);
	HRESULT (STDMETHODCALLTYPE *get_KeyEventLParam)(ICoreWebView2AcceleratorKeyPressedEventArgs *, INT *);
	HRESULT (STDMETHODCALLTYPE *get_PhysicalKeyStatus)(ICoreWebView2AcceleratorKeyPressedEventArgs *, void *);
	HRESULT (STDMETHODCALLTYPE *get_Handled)(ICoreWebView2AcceleratorKeyPressedEventArgs *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *put_Handled)(ICoreWebView2AcceleratorKeyPressedEventArgs *, BOOL);
} ICoreWebView2AcceleratorKeyPressedEventArgsVtbl;
struct ICoreWebView2AcceleratorKeyPressedEventArgs { const ICoreWebView2AcceleratorKeyPressedEventArgsVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2WebMessageReceivedEventArgs *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2WebMessageReceivedEventArgs *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2WebMessageReceivedEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_Source)(ICoreWebView2WebMessageReceivedEventArgs *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_WebMessageAsJson)(ICoreWebView2WebMessageReceivedEventArgs *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *TryGetWebMessageAsString)(ICoreWebView2WebMessageReceivedEventArgs *, LPWSTR *);
} ICoreWebView2WebMessageReceivedEventArgsVtbl;
struct ICoreWebView2WebMessageReceivedEventArgs { const ICoreWebView2WebMessageReceivedEventArgsVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2ScriptDialogOpeningEventArgs *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2ScriptDialogOpeningEventArgs *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2ScriptDialogOpeningEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_Uri)(ICoreWebView2ScriptDialogOpeningEventArgs *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_Kind)(ICoreWebView2ScriptDialogOpeningEventArgs *, int *);
	HRESULT (STDMETHODCALLTYPE *get_Message)(ICoreWebView2ScriptDialogOpeningEventArgs *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *Accept)(ICoreWebView2ScriptDialogOpeningEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_DefaultText)(ICoreWebView2ScriptDialogOpeningEventArgs *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_ResultText)(ICoreWebView2ScriptDialogOpeningEventArgs *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_ResultText)(ICoreWebView2ScriptDialogOpeningEventArgs *, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *GetDeferral)(ICoreWebView2ScriptDialogOpeningEventArgs *, ICoreWebView2Deferral **);
} ICoreWebView2ScriptDialogOpeningEventArgsVtbl;
struct ICoreWebView2ScriptDialogOpeningEventArgs { const ICoreWebView2ScriptDialogOpeningEventArgsVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2PermissionRequestedEventArgs *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2PermissionRequestedEventArgs *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2PermissionRequestedEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_Uri)(ICoreWebView2PermissionRequestedEventArgs *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_PermissionKind)(ICoreWebView2PermissionRequestedEventArgs *, int *);
	HRESULT (STDMETHODCALLTYPE *get_IsUserInitiated)(ICoreWebView2PermissionRequestedEventArgs *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *get_State)(ICoreWebView2PermissionRequestedEventArgs *, int *);
	HRESULT (STDMETHODCALLTYPE *put_State)(ICoreWebView2PermissionRequestedEventArgs *, int);
	HRESULT (STDMETHODCALLTYPE *GetDeferral)(ICoreWebView2PermissionRequestedEventArgs *, ICoreWebView2Deferral **);
} ICoreWebView2PermissionRequestedEventArgsVtbl;
struct ICoreWebView2PermissionRequestedEventArgs { const ICoreWebView2PermissionRequestedEventArgsVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2DownloadStartingEventArgs *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2DownloadStartingEventArgs *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2DownloadStartingEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_DownloadOperation)(ICoreWebView2DownloadStartingEventArgs *, ICoreWebView2DownloadOperation **);
	HRESULT (STDMETHODCALLTYPE *get_Cancel)(ICoreWebView2DownloadStartingEventArgs *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *put_Cancel)(ICoreWebView2DownloadStartingEventArgs *, BOOL);
	HRESULT (STDMETHODCALLTYPE *get_ResultFilePath)(ICoreWebView2DownloadStartingEventArgs *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_ResultFilePath)(ICoreWebView2DownloadStartingEventArgs *, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *get_Handled)(ICoreWebView2DownloadStartingEventArgs *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *put_Handled)(ICoreWebView2DownloadStartingEventArgs *, BOOL);
	HRESULT (STDMETHODCALLTYPE *GetDeferral)(ICoreWebView2DownloadStartingEventArgs *, ICoreWebView2Deferral **);
} ICoreWebView2DownloadStartingEventArgsVtbl;
struct ICoreWebView2DownloadStartingEventArgs { const ICoreWebView2DownloadStartingEventArgsVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2DownloadOperation *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2DownloadOperation *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2DownloadOperation *);
	HRESULT (STDMETHODCALLTYPE *add_BytesReceivedChanged)(ICoreWebView2DownloadOperation *, void *, EventRegistrationToken *);
	HRESULT (STDMETHODCALLTYPE *remove_BytesReceivedChanged)(ICoreWebView2DownloadOperation *, EventRegistrationToken);
	HRESULT (STDMETHODCALLTYPE *add_EstimatedEndTimeChanged)(ICoreWebView2DownloadOperation *, void *, EventRegistrationToken *);
	HRESULT (STDMETHODCALLTYPE *remove_EstimatedEndTimeChanged)(ICoreWebView2DownloadOperation *, EventRegistrationToken);
	HRESULT (STDMETHODCALLTYPE *add_StateChanged)(ICoreWebView2DownloadOperation *, void *, EventRegistrationToken *);
	HRESULT (STDMETHODCALLTYPE *remove_StateChanged)(ICoreWebView2DownloadOperation *, EventRegistrationToken);
	HRESULT (STDMETHODCALLTYPE *get_Uri)(ICoreWebView2DownloadOperation *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_ContentDisposition)(ICoreWebView2DownloadOperation *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_MimeType)(ICoreWebView2DownloadOperation *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_TotalBytesToReceive)(ICoreWebView2DownloadOperation *, int64_t *);
	HRESULT (STDMETHODCALLTYPE *get_BytesReceived)(ICoreWebView2DownloadOperation *, int64_t *);
	HRESULT (STDMETHODCALLTYPE *get_EstimatedEndTime)(ICoreWebView2DownloadOperation *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_ResultFilePath)(ICoreWebView2DownloadOperation *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_State)(ICoreWebView2DownloadOperation *, int *);
	HRESULT (STDMETHODCALLTYPE *get_InterruptReason)(ICoreWebView2DownloadOperation *, int *);
	HRESULT (STDMETHODCALLTYPE *Cancel)(ICoreWebView2DownloadOperation *);
	HRESULT (STDMETHODCALLTYPE *Pause)(ICoreWebView2DownloadOperation *);
	HRESULT (STDMETHODCALLTYPE *Resume)(ICoreWebView2DownloadOperation *);
	HRESULT (STDMETHODCALLTYPE *get_CanResume)(ICoreWebView2DownloadOperation *, BOOL *);
} ICoreWebView2DownloadOperationVtbl;
struct ICoreWebView2DownloadOperation { const ICoreWebView2DownloadOperationVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2BasicAuthenticationResponse *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2BasicAuthenticationResponse *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2BasicAuthenticationResponse *);
	HRESULT (STDMETHODCALLTYPE *get_UserName)(ICoreWebView2BasicAuthenticationResponse *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_UserName)(ICoreWebView2BasicAuthenticationResponse *, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *get_Password)(ICoreWebView2BasicAuthenticationResponse *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_Password)(ICoreWebView2BasicAuthenticationResponse *, LPCWSTR);
} ICoreWebView2BasicAuthenticationResponseVtbl;
struct ICoreWebView2BasicAuthenticationResponse { const ICoreWebView2BasicAuthenticationResponseVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2BasicAuthenticationRequestedEventArgs *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2BasicAuthenticationRequestedEventArgs *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2BasicAuthenticationRequestedEventArgs *);
	HRESULT (STDMETHODCALLTYPE *get_Uri)(ICoreWebView2BasicAuthenticationRequestedEventArgs *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_Challenge)(ICoreWebView2BasicAuthenticationRequestedEventArgs *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_Response)(ICoreWebView2BasicAuthenticationRequestedEventArgs *, ICoreWebView2BasicAuthenticationResponse **);
	HRESULT (STDMETHODCALLTYPE *get_Cancel)(ICoreWebView2BasicAuthenticationRequestedEventArgs *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *put_Cancel)(ICoreWebView2BasicAuthenticationRequestedEventArgs *, BOOL);
	HRESULT (STDMETHODCALLTYPE *GetDeferral)(ICoreWebView2BasicAuthenticationRequestedEventArgs *, ICoreWebView2Deferral **);
} ICoreWebView2BasicAuthenticationRequestedEventArgsVtbl;
struct ICoreWebView2BasicAuthenticationRequestedEventArgs { const ICoreWebView2BasicAuthenticationRequestedEventArgsVtbl *lpVtbl; };

static const GUID WV2_IID_ICoreWebView2_4 = {
	0x20D02D59, 0x6DF2, 0x42DC, { 0xBD, 0x06, 0xF9, 0x8A, 0x69, 0x4B, 0x13, 0x02 }
};
static const GUID WV2_IID_ICoreWebView2_8 = {
	0xE9632730, 0x6E1E, 0x43AB, { 0xB7, 0xB8, 0x7B, 0x2C, 0x9E, 0x62, 0xE0, 0x94 }
};
static const GUID WV2_IID_ICoreWebView2_10 = {
	0xB1690564, 0x6F5A, 0x4983, { 0x8E, 0x48, 0x31, 0xD1, 0x14, 0x3F, 0xEC, 0xDB }
};
static const GUID WV2_IID_ICoreWebView2_13 = {
	0xF75F09A8, 0x667E, 0x4983, { 0x88, 0xD6, 0xC8, 0x77, 0x3F, 0x31, 0x5E, 0x84 }
};
static const GUID WV2_IID_ICoreWebView2Profile2 = {
	0xFA740D4B, 0x5EAE, 0x4344, { 0xA8, 0xAD, 0x74, 0xBE, 0x31, 0x92, 0x53, 0x97 }
};
static const GUID WV2_IID_ICoreWebView2Settings2 = {
	0xEE9A0F68, 0xF46C, 0x4E32, { 0xAC, 0x23, 0xEF, 0x8C, 0xAC, 0x22, 0x4D, 0x2A }
};
static const GUID WV2_IID_ICoreWebView2Environment10 = {
	0xEE0EB9DF, 0x6F12, 0x46CE, { 0xB5, 0x3F, 0x3F, 0x47, 0xB9, 0xC9, 0x28, 0xE0 }
};
static const GUID WV2_IID_ICoreWebView2EnvironmentOptions = {
	0x2FDE08A8, 0x1E9A, 0x4766, { 0x8C, 0x05, 0x95, 0xA9, 0xCE, 0xB9, 0xD1, 0xC5 }
};
static const GUID WV2_IID_ICoreWebView2Controller2 = {
	0xC979903E, 0xD4CA, 0x4228, { 0x92, 0xEB, 0x47, 0xEE, 0x3F, 0xA9, 0x6E, 0xAB }
};

enum {
	WV2_BDATA_FILE_SYSTEMS  = 1 << 0,
	WV2_BDATA_INDEXED_DB    = 1 << 1,
	WV2_BDATA_LOCAL_STORAGE = 1 << 2,
	WV2_BDATA_WEB_SQL       = 1 << 3,
	WV2_BDATA_CACHE_STORAGE = 1 << 4,
	WV2_BDATA_ALL_DOM       = 1 << 5,
	WV2_BDATA_COOKIES       = 1 << 6,
	WV2_BDATA_ALL_SITE      = 1 << 7,
	WV2_BDATA_DISK_CACHE    = 1 << 8
};

/* -------------------------------------------------------------------------
   Runtime WebView2 discovery (WebView2Loader.dll or Edge Runtime Registry)
   ------------------------------------------------------------------------- */

typedef HRESULT (STDAPICALLTYPE *pfn_CreateEnvWithOptions)(
	PCWSTR browserExecutableFolder, PCWSTR userDataFolder,
	void *envOptions, void *envCreatedHandler);

typedef HRESULT (STDAPICALLTYPE *pfn_CreateEnvInternal)(
	BOOL isRuntime, int runtimeType, PCWSTR userDataFolder,
	void *envOptions, void *envCreatedHandler);

static bool                     g_wv2_probed = false;
static bool                     g_wv2_ok = false;
static HMODULE                  g_wv2_dll = NULL;
static pfn_CreateEnvWithOptions g_wv2_create_loader = NULL;
static pfn_CreateEnvInternal    g_wv2_create_internal = NULL;
static wchar_t                  g_wv2_runtime_ver[128] = {0};

/* Cached environments by `(profile_dir, proxy)` so tabs share one WebView2 env,
   while switching proxy mid-session automatically isolates userDataFolder to
   avoid WebView2 ERROR_INVALID_STATE (0x8007139F). */
#define WV2_MAX_ENV_CACHE 16
static struct {
	char                     *env_key;
	char                     *profile_dir;
	ICoreWebView2Environment *env;
} g_env_cache[WV2_MAX_ENV_CACHE];
static int g_env_cache_count = 0;

static ICoreWebView2Environment *
wv2_env_cache_find (const char *env_key)
{
	const char *key = env_key ? env_key : "";
	for (int i = 0; i < g_env_cache_count; i++) {
		if (g_env_cache[i].env_key && strcmp(g_env_cache[i].env_key, key) == 0)
			return g_env_cache[i].env;
	}
	return NULL;
}

static bool
wv2_env_cache_has_profile_conflict (const char *profile_dir, const char *env_key)
{
	const char *pdir = profile_dir ? profile_dir : "";
	const char *key = env_key ? env_key : "";
	for (int i = 0; i < g_env_cache_count; i++) {
		if (g_env_cache[i].profile_dir
		    && strcmp(g_env_cache[i].profile_dir, pdir) == 0
		    && g_env_cache[i].env_key
		    && strcmp(g_env_cache[i].env_key, key) != 0)
			return true;
	}
	return false;
}

static void
wv2_env_cache_put (const char *env_key, const char *profile_dir, ICoreWebView2Environment *env)
{
	if (!env)
		return;
	const char *key = env_key ? env_key : "";
	const char *pdir = profile_dir ? profile_dir : "";
	if (wv2_env_cache_find(key) || g_env_cache_count >= WV2_MAX_ENV_CACHE)
		return;
	size_t kn = strlen(key) + 1;
	size_t pn = strlen(pdir) + 1;
	char *kcopy = malloc(kn);
	char *pcopy = malloc(pn);
	if (!kcopy || !pcopy) {
		free(kcopy);
		free(pcopy);
		return;
	}
	memcpy(kcopy, key, kn);
	memcpy(pcopy, pdir, pn);
	env->lpVtbl->AddRef(env);
	g_env_cache[g_env_cache_count].env_key = kcopy;
	g_env_cache[g_env_cache_count].profile_dir = pcopy;
	g_env_cache[g_env_cache_count].env = env;
	g_env_cache_count++;
}

static bool
wv2_try_embedded_from_key (HKEY root, const wchar_t *subkey)
{
	HKEY hkey = NULL;
	if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hkey) != ERROR_SUCCESS)
		return false;
	wchar_t loc[MAX_PATH] = {0};
	DWORD sz = sizeof loc;
	LONG r = RegQueryValueExW(hkey, L"location", NULL, NULL, (LPBYTE) loc, &sz);
	wchar_t ver[128] = {0};
	DWORD vsz = sizeof ver;
	LONG rv = RegQueryValueExW(hkey, L"pv", NULL, NULL, (LPBYTE) ver, &vsz);
	RegCloseKey(hkey);
	if (rv != ERROR_SUCCESS || !ver[0])
		return false;

	wchar_t dll_path[MAX_PATH * 2];
#if defined(_M_ARM64) || defined(__aarch64__)
	const wchar_t *arch = L"arm64";
#elif defined(_WIN64)
	const wchar_t *arch = L"x64";
#else
	const wchar_t *arch = L"x86";
#endif
	if (r == ERROR_SUCCESS && loc[0]) {
		swprintf(dll_path, MAX_PATH * 2,
		         L"%ls\\%ls\\EBWebView\\%ls\\EmbeddedBrowserWebView.dll",
		         loc, ver, arch);
	} else {
		wchar_t base[MAX_PATH] = {0};
		if (!GetEnvironmentVariableW(L"ProgramFiles(x86)", base, MAX_PATH))
			GetEnvironmentVariableW(L"ProgramFiles", base, MAX_PATH);
		swprintf(dll_path, MAX_PATH * 2,
		         L"%ls\\Microsoft\\EdgeWebView\\Application\\%ls\\EBWebView\\%ls\\EmbeddedBrowserWebView.dll",
		         base, ver, arch);
	}
	HMODULE h = LoadLibraryExW(dll_path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!h)
		return false;
	pfn_CreateEnvInternal fn = (pfn_CreateEnvInternal)
		(void *) GetProcAddress(h, "CreateWebViewEnvironmentWithOptionsInternal");
	if (!fn) {
		FreeLibrary(h);
		return false;
	}
	g_wv2_dll = h;
	g_wv2_create_internal = fn;
	wcsncpy(g_wv2_runtime_ver, ver, (sizeof(g_wv2_runtime_ver) / sizeof(wchar_t)) - 1);
	g_wv2_runtime_ver[(sizeof(g_wv2_runtime_ver) / sizeof(wchar_t)) - 1] = L'\0';
	return true;
}

static bool
wv2_ensure_loaded (void)
{
	if (g_wv2_probed)
		return g_wv2_ok;
	g_wv2_probed = true;

	HMODULE h = LoadLibraryW(L"WebView2Loader.dll");
	if (h) {
		pfn_CreateEnvWithOptions fn = (pfn_CreateEnvWithOptions)
			(void *) GetProcAddress(h, "CreateCoreWebView2EnvironmentWithOptions");
		if (fn) {
			g_wv2_dll = h;
			g_wv2_create_loader = fn;
			g_wv2_ok = true;
			return true;
		}
		FreeLibrary(h);
	}

	static const wchar_t *k_wow =
		L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
	static const wchar_t *k_nat =
		L"SOFTWARE\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
	if (wv2_try_embedded_from_key(HKEY_LOCAL_MACHINE, k_wow)
	    || wv2_try_embedded_from_key(HKEY_LOCAL_MACHINE, k_nat)
	    || wv2_try_embedded_from_key(HKEY_CURRENT_USER, k_nat)) {
		g_wv2_ok = true;
		return true;
	}
	return false;
}

/* -------------------------------------------------------------------------
   UTF-8 <-> UTF-16 helpers
   ------------------------------------------------------------------------- */

static wchar_t *
utf8_to_wide (const char *s)
{
	if (!s) s = "";
	int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
	if (n <= 0) return NULL;
	wchar_t *w = malloc((size_t) n * sizeof(wchar_t));
	if (!w) return NULL;
	MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
	return w;
}

static char *
wide_to_utf8 (const wchar_t *w)
{
	if (!w) w = L"";
	int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
	if (n <= 0) {
		char *e = malloc(1);
		if (e) e[0] = '\0';
		return e;
	}
	char *u = malloc((size_t) n);
	if (!u) return NULL;
	WideCharToMultiByte(CP_UTF8, 0, w, -1, u, n, NULL, NULL);
	return u;
}

static char *
wv2_strdup (const char *s)
{
	if (!s)
		return NULL;
	size_t n = strlen(s) + 1;
	char *out = malloc(n);
	if (out)
		memcpy(out, s, n);
	return out;
}

/* -------------------------------------------------------------------------
   Pending deferred requests & download trackers
   ------------------------------------------------------------------------- */

typedef enum {
	WV2_PEND_DLG  = 1,
	WV2_PEND_PERM = 2,
	WV2_PEND_AUTH = 3
} wv2_pend_kind_t;

typedef struct wv2_pending {
	int64_t             id;
	wv2_pend_kind_t     kind;
	int                 dlg_kind;
	void               *args;
	ICoreWebView2Deferral *deferral;
	struct wv2_pending *next;
} wv2_pending_t;

typedef struct wv2_download {
	int64_t                         id;
	egfx_wv_t                      *wv;
	ICoreWebView2DownloadOperation *op;
	char                           *url;
	char                           *filename;
	char                           *path;
	int64_t                         received;
	int64_t                         total;
	double                          last_emit_sec;
	bool                            canceled;
	wv2_handler_dl_t               *h_bytes;
	wv2_handler_dl_t               *h_state;
	struct wv2_download            *next;
} wv2_download_t;

typedef struct {
	const ICoreWebView2EnvironmentOptionsVtbl *lpVtbl;
	LONG    ref;
	wchar_t *additional_args;
} wv2_env_options_t;

static HRESULT STDMETHODCALLTYPE
env_opt_qi (ICoreWebView2EnvironmentOptions *self, REFIID riid, void **ppv)
{
	if (!ppv) return E_POINTER;
	if (IsEqualIID(riid, &IID_IUnknown)
	    || IsEqualIID(riid, &WV2_IID_ICoreWebView2EnvironmentOptions)) {
		*ppv = self;
		self->lpVtbl->AddRef(self);
		return S_OK;
	}
	*ppv = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE
env_opt_addref (ICoreWebView2EnvironmentOptions *self)
{
	return (ULONG) InterlockedIncrement(&((wv2_env_options_t *) self)->ref);
}

static ULONG STDMETHODCALLTYPE
env_opt_release (ICoreWebView2EnvironmentOptions *self)
{
	wv2_env_options_t *o = (wv2_env_options_t *) self;
	LONG r = InterlockedDecrement(&o->ref);
	if (r == 0) {
		free(o->additional_args);
		free(o);
	}
	return (ULONG) r;
}

static LPWSTR
wv2_cotask_dup_w (const wchar_t *s)
{
	if (!s) s = L"";
	size_t bytes = (wcslen(s) + 1) * sizeof(wchar_t);
	LPWSTR out = (LPWSTR) CoTaskMemAlloc(bytes);
	if (out)
		memcpy(out, s, bytes);
	return out;
}

static HRESULT STDMETHODCALLTYPE
env_opt_get_args (ICoreWebView2EnvironmentOptions *self, LPWSTR *val)
{
	if (!val) return E_POINTER;
	*val = wv2_cotask_dup_w(((wv2_env_options_t *) self)->additional_args);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE
env_opt_put_args (ICoreWebView2EnvironmentOptions *self, LPCWSTR val)
{
	wv2_env_options_t *o = (wv2_env_options_t *) self;
	free(o->additional_args);
	o->additional_args = NULL;
	if (val) {
		size_t n = wcslen(val) + 1;
		o->additional_args = malloc(n * sizeof(wchar_t));
		if (o->additional_args)
			memcpy(o->additional_args, val, n * sizeof(wchar_t));
	}
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE
env_opt_get_null (ICoreWebView2EnvironmentOptions *self, LPWSTR *val)
{
	(void) self;
	if (!val) return E_POINTER;
	*val = NULL;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE
env_opt_get_target_ver (ICoreWebView2EnvironmentOptions *self, LPWSTR *val)
{
	(void) self;
	if (!val) return E_POINTER;
	if (g_wv2_create_internal && g_wv2_runtime_ver[0])
		*val = wv2_cotask_dup_w(g_wv2_runtime_ver);
	else
		*val = NULL;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE
env_opt_put_noop (ICoreWebView2EnvironmentOptions *self, LPCWSTR val)
{
	(void) self; (void) val;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE
env_opt_get_sso (ICoreWebView2EnvironmentOptions *self, BOOL *val)
{
	(void) self;
	if (!val) return E_POINTER;
	*val = FALSE;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE
env_opt_put_sso (ICoreWebView2EnvironmentOptions *self, BOOL val)
{
	(void) self; (void) val;
	return S_OK;
}

static const ICoreWebView2EnvironmentOptionsVtbl g_env_opt_vtbl = {
	env_opt_qi, env_opt_addref, env_opt_release,
	env_opt_get_args, env_opt_put_args,
	env_opt_get_null, env_opt_put_noop,
	env_opt_get_target_ver, env_opt_put_noop,
	env_opt_get_sso, env_opt_put_sso
};

typedef struct {
	char **patterns;
	size_t pattern_count;
	char **unless_domains;
	size_t unless_count;
} wv2_ruleset_t;

static void
wv2_ruleset_clear (wv2_ruleset_t *rs)
{
	if (!rs) return;
	for (size_t i = 0; i < rs->pattern_count; i++)
		free(rs->patterns[i]);
	free(rs->patterns);
	for (size_t i = 0; i < rs->unless_count; i++)
		free(rs->unless_domains[i]);
	free(rs->unless_domains);
	memset(rs, 0, sizeof *rs);
}

static char *
wv2_extract_json_str (const char **pp)
{
	const char *p = *pp;
	while (*p && *p != '"') p++;
	if (*p != '"') return NULL;
	p++;
	size_t cap = 64, len = 0;
	char *out = malloc(cap);
	if (!out) return NULL;
	while (*p && *p != '"') {
		char c = *p++;
		if (c == '\\' && *p) {
			char n = *p++;
			if (n == '\\' || n == '"' || n == '/') c = n;
			else if (n == 'n') c = '\n';
			else if (n == 't') c = '\t';
			else c = n;
		}
		if (len + 2 >= cap) {
			cap *= 2;
			char *nb = realloc(out, cap);
			if (!nb) { free(out); return NULL; }
			out = nb;
		}
		out[len++] = (char) tolower((unsigned char) c);
	}
	if (*p == '"') p++;
	out[len] = '\0';
	*pp = p;
	return out;
}

static char *
wv2_normalize_filter_token (const char *raw)
{
	if (!raw || !raw[0]) return NULL;
	const char *s = raw;
	/* Strip WebKit Content Blocker anchor prefix ^https?://+([^:/]+\.)? */
	const char *prefix1 = "^https?://+([^:/]+\\.)?";
	const char *prefix2 = "^https?://([^/]+\\.)?";
	if (strncmp(s, prefix1, strlen(prefix1)) == 0)
		s += strlen(prefix1);
	else if (strncmp(s, prefix2, strlen(prefix2)) == 0)
		s += strlen(prefix2);
	else if (s[0] == '^')
		s++;
	size_t n = strlen(s);
	const char *suffix1 = "[:/?&#]";
	const char *suffix2 = "([/:?&#]|$)";
	if (n > strlen(suffix1) && strcmp(s + n - strlen(suffix1), suffix1) == 0)
		n -= strlen(suffix1);
	else if (n > strlen(suffix2) && strcmp(s + n - strlen(suffix2), suffix2) == 0)
		n -= strlen(suffix2);
	char *out = malloc(n + 1);
	if (!out) return NULL;
	size_t pos = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] == '\\' && i + 1 < n)
			out[pos++] = s[++i];
		else if (s[i] != '^' && s[i] != '$')
			out[pos++] = s[i];
	}
	out[pos] = '\0';
	if (pos < 2) { free(out); return NULL; }
	return out;
}

static void
wv2_ruleset_parse_json (wv2_ruleset_t *rs, const char *json)
{
	wv2_ruleset_clear(rs);
	if (!json || !json[0])
		return;
	size_t pcap = 0, ucap = 0;
	const char *p = json;
	while ((p = strstr(p, "\"url-filter\"")) != NULL) {
		p += 12;
		while (*p && *p != ':') p++;
		if (*p != ':') break;
		p++;
		char *raw = wv2_extract_json_str(&p);
		if (raw) {
			char *tok = wv2_normalize_filter_token(raw);
			free(raw);
			if (tok) {
				if (rs->pattern_count >= pcap) {
					size_t nc = pcap ? pcap * 2 : 32;
					char **arr = realloc(rs->patterns, nc * sizeof(char *));
					if (!arr) { free(tok); break; }
					rs->patterns = arr;
					pcap = nc;
				}
				rs->patterns[rs->pattern_count++] = tok;
			}
		}
	}
	const char *up = strstr(json, "\"unless-domain\"");
	if (up) {
		up = strchr(up, '[');
		if (up) {
			up++;
			while (*up && *up != ']') {
				while (*up && *up != '"' && *up != ']') up++;
				if (*up != '"') break;
				char *dom = wv2_extract_json_str(&up);
				if (dom) {
					const char *d = dom;
					while (*d == '*') d++;
					char *clean = wv2_strdup(d);
					free(dom);
					if (clean && clean[0]) {
						if (rs->unless_count >= ucap) {
							size_t nc = ucap ? ucap * 2 : 16;
							char **arr = realloc(rs->unless_domains, nc * sizeof(char *));
							if (!arr) { free(clean); break; }
							rs->unless_domains = arr;
							ucap = nc;
						}
						rs->unless_domains[rs->unless_count++] = clean;
					} else {
						free(clean);
					}
				}
			}
		}
	}
}

static bool
wv2_should_block_url (const wv2_ruleset_t *rs, const char *req_url, const char *page_url)
{
	if (!rs || rs->pattern_count == 0 || !req_url || !req_url[0])
		return false;
	/* Check page host allowlist (`unless-domain'). */
	if (rs->unless_count > 0 && page_url && page_url[0]) {
		char lp[512];
		size_t pn = strlen(page_url);
		if (pn >= sizeof lp) pn = sizeof(lp) - 1;
		for (size_t i = 0; i < pn; i++)
			lp[i] = (char) tolower((unsigned char) page_url[i]);
		lp[pn] = '\0';
		for (size_t i = 0; i < rs->unless_count; i++) {
			if (strstr(lp, rs->unless_domains[i]) != NULL)
				return false;
		}
	}
	size_t n = strlen(req_url);
	char *low = malloc(n + 1);
	if (!low) return false;
	for (size_t i = 0; i < n; i++)
		low[i] = (char) tolower((unsigned char) req_url[i]);
	low[n] = '\0';
	bool hit = false;
	for (size_t i = 0; i < rs->pattern_count; i++) {
		if (strstr(low, rs->patterns[i]) != NULL) {
			hit = true;
			break;
		}
	}
	free(low);
	return hit;
}

struct egfx_wv {
	egfx_wv_callbacks_t        cbs;
	void                      *cb_ctx;
	HWND                       hwnd;
	ICoreWebView2Environment  *env;
	ICoreWebView2Controller   *ctrl;
	ICoreWebView2Controller2  *ctrl2;
	ICoreWebView2             *view;
	ICoreWebView2_4           *view4;
	ICoreWebView2_8           *view8;
	ICoreWebView2_10          *view10;
	ICoreWebView2_13          *view13;
	ICoreWebView2Settings2    *settings2;
	char                      *profile_dir;
	char                      *env_key;
	char                      *download_dir;
	char                      *proxy;
	char                      *user_agent;
	char                      *default_ua;
	egfx_wv_scheme_policy_t    scheme_policy;
	char                      *pending_rules_json;
	char                      *pending_user_start_js;
	char                      *pending_user_end_js;
	char                      *pending_color_scheme;
	wchar_t                   *user_script_start_id;
	wchar_t                   *user_script_end_id;
	uint64_t                   user_scripts_gen;
	wv2_ruleset_t              ruleset;
	wchar_t                  **res_filters;
	size_t                     res_filter_count;
	bool                       ephemeral;
	bool                       env_retried_isolated;
	int64_t                    next_req_id;
	wv2_pending_t             *pending;
	wv2_download_t            *downloads;
	bool                       loading;
	bool                       allow_web_focus;
	bool                       focused;
	bool                       web_editable;
	bool                       web_has_selection;
	bool                       muted;
	bool                       playing_audio;
	bool                       pending_devtools;
	bool                       destroyed;
	int                        init_scripts_inflight;
	double                     pending_zoom;
	char                      *pending_url;
	char                      *pending_html;
	int                        last_w;
	int                        last_h;

	wv2_handler_env_t         *h_env;
	wv2_handler_ctrl_t        *h_ctrl;
	wv2_handler_ev_t          *h_evs[28];
	int                        h_ev_count;
	void                      *doc_pip;
	void                      *popups;
	int                        doc_pip_w;
	int                        doc_pip_h;
	bool                       doc_pip_armed;
	struct egfx_wv            *next_live;
};

typedef struct wv2_doc_pip wv2_doc_pip_t;
static void wv2_doc_pip_close (egfx_wv_t *wv);
static bool wv2_doc_pip_open (egfx_wv_t *wv, ICoreWebView2NewWindowRequestedEventArgs *ea);
typedef struct wv2_popup wv2_popup_t;
static void wv2_popups_close_all (egfx_wv_t *wv);
static bool wv2_popup_open (egfx_wv_t *wv, ICoreWebView2NewWindowRequestedEventArgs *ea,
                            int req_w, int req_h, const char *url);

static egfx_wv_t *g_wv2_live = NULL;

#define WV2_MAX_TARGETED_RES_FILTERS 256

static void
wv2_clear_resource_filters (egfx_wv_t *wv, bool detach_from_view)
{
	if (!wv)
		return;
	for (size_t i = 0; i < wv->res_filter_count; i++) {
		if (detach_from_view && wv->view && wv->res_filters[i])
			wv->view->lpVtbl->RemoveWebResourceRequestedFilter(wv->view, wv->res_filters[i], 0);
		free(wv->res_filters[i]);
	}
	free(wv->res_filters);
	wv->res_filters = NULL;
	wv->res_filter_count = 0;
}

static bool
wv2_is_plain_domain_token (const char *tok)
{
	if (!tok || !tok[0])
		return false;
	bool has_dot = false;
	for (const unsigned char *p = (const unsigned char *) tok; *p; p++) {
		unsigned char c = *p;
		if (c == '.') {
			has_dot = true;
		} else if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
			return false;
		}
	}
	return has_dot;
}

static void
wv2_sync_resource_filters (egfx_wv_t *wv)
{
	if (!wv || !wv->view)
		return;
	wv2_clear_resource_filters(wv, true);
	if (wv->ruleset.pattern_count == 0)
		return;

	/* Prefer targeted per-domain filters so normal subresources never cross
	   COM into Emacs's STA thread; fall back to "*" only for large/complex lists. */
	bool use_targeted = (wv->ruleset.pattern_count <= WV2_MAX_TARGETED_RES_FILTERS);
	if (use_targeted) {
		for (size_t i = 0; i < wv->ruleset.pattern_count; i++) {
			if (!wv2_is_plain_domain_token(wv->ruleset.patterns[i])) {
				use_targeted = false;
				break;
			}
		}
	}

	if (!use_targeted) {
		wchar_t *wild = utf8_to_wide("*");
		if (!wild)
			return;
		wchar_t **arr = malloc(sizeof(wchar_t *));
		if (!arr) {
			free(wild);
			return;
		}
		wv->view->lpVtbl->AddWebResourceRequestedFilter(wv->view, wild, 0);
		arr[0] = wild;
		wv->res_filters = arr;
		wv->res_filter_count = 1;
		return;
	}

	wchar_t **arr = calloc(wv->ruleset.pattern_count, sizeof(wchar_t *));
	if (!arr)
		return;
	size_t count = 0;
	for (size_t i = 0; i < wv->ruleset.pattern_count; i++) {
		const char *tok = wv->ruleset.patterns[i];
		size_t tlen = strlen(tok);
		char *pat = malloc(tlen + 3);
		if (!pat)
			continue;
		pat[0] = '*';
		memcpy(pat + 1, tok, tlen);
		pat[tlen + 1] = '*';
		pat[tlen + 2] = '\0';
		wchar_t *wpat = utf8_to_wide(pat);
		free(pat);
		if (!wpat)
			continue;
		wv->view->lpVtbl->AddWebResourceRequestedFilter(wv->view, wpat, 0);
		arr[count++] = wpat;
	}
	if (count == 0) {
		free(arr);
		return;
	}
	wv->res_filters = arr;
	wv->res_filter_count = count;
}

static bool
wv2_is_live (egfx_wv_t *wv)
{
	for (egfx_wv_t *it = g_wv2_live; it; it = it->next_live) {
		if (it == wv && !it->destroyed)
			return true;
	}
	return false;
}

static wv2_pending_t *
wv2_pending_add (egfx_wv_t *wv, wv2_pend_kind_t kind, void *args,
                 ICoreWebView2Deferral *def, int dlg_kind)
{
	wv2_pending_t *p = calloc(1, sizeof *p);
	if (!p)
		return NULL;
	p->id = ++wv->next_req_id;
	p->kind = kind;
	p->dlg_kind = dlg_kind;
	p->args = args;
	p->deferral = def;
	p->next = wv->pending;
	wv->pending = p;
	return p;
}

static wv2_pending_t *
wv2_pending_take (egfx_wv_t *wv, int64_t id, wv2_pend_kind_t kind)
{
	wv2_pending_t **pp = &wv->pending;
	while (*pp) {
		if ((*pp)->id == id && (*pp)->kind == kind) {
			wv2_pending_t *hit = *pp;
			*pp = hit->next;
			hit->next = NULL;
			return hit;
		}
		pp = &(*pp)->next;
	}
	return NULL;
}

static void
wv2_pending_release (wv2_pending_t *p, bool complete)
{
	if (!p)
		return;
	if (p->deferral) {
		if (complete)
			p->deferral->lpVtbl->Complete(p->deferral);
		p->deferral->lpVtbl->Release(p->deferral);
		p->deferral = NULL;
	}
	if (p->args) {
		((ICoreWebView2Deferral *) p->args)->lpVtbl->Release((ICoreWebView2Deferral *) p->args);
		p->args = NULL;
	}
	free(p);
}

static void
wv2_emit_nav_ex (egfx_wv_t *wv, const char *override_url)
{
	if (!wv || wv->destroyed || !wv->view || !wv->cbs.on_nav_changed)
		return;
	LPWSTR wurl = NULL;
	BOOL back = FALSE, fwd = FALSE;
	char *url = NULL;
	if (override_url && override_url[0]) {
		url = wv2_strdup(override_url);
	} else {
		wv->view->lpVtbl->get_Source(wv->view, &wurl);
		url = wide_to_utf8(wurl);
		if (wurl) CoTaskMemFree(wurl);
	}
	wv->view->lpVtbl->get_CanGoBack(wv->view, &back);
	wv->view->lpVtbl->get_CanGoForward(wv->view, &fwd);
	wv->cbs.on_nav_changed(
		wv->cb_ctx, url ? url : "", wv->loading,
		wv->loading ? 0.5 : 1.0, back != FALSE, fwd != FALSE);
	free(url);
}

static void
wv2_emit_nav (egfx_wv_t *wv)
{
	wv2_emit_nav_ex(wv, NULL);
}

static void
wv2_emit_audio (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->view8)
		return;
	BOOL mu = FALSE, pl = FALSE;
	wv->view8->lpVtbl->get_IsMuted(wv->view8, &mu);
	wv->view8->lpVtbl->get_IsDocumentPlayingAudio(wv->view8, &pl);
	bool bm = mu != FALSE;
	bool bp = pl != FALSE;
	if (bm != wv->muted || bp != wv->playing_audio) {
		wv->muted = bm;
		wv->playing_audio = bp;
		if (wv->cbs.on_audio_changed)
			wv->cbs.on_audio_changed(wv->cb_ctx, bp, bm);
	}
}

/* Generic COM handler helper */
typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(void *);
	ULONG   (STDMETHODCALLTYPE *Release)(void *);
	HRESULT (STDMETHODCALLTYPE *Invoke)(void *, void *, void *);
} wv2_generic_vtbl_t;

struct wv2_handler_ev {
	const wv2_generic_vtbl_t *lpVtbl;
	LONG                      ref;
	egfx_wv_t                *wv;
	int                       kind;
};

struct wv2_handler_env {
	const wv2_generic_vtbl_t *lpVtbl;
	LONG                      ref;
	egfx_wv_t                *wv;
};

struct wv2_handler_ctrl {
	const wv2_generic_vtbl_t *lpVtbl;
	LONG                      ref;
	egfx_wv_t                *wv;
};

struct wv2_handler_js {
	const wv2_generic_vtbl_t *lpVtbl;
	LONG                      ref;
	egfx_wv_t                *wv;
	int64_t                   req_id;
	bool                      is_find;
};

struct wv2_handler_dl {
	const wv2_generic_vtbl_t *lpVtbl;
	LONG                      ref;
	wv2_download_t           *dl;
	bool                      is_state;
};

enum {
	EV_NAV_START   = 1,
	EV_NAV_DONE    = 2,
	EV_SRC_CHG     = 3,
	EV_HIST_CHG    = 4,
	EV_TITLE_CHG   = 5,
	EV_NEW_WIN     = 6,
	EV_GOT_FOCUS   = 7,
	EV_LOST_FOC    = 8,
	EV_ACCEL_KEY   = 9,
	EV_WEB_MSG     = 10,
	EV_PROC_FAIL   = 11,
	EV_SCRIPT_DLG  = 12,
	EV_PERM_REQ    = 13,
	EV_DL_START    = 14,
	EV_MUTED_CHG   = 15,
	EV_AUDIO_CHG   = 16,
	EV_BASIC_AUTH  = 17,
	EV_WEB_RES_REQ = 18
};

static void
wv2_emit_title (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->view || !wv->cbs.on_title_changed)
		return;
	LPWSTR wt = NULL;
	if (FAILED(wv->view->lpVtbl->get_DocumentTitle(wv->view, &wt)))
		return;
	char *t = wide_to_utf8(wt);
	if (wt) CoTaskMemFree(wt);
	if (t) {
		wv->cbs.on_title_changed(wv->cb_ctx, t);
		free(t);
	}
}

static bool
wv2_focus_parent (egfx_wv_t *wv)
{
	if (!wv || !wv->hwnd)
		return false;
	HWND par = GetParent(wv->hwnd);
	if (!par)
		return false;
	DWORD cur_tid = GetCurrentThreadId();
	DWORD par_tid = GetWindowThreadProcessId(par, NULL);
	bool attached = false;
	if (par_tid && par_tid != cur_tid)
		attached = AttachThreadInput(cur_tid, par_tid, TRUE) != FALSE;
	HWND prev = SetFocus(par);
	if (attached)
		AttachThreadInput(cur_tid, par_tid, FALSE);
	if (wv->focused) {
		wv->focused = false;
		if (wv->cbs.on_focus_changed)
			wv->cbs.on_focus_changed(wv->cb_ctx, false);
	}
	return prev != NULL || GetFocus() == par || !wv->focused;
}

static bool
wv2_is_modifier_vk (UINT vk)
{
	switch (vk) {
	case VK_SHIFT: case VK_CONTROL: case VK_MENU:
	case VK_LSHIFT: case VK_RSHIFT: case VK_LCONTROL: case VK_RCONTROL:
	case VK_LMENU: case VK_RMENU: case VK_LWIN: case VK_RWIN:
	case VK_CAPITAL: case VK_NUMLOCK: case VK_SCROLL:
		return true;
	default:
		return false;
	}
}

static void
wv2_forward_key_to_parent (egfx_wv_t *wv, int kind, UINT vk, INT lp,
                           bool ctrl, bool alt, bool shift)
{
	if (!wv || !wv->hwnd)
		return;
	HWND par = GetParent(wv->hwnd);
	if (!par)
		return;
	DWORD cur_tid = GetCurrentThreadId();
	DWORD par_tid = GetWindowThreadProcessId(par, NULL);
	bool attached = false;
	if (par_tid && par_tid != cur_tid)
		attached = AttachThreadInput(cur_tid, par_tid, TRUE) != FALSE;
	BYTE ks[256];
	if (GetKeyboardState(ks)) {
		ks[VK_CONTROL]  = ctrl  ? 0x80 : 0x00;
		ks[VK_LCONTROL] = ctrl  ? 0x80 : 0x00;
		ks[VK_MENU]     = alt   ? 0x80 : 0x00;
		ks[VK_LMENU]    = alt   ? 0x80 : 0x00;
		ks[VK_SHIFT]    = shift ? 0x80 : 0x00;
		ks[VK_LSHIFT]   = shift ? 0x80 : 0x00;
		SetKeyboardState(ks);
	}
	SetFocus(par);
	UINT msg = (kind == 2) ? WM_SYSKEYDOWN : WM_KEYDOWN;
	PostMessageW(par, msg, (WPARAM) vk, (LPARAM) (intptr_t) lp);
	if (attached)
		AttachThreadInput(cur_tid, par_tid, FALSE);
	if (wv->focused) {
		wv->focused = false;
		if (wv->cbs.on_focus_changed)
			wv->cbs.on_focus_changed(wv->cb_ctx, false);
	}
}

static const GUID WV2_IID_IMarshal = {
	0x00000003, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 }
};
static const GUID WV2_IID_IStdMarshalInfo = {
	0x00000018, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 }
};
static const GUID WV2_IID_IExternalConnection = {
	0x00000019, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 }
};
static const GUID WV2_IID_IMarshal2 = {
	0x000001cf, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 }
};
static const GUID WV2_IID_IDispatch = {
	0x00020400, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 }
};
static const GUID WV2_IID_IInspectable = {
	0xAF86E2E0, 0xB12D, 0x4C6A, { 0x9C, 0x5A, 0xD7, 0xAA, 0x65, 0x10, 0x1E, 0x90 }
};
static const GUID WV2_IID_IAgileObject = {
	0x94EA2B94, 0xE9CC, 0x49E0, { 0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B, 0x90 }
};

static HRESULT STDMETHODCALLTYPE
gen_qi (void *self, REFIID riid, void **out)
{
	if (!out) return E_POINTER;
	if (!riid
	    || IsEqualGUID(riid, &WV2_IID_IMarshal)
	    || IsEqualGUID(riid, &WV2_IID_IStdMarshalInfo)
	    || IsEqualGUID(riid, &WV2_IID_IExternalConnection)
	    || IsEqualGUID(riid, &WV2_IID_IMarshal2)
	    || IsEqualGUID(riid, &WV2_IID_IDispatch)
	    || IsEqualGUID(riid, &WV2_IID_IInspectable)
	    || IsEqualGUID(riid, &WV2_IID_IAgileObject)) {
		*out = NULL;
		return E_NOINTERFACE;
	}
	*out = self;
	((wv2_handler_ev_t *) self)->lpVtbl->AddRef(self);
	return S_OK;
}

static ULONG STDMETHODCALLTYPE
gen_addref (void *self)
{
	return (ULONG) InterlockedIncrement(&((wv2_handler_ev_t *) self)->ref);
}

static ULONG STDMETHODCALLTYPE
gen_release (void *self)
{
	LONG r = InterlockedDecrement(&((wv2_handler_ev_t *) self)->ref);
	if (r == 0)
		free(self);
	return (ULONG) r;
}

static void
wv2_dl_emit (wv2_download_t *d, const char *state, const char *err)
{
	if (!d || !d->wv || d->wv->destroyed || !d->wv->cbs.on_download)
		return;
	d->wv->cbs.on_download(
		d->wv->cb_ctx, d->id, state,
		d->url ? d->url : "",
		d->filename ? d->filename : "",
		d->path ? d->path : "",
		d->received, d->total, err ? err : "");
}

static void
wv2_dl_unlink_and_free (wv2_download_t *d)
{
	if (!d)
		return;
	if (d->h_bytes) d->h_bytes->dl = NULL;
	if (d->h_state) d->h_state->dl = NULL;
	if (d->wv) {
		wv2_download_t **pp = &d->wv->downloads;
		while (*pp) {
			if (*pp == d) {
				*pp = d->next;
				break;
			}
			pp = &(*pp)->next;
		}
	}
	if (d->op) {
		d->op->lpVtbl->Release(d->op);
		d->op = NULL;
	}
	free(d->url);
	free(d->filename);
	free(d->path);
	free(d);
}

static HRESULT STDMETHODCALLTYPE
dl_invoke (void *self, void *sender, void *args)
{
	(void) sender; (void) args;
	wv2_handler_dl_t *h = (wv2_handler_dl_t *) self;
	wv2_download_t *d = h->dl;
	if (!d || !d->wv || d->wv->destroyed || !d->op)
		return S_OK;
	int64_t rcv = 0, tot = -1;
	d->op->lpVtbl->get_BytesReceived(d->op, &rcv);
	d->op->lpVtbl->get_TotalBytesToReceive(d->op, &tot);
	d->received = rcv;
	if (tot > 0)
		d->total = tot;

	if (!h->is_state) {
		double now = egfx_wv_now_sec();
		if (now - d->last_emit_sec >= 0.1 || (d->total > 0 && d->received >= d->total)) {
			d->last_emit_sec = now;
			wv2_dl_emit(d, "progress", "");
		}
		return S_OK;
	}

	/* COREWEBVIEW2_DOWNLOAD_STATE: 0=IN_PROGRESS, 1=INTERRUPTED, 2=COMPLETED */
	int st = 0;
	d->op->lpVtbl->get_State(d->op, &st);
	if (st == 2) {
		if (d->total <= 0 && d->received > 0)
			d->total = d->received;
		wv2_dl_emit(d, "completed", "");
		wv2_dl_unlink_and_free(d);
	} else if (st == 1) {
		int reason = 0;
		d->op->lpVtbl->get_InterruptReason(d->op, &reason);
		/* 29 = USER_CANCELED, 30 = USER_SHUTDOWN */
		bool is_cancel = d->canceled || reason == 29 || reason == 30;
		wv2_dl_emit(d, is_cancel ? "canceled" : "failed",
		            is_cancel ? "" : "Download interrupted");
		wv2_dl_unlink_and_free(d);
	}
	return S_OK;
}

static const wv2_generic_vtbl_t g_dl_vtbl = {
	gen_qi, gen_addref, gen_release, dl_invoke
};

static const char *
wv2_error_status_name (int status)
{
	switch (status) {
	case 1:  return "TLS certificate common name mismatch";
	case 2:  return "TLS certificate expired";
	case 3:  return "TLS client certificate error";
	case 4:  return "TLS certificate revoked";
	case 5:  return "Invalid TLS certificate";
	case 6:  return "Server unreachable";
	case 7:  return "Connection timed out";
	case 8:  return "Invalid HTTP response";
	case 9:  return "Connection aborted";
	case 10: return "Connection reset";
	case 11: return "Network disconnected";
	case 12: return "Cannot connect to server";
	case 13: return "Host name not resolved";
	case 15: return "Redirect failed";
	case 17: return "Valid authentication credentials required";
	case 18: return "Valid proxy authentication required";
	default: return "Navigation failed";
	}
}

static const char *
wv2_perm_kind_name (int pk)
{
	switch (pk) {
	case 1: return "microphone";
	case 2: return "camera";
	case 3: return "geolocation";
	case 4: return "notifications";
	case 6: return "clipboard";
	default: return "other";
	}
}

static HRESULT STDMETHODCALLTYPE
ev_invoke (void *self, void *sender, void *args)
{
	(void) sender;
	wv2_handler_ev_t *h = (wv2_handler_ev_t *) self;
	egfx_wv_t *wv = h->wv;
	if (!wv || wv->destroyed)
		return S_OK;
	switch (h->kind) {
	case EV_NAV_START: {
		wv->loading = true;
		wv->web_editable = false;
		wv->web_has_selection = false;
		char *target_uri = NULL;
		if (args) {
			ICoreWebView2NavigationStartingEventArgs *ea =
				(ICoreWebView2NavigationStartingEventArgs *) args;
			LPWSTR wuri = NULL;
			if (SUCCEEDED(ea->lpVtbl->get_Uri(ea, &wuri)) && wuri) {
				target_uri = wide_to_utf8(wuri);
				CoTaskMemFree(wuri);
			}
		}
		if (target_uri && target_uri[0])
			egfx_wv_set_color_scheme(
				wv, egfx_wv_scheme_policy_resolve(&wv->scheme_policy, target_uri));
		wv2_emit_nav_ex(wv, target_uri);
		free(target_uri);
		break;
	}
	case EV_NAV_DONE:
		wv->loading = false;
		wv2_emit_nav(wv);
		wv2_emit_title(wv);
		if (args && wv->cbs.on_load_error) {
			ICoreWebView2NavigationCompletedEventArgs *ea =
				(ICoreWebView2NavigationCompletedEventArgs *) args;
			BOOL ok = TRUE;
			int status = 0;
			ea->lpVtbl->get_IsSuccess(ea, &ok);
			ea->lpVtbl->get_WebErrorStatus(ea, &status);
			/* Ignore OPERATION_CANCELED (14) and UNKNOWN (0). */
			if (!ok && status != 0 && status != 14) {
				char *u = egfx_wv_copy_url(wv);
				bool is_tls = (status >= 1 && status <= 5);
				wv->cbs.on_load_error(wv->cb_ctx, u ? u : "", status,
				                      wv2_error_status_name(status),
				                      is_tls, false);
				free(u);
			}
		}
		break;
	case EV_SRC_CHG:
	case EV_HIST_CHG:
		wv2_emit_nav(wv);
		break;
	case EV_TITLE_CHG:
		wv2_emit_title(wv);
		break;
	case EV_PROC_FAIL:
		if (wv->cbs.on_load_error) {
			char *u = egfx_wv_copy_url(wv);
			wv->cbs.on_load_error(wv->cb_ctx, u ? u : "", -1,
			                      "Web content process failed", false, true);
			free(u);
		}
		break;
	case EV_NEW_WIN:
		if (args) {
			ICoreWebView2NewWindowRequestedEventArgs *ea =
				(ICoreWebView2NewWindowRequestedEventArgs *) args;
			if (wv->doc_pip_armed && wv->env) {
				wv->doc_pip_armed = false;
				if (wv2_doc_pip_open(wv, ea))
					break;
			}
			LPWSTR wu = NULL;
			char *u = NULL;
			if (SUCCEEDED(ea->lpVtbl->get_Uri(ea, &wu)) && wu) {
				u = wide_to_utf8(wu);
				CoTaskMemFree(wu);
			}
			bool has_size = false, has_pos = false, show_toolbar = true;
			int req_w = 0, req_h = 0;
			ICoreWebView2WindowFeatures *wf = NULL;
			if (SUCCEEDED(ea->lpVtbl->get_WindowFeatures(ea, &wf)) && wf) {
				BOOL b = FALSE;
				UINT32 v = 0;
				if (SUCCEEDED(wf->lpVtbl->get_HasSize(wf, &b)) && b) {
					has_size = true;
					if (SUCCEEDED(wf->lpVtbl->get_Width(wf, &v)) && v >= 200)
						req_w = (int) v;
					if (SUCCEEDED(wf->lpVtbl->get_Height(wf, &v)) && v >= 200)
						req_h = (int) v;
				}
				if (SUCCEEDED(wf->lpVtbl->get_HasPosition(wf, &b)) && b)
					has_pos = true;
				if (SUCCEEDED(wf->lpVtbl->get_ShouldDisplayToolbar(wf, &b)))
					show_toolbar = (b != FALSE);
				wf->lpVtbl->Release(wf);
			}
			if (wv->env && egfx_wv_should_open_popup(u, has_size, has_pos, show_toolbar, false)) {
				if (wv2_popup_open(wv, ea, req_w, req_h, u)) {
					free(u);
					break;
				}
			}
			if (u && u[0] && wv->cbs.on_new_window)
				wv->cbs.on_new_window(wv->cb_ctx, u);
			free(u);
			ea->lpVtbl->put_Handled(ea, TRUE);
		}
		break;
	case EV_GOT_FOCUS:
		if (!wv->allow_web_focus) {
			bool user_click = ((GetKeyState(VK_LBUTTON)
			                    | GetAsyncKeyState(VK_LBUTTON)
			                    | GetKeyState(VK_RBUTTON)
			                    | GetAsyncKeyState(VK_RBUTTON)
			                    | GetKeyState(VK_MBUTTON)
			                    | GetAsyncKeyState(VK_MBUTTON)) & 0x8000) != 0;
			if (user_click) {
				wv->allow_web_focus = true;
			} else {
				wv2_focus_parent(wv);
				break;
			}
		}
		if (!wv->focused) {
			wv->focused = true;
			if (wv->cbs.on_focus_changed)
				wv->cbs.on_focus_changed(wv->cb_ctx, true);
		}
		break;
	case EV_LOST_FOC:
		wv->allow_web_focus = false;
		wv->web_editable = false;
		wv->web_has_selection = false;
		if (wv->focused) {
			wv->focused = false;
			if (wv->cbs.on_focus_changed)
				wv->cbs.on_focus_changed(wv->cb_ctx, false);
		}
		break;
	case EV_WEB_MSG:
		if (args) {
			ICoreWebView2WebMessageReceivedEventArgs *ea =
				(ICoreWebView2WebMessageReceivedEventArgs *) args;
			LPWSTR ws = NULL;
			if (SUCCEEDED(ea->lpVtbl->TryGetWebMessageAsString(ea, &ws)) && ws) {
				char *u = wide_to_utf8(ws);
				CoTaskMemFree(ws);
				if (u) {
					egfx_wv_web_msg_t parsed;
					switch (egfx_wv_parse_web_message(u, &parsed)) {
					case EGFX_WV_MSG_FIND:
						if (wv->cbs.on_find_result)
							wv->cbs.on_find_result(wv->cb_ctx, parsed.as.find.found,
							                       parsed.as.find.total, parsed.as.find.active_index);
						break;
					case EGFX_WV_MSG_AUDIO:
						if (!wv->view8) {
							wv->playing_audio = parsed.as.audio.playing;
							if (parsed.as.audio.has_muted)
								wv->muted = parsed.as.audio.muted;
							if (wv->cbs.on_audio_changed)
								wv->cbs.on_audio_changed(wv->cb_ctx, wv->playing_audio, wv->muted);
						}
						break;
					case EGFX_WV_MSG_STATE:
						wv->web_editable = parsed.as.state.editable;
						wv->web_has_selection = parsed.as.state.selection;
						if (wv->cbs.on_web_message)
							wv->cbs.on_web_message(wv->cb_ctx, u);
						break;
					case EGFX_WV_MSG_CUSTOM:
						if (wv->cbs.on_web_message)
							wv->cbs.on_web_message(wv->cb_ctx, u);
						break;
					case EGFX_WV_MSG_CARET:
					case EGFX_WV_MSG_MALFORMED:
						break;
					}
					free(u);
				}
			}
		}
		break;
	case EV_SCRIPT_DLG:
		if (args) {
			ICoreWebView2ScriptDialogOpeningEventArgs *ea =
				(ICoreWebView2ScriptDialogOpeningEventArgs *) args;
			int dk = 0;
			ea->lpVtbl->get_Kind(ea, &dk);
			LPWSTR wmsg = NULL;
			ea->lpVtbl->get_Message(ea, &wmsg);
			char *msg = wide_to_utf8(wmsg);
			if (wmsg) CoTaskMemFree(wmsg);
			if (dk == 2 && msg && strncmp(msg, "__EGFX_DOC_PIP_ARM__:", 21) == 0) {
				int pw = 560, ph = 340, dis = 0;
				sscanf(msg + 21, "%d,%d,%d", &pw, &ph, &dis);
				(void) dis;
				if (pw < 260) pw = 260;
				if (pw > 1280) pw = 1280;
				if (ph < 160) ph = 160;
				if (ph > 900) ph = 900;
				wv->doc_pip_armed = true;
				wv->doc_pip_w = pw;
				wv->doc_pip_h = ph;
				ea->lpVtbl->put_ResultText(ea, L"ok");
				ea->lpVtbl->Accept(ea);
				free(msg);
				break;
			}
			if (wv->cbs.on_js_dialog) {
				ICoreWebView2Deferral *def = NULL;
				if (SUCCEEDED(ea->lpVtbl->GetDeferral(ea, &def)) && def) {
					LPWSTR wdef = NULL;
					ea->lpVtbl->get_DefaultText(ea, &wdef);
					char *dft = wide_to_utf8(wdef);
					if (wdef) CoTaskMemFree(wdef);
					ea->lpVtbl->AddRef(ea);
					wv2_pending_t *p = wv2_pending_add(wv, WV2_PEND_DLG, ea, def, dk);
					if (p) {
						const char *kstr = (dk == 1 || dk == 3) ? "confirm"
							: (dk == 2 ? "prompt" : "alert");
						wv->cbs.on_js_dialog(wv->cb_ctx, p->id, kstr,
						                     msg ? msg : "", dft ? dft : "");
					} else {
						def->lpVtbl->Complete(def);
						def->lpVtbl->Release(def);
						ea->lpVtbl->Release(ea);
					}
					free(dft);
				}
			}
			free(msg);
		}
		break;
	case EV_PERM_REQ:
		if (args && wv->cbs.on_permission_request) {
			ICoreWebView2PermissionRequestedEventArgs *ea =
				(ICoreWebView2PermissionRequestedEventArgs *) args;
			ICoreWebView2Deferral *def = NULL;
			if (SUCCEEDED(ea->lpVtbl->GetDeferral(ea, &def)) && def) {
				int pk = 0;
				ea->lpVtbl->get_PermissionKind(ea, &pk);
				LPWSTR wuri = NULL;
				ea->lpVtbl->get_Uri(ea, &wuri);
				char *uri = wide_to_utf8(wuri);
				if (wuri) CoTaskMemFree(wuri);
				ea->lpVtbl->AddRef(ea);
				wv2_pending_t *p = wv2_pending_add(wv, WV2_PEND_PERM, ea, def, pk);
				if (p) {
					wv->cbs.on_permission_request(
						wv->cb_ctx, p->id, uri ? uri : "", wv2_perm_kind_name(pk));
				} else {
					def->lpVtbl->Complete(def);
					def->lpVtbl->Release(def);
					ea->lpVtbl->Release(ea);
				}
				free(uri);
			}
		}
		break;
	case EV_BASIC_AUTH:
		if (args && wv->cbs.on_auth_request) {
			ICoreWebView2BasicAuthenticationRequestedEventArgs *ea =
				(ICoreWebView2BasicAuthenticationRequestedEventArgs *) args;
			ICoreWebView2Deferral *def = NULL;
			if (SUCCEEDED(ea->lpVtbl->GetDeferral(ea, &def)) && def) {
				LPWSTR wuri = NULL, wchal = NULL;
				ea->lpVtbl->get_Uri(ea, &wuri);
				ea->lpVtbl->get_Challenge(ea, &wchal);
				char *uri = wide_to_utf8(wuri);
				char *chal = wide_to_utf8(wchal);
				if (wuri) CoTaskMemFree(wuri);
				if (wchal) CoTaskMemFree(wchal);
				ea->lpVtbl->AddRef(ea);
				wv2_pending_t *p = wv2_pending_add(wv, WV2_PEND_AUTH, ea, def, 0);
				if (p) {
					wv->cbs.on_auth_request(wv->cb_ctx, p->id,
					                        uri ? uri : "", chal ? chal : "", false);
				} else {
					def->lpVtbl->Complete(def);
					def->lpVtbl->Release(def);
					ea->lpVtbl->Release(ea);
				}
				free(uri);
				free(chal);
			}
		}
		break;
	case EV_DL_START:
		if (args) {
			ICoreWebView2DownloadStartingEventArgs *ea =
				(ICoreWebView2DownloadStartingEventArgs *) args;
			ICoreWebView2DownloadOperation *op = NULL;
			if (SUCCEEDED(ea->lpVtbl->get_DownloadOperation(ea, &op)) && op) {
				LPWSTR wdef = NULL, wuri = NULL;
				ea->lpVtbl->get_ResultFilePath(ea, &wdef);
				op->lpVtbl->get_Uri(op, &wuri);
				char *def_path = wide_to_utf8(wdef);
				char *uri = wide_to_utf8(wuri);
				if (wdef) CoTaskMemFree(wdef);
				if (wuri) CoTaskMemFree(wuri);

				char *dest = egfx_wv_make_unique_path(
					wv->download_dir, (def_path && def_path[0]) ? def_path : "download");
				if (dest) {
					wchar_t *wdest = utf8_to_wide(dest);
					if (wdest) {
						ea->lpVtbl->put_ResultFilePath(ea, wdest);
						free(wdest);
					}
				}
				ea->lpVtbl->put_Handled(ea, TRUE);

				wv2_download_t *d = calloc(1, sizeof *d);
				if (d) {
					d->id = ++wv->next_req_id;
					d->wv = wv;
					d->op = op; /* takes ownership of ref from get_DownloadOperation */
					d->url = uri;
					d->path = dest ? dest : def_path;
					if (dest) free(def_path);
					const char *fn = d->path;
					for (const char *q = d->path; q && *q; q++) {
						if (*q == '\\' || *q == '/')
							fn = q + 1;
					}
					d->filename = wv2_strdup(fn ? fn : "download");
					int64_t tot = -1;
					op->lpVtbl->get_TotalBytesToReceive(op, &tot);
					d->total = tot > 0 ? tot : -1;
					d->last_emit_sec = egfx_wv_now_sec();
					d->next = wv->downloads;
					wv->downloads = d;

					EventRegistrationToken tok;
					wv2_handler_dl_t *hb = calloc(1, sizeof *hb);
					if (hb) {
						hb->lpVtbl = &g_dl_vtbl;
						hb->ref = 1;
						hb->dl = d;
						hb->is_state = false;
						d->h_bytes = hb;
						op->lpVtbl->add_BytesReceivedChanged(op, hb, &tok);
						hb->lpVtbl->Release(hb);
					}
					wv2_handler_dl_t *hs = calloc(1, sizeof *hs);
					if (hs) {
						hs->lpVtbl = &g_dl_vtbl;
						hs->ref = 1;
						hs->dl = d;
						hs->is_state = true;
						d->h_state = hs;
						op->lpVtbl->add_StateChanged(op, hs, &tok);
						hs->lpVtbl->Release(hs);
					}
					wv2_dl_emit(d, "started", "");
				} else {
					op->lpVtbl->Release(op);
					free(def_path);
					free(dest);
					free(uri);
				}
			}
		}
		break;
	case EV_MUTED_CHG:
	case EV_AUDIO_CHG:
		wv2_emit_audio(wv);
		break;
	case EV_WEB_RES_REQ:
		if (args && wv->ruleset.pattern_count > 0 && wv->env) {
			ICoreWebView2WebResourceRequestedEventArgs *ea =
				(ICoreWebView2WebResourceRequestedEventArgs *) args;
			ICoreWebView2WebResourceRequest *req = NULL;
			if (SUCCEEDED(ea->lpVtbl->get_Request(ea, &req)) && req) {
				LPWSTR wuri = NULL;
				req->lpVtbl->get_Uri(req, &wuri);
				char *uri = wide_to_utf8(wuri);
				if (wuri) CoTaskMemFree(wuri);
				char *page = (wv->ruleset.unless_count > 0) ? egfx_wv_copy_url(wv) : NULL;
				if (uri && wv2_should_block_url(&wv->ruleset, uri, page)) {
					void *resp = NULL;
					if (SUCCEEDED(wv->env->lpVtbl->CreateWebResourceResponse(
					                  wv->env, NULL, 403, L"Blocked", L"", &resp))
					    && resp) {
						ea->lpVtbl->put_Response(ea, resp);
						((ICoreWebView2Deferral *) resp)->lpVtbl->Release(
							(ICoreWebView2Deferral *) resp);
					}
				}
				free(page);
				free(uri);
				req->lpVtbl->Release(req);
			}
		}
		break;
	case EV_ACCEL_KEY:
		if (args) {
			ICoreWebView2AcceleratorKeyPressedEventArgs *ea =
				(ICoreWebView2AcceleratorKeyPressedEventArgs *) args;
			int kind = 0;
			UINT vk = 0;
			INT lp = 0;
			ea->lpVtbl->get_KeyEventKind(ea, &kind);
			ea->lpVtbl->get_VirtualKey(ea, &vk);
			ea->lpVtbl->get_KeyEventLParam(ea, &lp);
			if ((kind == 0 || kind == 2) && !wv2_is_modifier_vk(vk)) {
				bool ctrl  = ((GetKeyState(VK_CONTROL) | GetAsyncKeyState(VK_CONTROL)) & 0x8000) != 0;
				bool alt   = ((GetKeyState(VK_MENU)    | GetAsyncKeyState(VK_MENU))    & 0x8000) != 0
				             || (kind == 2);
				bool shift = ((GetKeyState(VK_SHIFT)   | GetAsyncKeyState(VK_SHIFT))   & 0x8000) != 0;
				bool win   = ((GetKeyState(VK_LWIN)    | GetAsyncKeyState(VK_LWIN)
				               | GetKeyState(VK_RWIN)  | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0;
				if (win)
					break;
				bool is_esc = (kind == 0 && vk == VK_ESCAPE && !ctrl && !alt && !shift);
				bool is_cg  = (kind == 0 && vk == 'G' && ctrl && !alt && !shift);
				if (is_esc || is_cg) {
					ea->lpVtbl->put_Handled(ea, TRUE);
					wv->allow_web_focus = false;
					egfx_wv_eval_js(wv, 0, egfx_wv_escape_active_js(is_esc));
					wv2_focus_parent(wv);
					break;
				}
				if (ctrl && alt)
					break;
				if (alt && !ctrl) {
					if (vk == VK_F4 || vk == VK_TAB || vk == VK_SPACE
					    || vk == VK_ESCAPE || vk == VK_RETURN)
						break;
					ea->lpVtbl->put_Handled(ea, TRUE);
					wv->allow_web_focus = false;
					wv2_forward_key_to_parent(wv, kind, vk, lp, false, true, shift);
					break;
				}
				if (ctrl && !alt) {
					bool keep_in_web = false;
					if (vk == 'C' && !shift)
						keep_in_web = wv->web_has_selection;
					else if (vk == 'X' && !shift)
						keep_in_web = wv->web_editable && wv->web_has_selection;
					else if ((vk == 'V' || vk == 'A') && !shift)
						keep_in_web = wv->web_editable;
					else if (vk == 'Z' || vk == 'Y')
						keep_in_web = wv->web_editable;
					else if (shift && (vk == 'I' || vk == 'J'))
						keep_in_web = true;
					if (!keep_in_web) {
						ea->lpVtbl->put_Handled(ea, TRUE);
						wv->allow_web_focus = false;
						wv2_forward_key_to_parent(wv, kind, vk, lp, true, false, shift);
					}
				}
			}
		}
		break;
	default:
		break;
	}
	return S_OK;
}

static const wv2_generic_vtbl_t g_ev_vtbl = {
	gen_qi, gen_addref, gen_release, ev_invoke
};

static wv2_handler_ev_t *
wv2_make_ev_handler (egfx_wv_t *wv, int kind)
{
	wv2_handler_ev_t *h = calloc(1, sizeof *h);
	if (!h) return NULL;
	h->lpVtbl = &g_ev_vtbl;
	h->ref = 1;
	h->wv = wv;
	h->kind = kind;
	return h;
}

static int
wv2_hex_val (char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static bool
wv2_parse_hex4 (const char *p, uint32_t *out)
{
	uint32_t v = 0;
	for (int i = 0; i < 4; i++) {
		int d = wv2_hex_val(p[i]);
		if (d < 0)
			return false;
		v = (v << 4) | (uint32_t) d;
	}
	*out = v;
	return true;
}

static size_t
wv2_encode_utf8 (uint32_t cp, char *dst)
{
	if (cp <= 0x7F) {
		dst[0] = (char) cp;
		return 1;
	}
	if (cp <= 0x7FF) {
		dst[0] = (char) (0xC0 | (cp >> 6));
		dst[1] = (char) (0x80 | (cp & 0x3F));
		return 2;
	}
	if (cp <= 0xFFFF) {
		dst[0] = (char) (0xE0 | (cp >> 12));
		dst[1] = (char) (0x80 | ((cp >> 6) & 0x3F));
		dst[2] = (char) (0x80 | (cp & 0x3F));
		return 3;
	}
	dst[0] = (char) (0xF0 | (cp >> 18));
	dst[1] = (char) (0x80 | ((cp >> 12) & 0x3F));
	dst[2] = (char) (0x80 | ((cp >> 6) & 0x3F));
	dst[3] = (char) (0x80 | (cp & 0x3F));
	return 4;
}

/* WebView2 ExecuteScript always returns a JSON-encoded literal (e.g., JS
   string `"abc"` arrives as `"\"abc\""`, undefined/null arrives as `"null"`).
   Unquote JSON string literals and normalize `"null"` -> `""` to match macOS
   WKWebView and Linux WebKitGTK `eval-js` semantics. */
static char *
wv2_decode_js_result (const char *raw)
{
	if (!raw)
		return NULL;
	if (strcmp(raw, "null") == 0 || strcmp(raw, "undefined") == 0) {
		char *empty = malloc(1);
		if (empty) empty[0] = '\0';
		return empty;
	}
	size_t len = strlen(raw);
	if (len < 2 || raw[0] != '"' || raw[len - 1] != '"')
		return NULL;
	char *out = malloc(len + 1);
	if (!out)
		return NULL;
	size_t o = 0;
	const char *p = raw + 1;
	const char *end = raw + len - 1;
	while (p < end) {
		char ch = *p++;
		if (ch == '"') {
			/* Premature unescaped quote -> not a single JSON string */
			free(out);
			return NULL;
		}
		if (ch != '\\') {
			out[o++] = ch;
			continue;
		}
		if (p >= end) {
			free(out);
			return NULL;
		}
		char esc = *p++;
		switch (esc) {
		case '"':  out[o++] = '"';  break;
		case '\\': out[o++] = '\\'; break;
		case '/':  out[o++] = '/';  break;
		case 'b':  out[o++] = '\b'; break;
		case 'f':  out[o++] = '\f'; break;
		case 'n':  out[o++] = '\n'; break;
		case 'r':  out[o++] = '\r'; break;
		case 't':  out[o++] = '\t'; break;
		case 'u': {
			uint32_t cp = 0;
			if (end - p < 4 || !wv2_parse_hex4(p, &cp)) {
				free(out);
				return NULL;
			}
			p += 4;
			if (cp >= 0xD800 && cp <= 0xDBFF && end - p >= 6
			    && p[0] == '\\' && p[1] == 'u') {
				uint32_t low = 0;
				if (wv2_parse_hex4(p + 2, &low)
				    && low >= 0xDC00 && low <= 0xDFFF) {
					p += 6;
					cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
				}
			}
			o += wv2_encode_utf8(cp, out + o);
			break;
		}
		default:
			free(out);
			return NULL;
		}
	}
	out[o] = '\0';
	return out;
}

static HRESULT STDMETHODCALLTYPE
js_invoke (void *self, void *hr_as_ptr, void *json_as_ptr)
{
	wv2_handler_js_t *h = (wv2_handler_js_t *) self;
	HRESULT hr = (HRESULT) (intptr_t) hr_as_ptr;
	LPCWSTR json = (LPCWSTR) json_as_ptr;
	egfx_wv_t *wv = h->wv;
	if (wv2_is_live(wv) && !wv->destroyed) {
		char *u = wide_to_utf8(json);
		if (h->is_find) {
			bool found = SUCCEEDED(hr) && u && strcmp(u, "true") == 0;
			if (wv->cbs.on_find_result)
				wv->cbs.on_find_result(wv->cb_ctx, found, found ? 1 : 0, found ? 1 : 0);
		} else if (h->req_id > 0 && wv->cbs.on_js_result) {
			char *decoded = SUCCEEDED(hr) ? wv2_decode_js_result(u) : NULL;
			wv->cbs.on_js_result(wv->cb_ctx, h->req_id, SUCCEEDED(hr),
			                     decoded ? decoded : (u ? u : ""));
			free(decoded);
		}
		free(u);
	}
	return S_OK;
}

static const wv2_generic_vtbl_t g_js_vtbl = {
	gen_qi, gen_addref, gen_release, js_invoke
};

/* --- Floating always-on-top Win32 Document Picture-in-Picture window --- */

typedef struct wv2_doc_pip_ctrl_h  wv2_doc_pip_ctrl_h_t;
typedef struct wv2_doc_pip_close_h wv2_doc_pip_close_h_t;

struct wv2_doc_pip {
	egfx_wv_t                *owner;
	HWND                      hwnd;
	ICoreWebView2Controller  *ctrl;
	ICoreWebView2            *view;
	wv2_doc_pip_ctrl_h_t     *h_ctrl;
	wv2_doc_pip_close_h_t    *h_close;
	bool                      closing;
};

struct wv2_doc_pip_ctrl_h {
	const wv2_generic_vtbl_t                  *lpVtbl;
	LONG                                       ref;
	wv2_doc_pip_t                             *dp;
	ICoreWebView2NewWindowRequestedEventArgs  *ea;
	ICoreWebView2Deferral                     *def;
};

struct wv2_doc_pip_close_h {
	const wv2_generic_vtbl_t *lpVtbl;
	LONG                      ref;
	wv2_doc_pip_t            *dp;
};

static bool g_doc_pip_cls_reg = false;

static void
wv2_doc_pip_destroy_now (wv2_doc_pip_t *dp)
{
	if (!dp)
		return;
	dp->closing = true;
	if (dp->owner && dp->owner->doc_pip == dp)
		dp->owner->doc_pip = NULL;
	dp->owner = NULL;
	if (dp->h_ctrl) {
		dp->h_ctrl->dp = NULL;
		dp->h_ctrl = NULL;
	}
	if (dp->h_close) {
		dp->h_close->dp = NULL;
		dp->h_close = NULL;
	}
	if (dp->view) {
		dp->view->lpVtbl->Stop(dp->view);
		dp->view->lpVtbl->Release(dp->view);
		dp->view = NULL;
	}
	if (dp->ctrl) {
		dp->ctrl->lpVtbl->Close(dp->ctrl);
		dp->ctrl->lpVtbl->Release(dp->ctrl);
		dp->ctrl = NULL;
	}
	if (dp->hwnd) {
		HWND h = dp->hwnd;
		dp->hwnd = NULL;
		KillTimer(h, 1);
		SetWindowLongPtrW(h, GWLP_USERDATA, 0);
		if (IsWindow(h))
			DestroyWindow(h);
	}
	free(dp);
}

static void
wv2_doc_pip_close (egfx_wv_t *wv)
{
	if (wv && wv->doc_pip)
		wv2_doc_pip_destroy_now((wv2_doc_pip_t *) wv->doc_pip);
}

static HRESULT STDMETHODCALLTYPE
doc_pip_close_invoke (void *self, void *sender, void *args)
{
	(void) sender; (void) args;
	wv2_doc_pip_close_h_t *h = (wv2_doc_pip_close_h_t *) self;
	if (h->dp)
		wv2_doc_pip_destroy_now(h->dp);
	return S_OK;
}

static const wv2_generic_vtbl_t g_doc_pip_close_vtbl = {
	gen_qi, gen_addref, gen_release, doc_pip_close_invoke
};

static HRESULT STDMETHODCALLTYPE
doc_pip_ctrl_invoke (void *self, void *hr_as_ptr, void *ctrl_ptr)
{
	wv2_doc_pip_ctrl_h_t *h = (wv2_doc_pip_ctrl_h_t *) self;
	HRESULT hr = (HRESULT) (intptr_t) hr_as_ptr;
	ICoreWebView2Controller *ctrl = (ICoreWebView2Controller *) ctrl_ptr;
	wv2_doc_pip_t *dp = h->dp;
	ICoreWebView2NewWindowRequestedEventArgs *ea = h->ea;
	ICoreWebView2Deferral *def = h->def;
	h->dp = NULL;
	h->ea = NULL;
	h->def = NULL;
	if (dp && dp->h_ctrl == h)
		dp->h_ctrl = NULL;

	if (dp && !dp->closing && dp->hwnd && IsWindow(dp->hwnd) && SUCCEEDED(hr) && ctrl) {
		dp->ctrl = ctrl;
		ctrl->lpVtbl->AddRef(ctrl);
		void *c2_out = NULL;
		if (SUCCEEDED(ctrl->lpVtbl->QueryInterface(
		                  ctrl, &WV2_IID_ICoreWebView2Controller2, &c2_out))
		    && c2_out) {
			ICoreWebView2Controller2 *c2 = (ICoreWebView2Controller2 *) c2_out;
			COREWEBVIEW2_COLOR dark_bg = { 255, 20, 22, 26 };
			c2->lpVtbl->put_DefaultBackgroundColor(c2, dark_bg);
			c2->lpVtbl->Release(c2);
		}
		ctrl->lpVtbl->get_CoreWebView2(ctrl, &dp->view);
		RECT rc = { 0, 0, 560, 340 };
		GetClientRect(dp->hwnd, &rc);
		ctrl->lpVtbl->put_Bounds(ctrl, rc);
		ctrl->lpVtbl->put_IsVisible(ctrl, TRUE);
		if (dp->view) {
			wv2_doc_pip_close_h_t *ch = calloc(1, sizeof *ch);
			if (ch) {
				ch->lpVtbl = &g_doc_pip_close_vtbl;
				ch->ref = 1;
				ch->dp = dp;
				dp->h_close = ch;
				EventRegistrationToken tok;
				dp->view->lpVtbl->add_WindowCloseRequested(dp->view, ch, &tok);
				ch->lpVtbl->Release(ch);
			}
			if (ea)
				ea->lpVtbl->put_NewWindow(ea, dp->view);
		}
		ShowWindow(dp->hwnd, SW_SHOWNOACTIVATE);
	} else if (dp) {
		wv2_doc_pip_destroy_now(dp);
	}

	if (ea) {
		ea->lpVtbl->put_Handled(ea, TRUE);
		ea->lpVtbl->Release(ea);
	}
	if (def) {
		def->lpVtbl->Complete(def);
		def->lpVtbl->Release(def);
	}
	return S_OK;
}

static const wv2_generic_vtbl_t g_doc_pip_ctrl_vtbl = {
	gen_qi, gen_addref, gen_release, doc_pip_ctrl_invoke
};

static LRESULT CALLBACK
wv2_doc_pip_wndproc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	wv2_doc_pip_t *dp = (wv2_doc_pip_t *) GetWindowLongPtrW(hwnd, GWLP_USERDATA);
	if (msg == WM_ERASEBKGND)
		return 1;
	if (msg == WM_SIZE && dp && dp->ctrl) {
		RECT rc;
		GetClientRect(hwnd, &rc);
		dp->ctrl->lpVtbl->put_Bounds(dp->ctrl, rc);
		return 0;
	}
	if (msg == WM_CLOSE && dp) {
		if (!dp->closing && dp->view) {
			dp->closing = true;
			SetTimer(hwnd, 1, 300, NULL);
			dp->view->lpVtbl->ExecuteScript(
				dp->view,
				L"(function(){try{window.dispatchEvent(new PageTransitionEvent('pagehide',{persisted:false}));}catch(e){}try{window.close();}catch(e){}})();",
				NULL);
			return 0;
		}
		wv2_doc_pip_destroy_now(dp);
		return 0;
	}
	if (msg == WM_TIMER && wp == 1 && dp) {
		wv2_doc_pip_destroy_now(dp);
		return 0;
	}
	if (msg == WM_NCDESTROY && dp) {
		dp->hwnd = NULL;
		wv2_doc_pip_destroy_now(dp);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool
wv2_doc_pip_open (egfx_wv_t *wv, ICoreWebView2NewWindowRequestedEventArgs *ea)
{
	if (!wv || !wv->env || !ea)
		return false;
	wv2_doc_pip_close(wv);

	HINSTANCE hinst = GetModuleHandleW(NULL);
	if (!g_doc_pip_cls_reg) {
		WNDCLASSEXW wc;
		memset(&wc, 0, sizeof wc);
		wc.cbSize = sizeof wc;
		wc.lpfnWndProc = wv2_doc_pip_wndproc;
		wc.hInstance = hinst;
		wc.hCursor = LoadCursorW(NULL, (LPCWSTR) (ULONG_PTR) 32512);
		wc.hbrBackground = NULL;
		wc.lpszClassName = L"EgfxDocPipClass";
		RegisterClassExW(&wc);
		g_doc_pip_cls_reg = true;
	}

	ICoreWebView2Deferral *def = NULL;
	if (FAILED(ea->lpVtbl->GetDeferral(ea, &def)) || !def)
		return false;

	int css_w = wv->doc_pip_w > 0 ? wv->doc_pip_w : 560;
	int css_h = wv->doc_pip_h > 0 ? wv->doc_pip_h : 340;
	UINT dpi = 96;
	HMODULE u32 = GetModuleHandleW(L"user32.dll");
	if (u32) {
		typedef UINT (WINAPI *get_dpi_fn)(HWND);
		get_dpi_fn gdw = (get_dpi_fn) (void *) GetProcAddress(u32, "GetDpiForWindow");
		if (gdw && wv->hwnd) {
			UINT d = gdw(wv->hwnd);
			if (d >= 96 && d <= 480)
				dpi = d;
		}
	}
	int cw = (int) (((long long) css_w * dpi + 48) / 96);
	int ch = (int) (((long long) css_h * dpi + 48) / 96);
	DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;
	DWORD exstyle = WS_EX_TOPMOST;
	RECT adj = { 0, 0, cw, ch };
	if (u32) {
		typedef BOOL (WINAPI *adj_dpi_fn)(LPRECT, DWORD, BOOL, DWORD, UINT);
		adj_dpi_fn adf = (adj_dpi_fn) (void *) GetProcAddress(u32, "AdjustWindowRectExForDpi");
		if (adf)
			adf(&adj, style, FALSE, exstyle, dpi);
		else
			AdjustWindowRectEx(&adj, style, FALSE, exstyle);
	} else {
		AdjustWindowRectEx(&adj, style, FALSE, exstyle);
	}
	int ww = adj.right - adj.left;
	int wh = adj.bottom - adj.top;

	RECT wa = { 0, 0, 1280, 800 };
	HMONITOR mon = MonitorFromWindow(wv->hwnd, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi;
	memset(&mi, 0, sizeof mi);
	mi.cbSize = sizeof mi;
	if (mon && GetMonitorInfoW(mon, &mi))
		wa = mi.rcWork;
	int margin = (int) ((24LL * dpi + 48) / 96);
	if (ww > (wa.right - wa.left) - margin)
		ww = (wa.right - wa.left) - margin;
	if (wh > (wa.bottom - wa.top) - margin)
		wh = (wa.bottom - wa.top) - margin;
	int px = wa.right - ww - margin;
	int py = wa.bottom - wh - margin;
	if (px < wa.left + 8) px = wa.left + 8;
	if (py < wa.top + 8) py = wa.top + 8;

	char title_u8[256] = "Picture in Picture";
	char *cur_url = egfx_wv_copy_url(wv);
	if (cur_url) {
		const char *hs = strstr(cur_url, "://");
		if (hs) {
			hs += 3;
			const char *he = strpbrk(hs, "/:?#");
			size_t hn = he ? (size_t) (he - hs) : strlen(hs);
			if (hn > 0 && hn < sizeof(title_u8)) {
				memcpy(title_u8, hs, hn);
				title_u8[hn] = '\0';
			}
		}
		free(cur_url);
	}
	wchar_t *wtitle = utf8_to_wide(title_u8);
	HWND phwnd = CreateWindowExW(exstyle, L"EgfxDocPipClass",
	                             wtitle ? wtitle : L"Picture in Picture",
	                             style, px, py, ww, wh,
	                             NULL, NULL, hinst, NULL);
	free(wtitle);
	if (!phwnd) {
		def->lpVtbl->Complete(def);
		def->lpVtbl->Release(def);
		return false;
	}
	/* Best-effort dark titlebar on Windows 10/11 via dwmapi.dll */
	HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
	if (dwm) {
		typedef HRESULT (WINAPI *dwm_set_attr_fn)(HWND, DWORD, LPCVOID, DWORD);
		dwm_set_attr_fn fn = (dwm_set_attr_fn) (void *) GetProcAddress(dwm, "DwmSetWindowAttribute");
		if (fn) {
			BOOL dark = TRUE;
			fn(phwnd, 20, &dark, sizeof dark);
		}
		FreeLibrary(dwm);
	}

	wv2_doc_pip_t *dp = calloc(1, sizeof *dp);
	wv2_doc_pip_ctrl_h_t *h = calloc(1, sizeof *h);
	if (!dp || !h) {
		free(dp);
		free(h);
		DestroyWindow(phwnd);
		def->lpVtbl->Complete(def);
		def->lpVtbl->Release(def);
		return false;
	}
	dp->owner = wv;
	dp->hwnd = phwnd;
	dp->h_ctrl = h;
	wv->doc_pip = dp;
	SetWindowLongPtrW(phwnd, GWLP_USERDATA, (LONG_PTR) dp);

	h->lpVtbl = &g_doc_pip_ctrl_vtbl;
	h->ref = 1;
	h->dp = dp;
	h->ea = ea;
	ea->lpVtbl->AddRef(ea);
	h->def = def;

	HRESULT hr = wv->env->lpVtbl->CreateCoreWebView2Controller(wv->env, phwnd, h);
	h->lpVtbl->Release(h);
	if (FAILED(hr)) {
		ea->lpVtbl->Release(ea);
		def->lpVtbl->Complete(def);
		def->lpVtbl->Release(def);
		wv2_doc_pip_destroy_now(dp);
		return false;
	}
	return true;
}

/* -------------------------------------------------------------------------
   Linked native popup windows (OAuth / SSO / script window.open preserving
   `window.opener', cookies, `postMessage', and `window.close()')
   ------------------------------------------------------------------------- */

typedef struct wv2_popup_ctrl_h wv2_popup_ctrl_h_t;
typedef struct wv2_popup_ev_h   wv2_popup_ev_h_t;

struct wv2_popup {
	egfx_wv_t                *owner;
	HWND                      hwnd;
	ICoreWebView2Controller  *ctrl;
	ICoreWebView2            *view;
	wv2_popup_ctrl_h_t       *h_ctrl;
	wv2_popup_ev_h_t         *h_close;
	wv2_popup_ev_h_t         *h_title;
	wv2_popup_ev_h_t         *h_newwin;
	bool                      closing;
	struct wv2_popup         *next;
};

struct wv2_popup_ctrl_h {
	const wv2_generic_vtbl_t                  *lpVtbl;
	LONG                                       ref;
	wv2_popup_t                               *pop;
	ICoreWebView2NewWindowRequestedEventArgs  *ea;
	ICoreWebView2Deferral                     *def;
};

struct wv2_popup_ev_h {
	const wv2_generic_vtbl_t *lpVtbl;
	LONG                      ref;
	wv2_popup_t              *pop;
	int                       kind; /* 1=close, 2=title, 3=newwin */
};

static bool g_popup_cls_reg = false;

static void
wv2_popup_destroy_now (wv2_popup_t *pop)
{
	if (!pop)
		return;
	pop->closing = true;
	if (pop->owner) {
		wv2_popup_t **pp = (wv2_popup_t **) &pop->owner->popups;
		while (*pp) {
			if (*pp == pop) {
				*pp = pop->next;
				break;
			}
			pp = &(*pp)->next;
		}
	}
	pop->owner = NULL;
	if (pop->h_ctrl)   { pop->h_ctrl->pop = NULL;   pop->h_ctrl = NULL; }
	if (pop->h_close)  { pop->h_close->pop = NULL;  pop->h_close = NULL; }
	if (pop->h_title)  { pop->h_title->pop = NULL;  pop->h_title = NULL; }
	if (pop->h_newwin) { pop->h_newwin->pop = NULL; pop->h_newwin = NULL; }
	if (pop->view) {
		pop->view->lpVtbl->Stop(pop->view);
		pop->view->lpVtbl->Release(pop->view);
		pop->view = NULL;
	}
	if (pop->ctrl) {
		pop->ctrl->lpVtbl->Close(pop->ctrl);
		pop->ctrl->lpVtbl->Release(pop->ctrl);
		pop->ctrl = NULL;
	}
	if (pop->hwnd) {
		HWND h = pop->hwnd;
		pop->hwnd = NULL;
		SetWindowLongPtrW(h, GWLP_USERDATA, 0);
		if (IsWindow(h))
			DestroyWindow(h);
	}
	free(pop);
}

static void
wv2_popups_close_all (egfx_wv_t *wv)
{
	if (!wv)
		return;
	while (wv->popups)
		wv2_popup_destroy_now((wv2_popup_t *) wv->popups);
}

static HRESULT STDMETHODCALLTYPE
popup_ev_invoke (void *self, void *sender, void *args)
{
	(void) sender;
	wv2_popup_ev_h_t *h = (wv2_popup_ev_h_t *) self;
	wv2_popup_t *pop = h->pop;
	if (!pop || pop->closing)
		return S_OK;
	if (h->kind == 1) {
		wv2_popup_destroy_now(pop);
	} else if (h->kind == 2 && pop->view && pop->hwnd && IsWindow(pop->hwnd)) {
		LPWSTR wt = NULL;
		if (SUCCEEDED(pop->view->lpVtbl->get_DocumentTitle(pop->view, &wt)) && wt) {
			if (wt[0])
				SetWindowTextW(pop->hwnd, wt);
			CoTaskMemFree(wt);
		}
	} else if (h->kind == 3 && args && pop->owner && !pop->owner->destroyed) {
		ICoreWebView2NewWindowRequestedEventArgs *ea =
			(ICoreWebView2NewWindowRequestedEventArgs *) args;
		LPWSTR wu = NULL;
		char *u = NULL;
		if (SUCCEEDED(ea->lpVtbl->get_Uri(ea, &wu)) && wu) {
			u = wide_to_utf8(wu);
			CoTaskMemFree(wu);
		}
		if (!wv2_popup_open(pop->owner, ea, 0, 0, u))
			ea->lpVtbl->put_Handled(ea, TRUE);
		free(u);
	}
	return S_OK;
}

static const wv2_generic_vtbl_t g_popup_ev_vtbl = {
	gen_qi, gen_addref, gen_release, popup_ev_invoke
};

static HRESULT STDMETHODCALLTYPE
popup_ctrl_invoke (void *self, void *hr_as_ptr, void *ctrl_ptr)
{
	wv2_popup_ctrl_h_t *h = (wv2_popup_ctrl_h_t *) self;
	HRESULT hr = (HRESULT) (intptr_t) hr_as_ptr;
	ICoreWebView2Controller *ctrl = (ICoreWebView2Controller *) ctrl_ptr;
	wv2_popup_t *pop = h->pop;
	ICoreWebView2NewWindowRequestedEventArgs *ea = h->ea;
	ICoreWebView2Deferral *def = h->def;
	h->pop = NULL;
	h->ea = NULL;
	h->def = NULL;
	if (pop && pop->h_ctrl == h)
		pop->h_ctrl = NULL;

	if (pop && !pop->closing && pop->hwnd && IsWindow(pop->hwnd) && SUCCEEDED(hr) && ctrl) {
		pop->ctrl = ctrl;
		ctrl->lpVtbl->AddRef(ctrl);
		ctrl->lpVtbl->get_CoreWebView2(ctrl, &pop->view);
		RECT rc = { 0, 0, 520, 660 };
		GetClientRect(pop->hwnd, &rc);
		ctrl->lpVtbl->put_Bounds(ctrl, rc);
		ctrl->lpVtbl->put_IsVisible(ctrl, TRUE);
		if (pop->view) {
			EventRegistrationToken tok;
			wv2_popup_ev_h_t *hc = calloc(1, sizeof *hc);
			if (hc) {
				hc->lpVtbl = &g_popup_ev_vtbl; hc->ref = 1; hc->pop = pop; hc->kind = 1;
				pop->h_close = hc;
				pop->view->lpVtbl->add_WindowCloseRequested(pop->view, hc, &tok);
				hc->lpVtbl->Release(hc);
			}
			wv2_popup_ev_h_t *ht = calloc(1, sizeof *ht);
			if (ht) {
				ht->lpVtbl = &g_popup_ev_vtbl; ht->ref = 1; ht->pop = pop; ht->kind = 2;
				pop->h_title = ht;
				pop->view->lpVtbl->add_DocumentTitleChanged(pop->view, ht, &tok);
				ht->lpVtbl->Release(ht);
			}
			wv2_popup_ev_h_t *hn = calloc(1, sizeof *hn);
			if (hn) {
				hn->lpVtbl = &g_popup_ev_vtbl; hn->ref = 1; hn->pop = pop; hn->kind = 3;
				pop->h_newwin = hn;
				pop->view->lpVtbl->add_NewWindowRequested(pop->view, hn, &tok);
				hn->lpVtbl->Release(hn);
			}
			if (ea)
				ea->lpVtbl->put_NewWindow(ea, pop->view);
		}
		ShowWindow(pop->hwnd, SW_SHOW);
		SetForegroundWindow(pop->hwnd);
	} else if (pop) {
		wv2_popup_destroy_now(pop);
	}

	if (ea) {
		ea->lpVtbl->put_Handled(ea, TRUE);
		ea->lpVtbl->Release(ea);
	}
	if (def) {
		def->lpVtbl->Complete(def);
		def->lpVtbl->Release(def);
	}
	return S_OK;
}

static const wv2_generic_vtbl_t g_popup_ctrl_vtbl = {
	gen_qi, gen_addref, gen_release, popup_ctrl_invoke
};

static LRESULT CALLBACK
wv2_popup_wndproc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	wv2_popup_t *pop = (wv2_popup_t *) GetWindowLongPtrW(hwnd, GWLP_USERDATA);
	if (msg == WM_ERASEBKGND)
		return 1;
	if (msg == WM_SIZE && pop && pop->ctrl) {
		RECT rc;
		GetClientRect(hwnd, &rc);
		pop->ctrl->lpVtbl->put_Bounds(pop->ctrl, rc);
		return 0;
	}
	if (msg == WM_CLOSE && pop) {
		wv2_popup_destroy_now(pop);
		return 0;
	}
	if (msg == WM_NCDESTROY && pop) {
		pop->hwnd = NULL;
		wv2_popup_destroy_now(pop);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool
wv2_popup_open (egfx_wv_t *wv, ICoreWebView2NewWindowRequestedEventArgs *ea,
                int req_w, int req_h, const char *url)
{
	if (!wv || !wv->env || !ea)
		return false;
	HINSTANCE hinst = GetModuleHandleW(NULL);
	if (!g_popup_cls_reg) {
		WNDCLASSEXW wc;
		memset(&wc, 0, sizeof wc);
		wc.cbSize = sizeof wc;
		wc.lpfnWndProc = wv2_popup_wndproc;
		wc.hInstance = hinst;
		wc.hCursor = LoadCursorW(NULL, (LPCWSTR) (ULONG_PTR) 32512);
		wc.hbrBackground = NULL;
		wc.lpszClassName = L"EgfxPopupClass";
		RegisterClassExW(&wc);
		g_popup_cls_reg = true;
	}

	ICoreWebView2Deferral *def = NULL;
	if (FAILED(ea->lpVtbl->GetDeferral(ea, &def)) || !def)
		return false;

	int css_w = (req_w >= 360 && req_w <= 1100) ? req_w : 520;
	int css_h = (req_h >= 400 && req_h <= 900)  ? req_h : 660;
	UINT dpi = 96;
	HMODULE u32 = GetModuleHandleW(L"user32.dll");
	if (u32) {
		typedef UINT (WINAPI *get_dpi_fn)(HWND);
		get_dpi_fn gdw = (get_dpi_fn) (void *) GetProcAddress(u32, "GetDpiForWindow");
		if (gdw && wv->hwnd) {
			UINT d = gdw(wv->hwnd);
			if (d >= 96 && d <= 480)
				dpi = d;
		}
	}
	int cw = (int) (((long long) css_w * dpi + 48) / 96);
	int ch = (int) (((long long) css_h * dpi + 48) / 96);
	DWORD style = WS_OVERLAPPEDWINDOW;
	RECT adj = { 0, 0, cw, ch };
	if (u32) {
		typedef BOOL (WINAPI *adj_dpi_fn)(LPRECT, DWORD, BOOL, DWORD, UINT);
		adj_dpi_fn adf = (adj_dpi_fn) (void *) GetProcAddress(u32, "AdjustWindowRectExForDpi");
		if (adf)
			adf(&adj, style, FALSE, 0, dpi);
		else
			AdjustWindowRectEx(&adj, style, FALSE, 0);
	} else {
		AdjustWindowRectEx(&adj, style, FALSE, 0);
	}
	int ww = adj.right - adj.left;
	int wh = adj.bottom - adj.top;

	RECT wa = { 0, 0, 1280, 800 };
	HMONITOR mon = MonitorFromWindow(wv->hwnd, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi;
	memset(&mi, 0, sizeof mi);
	mi.cbSize = sizeof mi;
	if (mon && GetMonitorInfoW(mon, &mi))
		wa = mi.rcWork;
	if (ww > (wa.right - wa.left) - 48) ww = (wa.right - wa.left) - 48;
	if (wh > (wa.bottom - wa.top) - 48) wh = (wa.bottom - wa.top) - 48;
	int px = wa.left + ((wa.right - wa.left) - ww) / 2;
	int py = wa.top  + ((wa.bottom - wa.top) - wh) / 2;

	wchar_t *wtitle = (url && url[0]) ? utf8_to_wide(url) : NULL;
	HWND phwnd = CreateWindowExW(0, L"EgfxPopupClass",
	                             wtitle ? wtitle : L"Sign in",
	                             style, px, py, ww, wh,
	                             NULL, NULL, hinst, NULL);
	free(wtitle);
	if (!phwnd) {
		def->lpVtbl->Complete(def);
		def->lpVtbl->Release(def);
		return false;
	}

	wv2_popup_t *pop = calloc(1, sizeof *pop);
	wv2_popup_ctrl_h_t *h = calloc(1, sizeof *h);
	if (!pop || !h) {
		free(pop);
		free(h);
		DestroyWindow(phwnd);
		def->lpVtbl->Complete(def);
		def->lpVtbl->Release(def);
		return false;
	}
	pop->owner = wv;
	pop->hwnd = phwnd;
	pop->h_ctrl = h;
	pop->next = (wv2_popup_t *) wv->popups;
	wv->popups = pop;
	SetWindowLongPtrW(phwnd, GWLP_USERDATA, (LONG_PTR) pop);

	h->lpVtbl = &g_popup_ctrl_vtbl;
	h->ref = 1;
	h->pop = pop;
	h->ea = ea;
	ea->lpVtbl->AddRef(ea);
	h->def = def;

	HRESULT hr = wv->env->lpVtbl->CreateCoreWebView2Controller(wv->env, phwnd, h);
	h->lpVtbl->Release(h);
	if (FAILED(hr)) {
		ea->lpVtbl->Release(ea);
		def->lpVtbl->Complete(def);
		def->lpVtbl->Release(def);
		wv2_popup_destroy_now(pop);
		return false;
	}
	return true;
}

static void wv2_flush_pending_nav (egfx_wv_t *wv);
static bool wv2_add_bootstrap_script (egfx_wv_t *wv, const char *utf8_js);
static bool wv2_set_user_scripts_ex (egfx_wv_t *wv, const char *start_js,
                                     const char *end_js, bool track_init);
static bool wv2_set_color_scheme_ex (egfx_wv_t *wv, const char *scheme,
                                     bool track_init);

static HRESULT STDMETHODCALLTYPE
ctrl_invoke (void *self, void *hr_as_ptr, void *ctrl_ptr)
{
	wv2_handler_ctrl_t *h = (wv2_handler_ctrl_t *) self;
	HRESULT hr = (HRESULT) (intptr_t) hr_as_ptr;
	ICoreWebView2Controller *ctrl = (ICoreWebView2Controller *) ctrl_ptr;
	egfx_wv_t *wv = h->wv;
	bool own_ref = (wv && wv->h_ctrl == h);
	if (own_ref)
		wv->h_ctrl = NULL;
	h->wv = NULL;
	if (!wv || wv->destroyed || FAILED(hr) || !ctrl) {
		if (own_ref)
			h->lpVtbl->Release(h);
		return S_OK;
	}

	wv->ctrl = ctrl;
	ctrl->lpVtbl->AddRef(ctrl);
	{
		void *c2_out = NULL;
		if (SUCCEEDED(ctrl->lpVtbl->QueryInterface(
		                  ctrl, &WV2_IID_ICoreWebView2Controller2, &c2_out))
		    && c2_out) {
			wv->ctrl2 = (ICoreWebView2Controller2 *) c2_out;
			if (wv->pending_color_scheme
			    && strcmp(wv->pending_color_scheme, "dark") == 0) {
				COREWEBVIEW2_COLOR dark_bg = { 255, 24, 26, 27 };
				wv->ctrl2->lpVtbl->put_DefaultBackgroundColor(wv->ctrl2, dark_bg);
			}
		}
	}
	ctrl->lpVtbl->get_CoreWebView2(ctrl, &wv->view);
	if (wv->view) {
		void *v13_out = NULL;
		if (SUCCEEDED(wv->view->lpVtbl->QueryInterface(
		                  wv->view, &WV2_IID_ICoreWebView2_13, &v13_out))
		    && v13_out) {
			wv->view13 = (ICoreWebView2_13 *) v13_out;
		}
	}

	RECT r = { 0, 0, wv->last_w > 0 ? wv->last_w : 640, wv->last_h > 0 ? wv->last_h : 480 };
	GetClientRect(wv->hwnd, &r);
	ctrl->lpVtbl->put_Bounds(ctrl, r);
	ctrl->lpVtbl->put_IsVisible(ctrl, TRUE);
	if (wv->pending_zoom > 0.0)
		ctrl->lpVtbl->put_ZoomFactor(ctrl, wv->pending_zoom);

	EventRegistrationToken tok;
#define WV2_REG(iface, method, kind)                                   \
	do {                                                           \
		wv2_handler_ev_t *_eh = wv2_make_ev_handler(wv, kind); \
		if (_eh) {                                             \
			HRESULT _rhr = (iface)->lpVtbl->method((iface), _eh, &tok); \
			if (SUCCEEDED(_rhr) && wv->h_ev_count < 28)    \
				wv->h_evs[wv->h_ev_count++] = _eh;     \
			else {                                         \
				_eh->wv = NULL;                        \
				_eh->lpVtbl->Release(_eh);             \
			}                                              \
		}                                                      \
	} while (0)

	WV2_REG(ctrl, add_GotFocus, EV_GOT_FOCUS);
	WV2_REG(ctrl, add_LostFocus, EV_LOST_FOC);
	WV2_REG(ctrl, add_AcceleratorKeyPressed, EV_ACCEL_KEY);

	if (wv->view) {
		ICoreWebView2Settings *settings = NULL;
		if (SUCCEEDED(wv->view->lpVtbl->get_Settings(wv->view, &settings)) && settings) {
			settings->lpVtbl->put_AreDefaultScriptDialogsEnabled(settings, FALSE);
			settings->lpVtbl->put_IsStatusBarEnabled(settings, FALSE);
			settings->lpVtbl->put_AreDevToolsEnabled(settings, TRUE);
			settings->lpVtbl->put_IsBuiltInErrorPageEnabled(settings, FALSE);
			void *s2_out = NULL;
			if (SUCCEEDED(settings->lpVtbl->QueryInterface(
			                  settings, &WV2_IID_ICoreWebView2Settings2, &s2_out))
			    && s2_out) {
				wv->settings2 = (ICoreWebView2Settings2 *) s2_out;
				LPWSTR def_ua = NULL;
				if (SUCCEEDED(wv->settings2->lpVtbl->get_UserAgent(wv->settings2, &def_ua))
				    && def_ua) {
					wv->default_ua = wide_to_utf8(def_ua);
					CoTaskMemFree(def_ua);
				}
				if (wv->user_agent && wv->user_agent[0]) {
					wchar_t *wua = utf8_to_wide(wv->user_agent);
					if (wua) {
						wv->settings2->lpVtbl->put_UserAgent(wv->settings2, wua);
						free(wua);
					}
				}
			}
			settings->lpVtbl->Release(settings);
		}

		WV2_REG(wv->view, add_NavigationStarting, EV_NAV_START);
		WV2_REG(wv->view, add_NavigationCompleted, EV_NAV_DONE);
		WV2_REG(wv->view, add_SourceChanged, EV_SRC_CHG);
		WV2_REG(wv->view, add_HistoryChanged, EV_HIST_CHG);
		WV2_REG(wv->view, add_DocumentTitleChanged, EV_TITLE_CHG);
		WV2_REG(wv->view, add_NewWindowRequested, EV_NEW_WIN);
		WV2_REG(wv->view, add_WebMessageReceived, EV_WEB_MSG);
		WV2_REG(wv->view, add_ProcessFailed, EV_PROC_FAIL);
		WV2_REG(wv->view, add_ScriptDialogOpening, EV_SCRIPT_DLG);
		WV2_REG(wv->view, add_PermissionRequested, EV_PERM_REQ);

		void *qi_out = NULL;
		if (SUCCEEDED(wv->view->lpVtbl->QueryInterface(wv->view, &WV2_IID_ICoreWebView2_4, &qi_out)) && qi_out) {
			wv->view4 = (ICoreWebView2_4 *) qi_out;
			WV2_REG(wv->view4, add_DownloadStarting, EV_DL_START);
		}
		qi_out = NULL;
		if (SUCCEEDED(wv->view->lpVtbl->QueryInterface(wv->view, &WV2_IID_ICoreWebView2_8, &qi_out)) && qi_out) {
			wv->view8 = (ICoreWebView2_8 *) qi_out;
			WV2_REG(wv->view8, add_IsMutedChanged, EV_MUTED_CHG);
			WV2_REG(wv->view8, add_IsDocumentPlayingAudioChanged, EV_AUDIO_CHG);
			if (wv->muted)
				wv->view8->lpVtbl->put_IsMuted(wv->view8, TRUE);
		}
		qi_out = NULL;
		if (SUCCEEDED(wv->view->lpVtbl->QueryInterface(wv->view, &WV2_IID_ICoreWebView2_10, &qi_out)) && qi_out) {
			wv->view10 = (ICoreWebView2_10 *) qi_out;
			WV2_REG(wv->view10, add_BasicAuthenticationRequested, EV_BASIC_AUTH);
		}
		WV2_REG(wv->view, add_WebResourceRequested, EV_WEB_RES_REQ);
		if (wv->pending_rules_json) {
			wv2_ruleset_parse_json(&wv->ruleset, wv->pending_rules_json);
			free(wv->pending_rules_json);
			wv->pending_rules_json = NULL;
			wv2_sync_resource_filters(wv);
		}

		/* Register document-start bootstrap + user scripts and defer the first
		   Navigate() until WebView2 confirms script registration so dark shield
		   and Dark Reader never race the very first navigation. */
		size_t full_len = 0;
		char *full = egfx_wv_build_bootstrap_js(&full_len);
		if (full) {
			const char *pre = "window.__egfxHasDocPip='override';\n";
			size_t plen = strlen(pre);
			char *comb = malloc(plen + full_len + 1);
			if (comb) {
				memcpy(comb, pre, plen);
				memcpy(comb + plen, full, full_len + 1);
				wv2_add_bootstrap_script(wv, comb);
				free(comb);
			}
			free(full);
		}
		if (wv->pending_color_scheme) {
			char *cs = wv->pending_color_scheme;
			wv->pending_color_scheme = NULL;
			wv2_set_color_scheme_ex(wv, cs, true);
			free(cs);
		}
		if (wv->pending_user_start_js || wv->pending_user_end_js) {
			char *ps = wv->pending_user_start_js;
			char *pe = wv->pending_user_end_js;
			wv->pending_user_start_js = NULL;
			wv->pending_user_end_js = NULL;
			wv2_set_user_scripts_ex(wv, ps, pe, true);
			free(ps);
			free(pe);
		}
		wv2_flush_pending_nav(wv);
		if (wv->pending_devtools) {
			wv->pending_devtools = false;
			wv->view->lpVtbl->OpenDevToolsWindow(wv->view);
		}
	}
#undef WV2_REG
	if (own_ref)
		h->lpVtbl->Release(h);
	return S_OK;
}

static const wv2_generic_vtbl_t g_ctrl_vtbl = {
	gen_qi, gen_addref, gen_release, ctrl_invoke
};

static bool
wv2_start_controller (egfx_wv_t *wv, ICoreWebView2Environment *env)
{
	wv->env = env;
	env->lpVtbl->AddRef(env);

	wv2_handler_ctrl_t *ch = calloc(1, sizeof *ch);
	if (!ch)
		return false;
	ch->lpVtbl = &g_ctrl_vtbl;
	ch->ref = 1;
	ch->wv = wv;
	if (wv->h_ctrl) {
		wv->h_ctrl->wv = NULL;
		wv->h_ctrl->lpVtbl->Release(wv->h_ctrl);
		wv->h_ctrl = NULL;
	}
	wv->h_ctrl = ch;
	HRESULT hr = E_FAIL;
	if (wv->ephemeral) {
		void *env10_out = NULL;
		if (SUCCEEDED(env->lpVtbl->QueryInterface(
		                  env, &WV2_IID_ICoreWebView2Environment10, &env10_out))
		    && env10_out) {
			ICoreWebView2Environment10 *env10 = (ICoreWebView2Environment10 *) env10_out;
			ICoreWebView2ControllerOptions *opts = NULL;
			if (SUCCEEDED(env10->lpVtbl->CreateCoreWebView2ControllerOptions(env10, &opts))
			    && opts) {
				opts->lpVtbl->put_IsInPrivateModeEnabled(opts, TRUE);
				hr = env10->lpVtbl->CreateCoreWebView2ControllerWithOptions(
					env10, wv->hwnd, opts, ch);
				opts->lpVtbl->Release(opts);
			}
			env10->lpVtbl->Release(env10);
		}
	}
	if (FAILED(hr))
		hr = env->lpVtbl->CreateCoreWebView2Controller(env, wv->hwnd, ch);
	if (FAILED(hr) && wv->h_ctrl == ch) {
		wv->h_ctrl = NULL;
		ch->wv = NULL;
		ch->lpVtbl->Release(ch);
	}
	return SUCCEEDED(hr);
}

static bool
wv2_format_proxy_arg (const char *raw_proxy, char *out, size_t cap)
{
	if (!raw_proxy || !out || cap < 32)
		return false;
	while (*raw_proxy && isspace((unsigned char) *raw_proxy))
		raw_proxy++;
	size_t len = strlen(raw_proxy);
	while (len > 0 && isspace((unsigned char) raw_proxy[len - 1]))
		len--;
	while (len > 0 && raw_proxy[len - 1] == '/')
		len--;
	if (len == 0)
		return false;
	if (len == 6 && strncmp(raw_proxy, "direct", 6) == 0) {
		snprintf(out, cap, "--no-proxy-server");
		return true;
	}
	char clean[512];
	if (len >= sizeof clean)
		len = sizeof(clean) - 1;
	size_t o = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char) raw_proxy[i];
		if (c < 0x21 || c == '"')
			continue;
		clean[o++] = (char) c;
	}
	clean[o] = '\0';
	if (o == 0)
		return false;
	if (strncmp(clean, "socks5h://", 10) == 0) {
		snprintf(out, cap,
		         "--proxy-server=socks5://%s --proxy-bypass-list=<-loopback>",
		         clean + 10);
	} else {
		snprintf(out, cap, "--proxy-server=%s", clean);
	}
	return true;
}

static char *
wv2_build_isolated_data_dir (const char *profile_dir, const char *proxy)
{
	char suffix[48];
	if (proxy && proxy[0]) {
		uint64_t h = egfx_wv_fnv1a_64(proxy);
		snprintf(suffix, sizeof suffix, "wv2-proxy-%016llx",
		         (unsigned long long) h);
	} else {
		snprintf(suffix, sizeof suffix, "wv2-direct");
	}
	if (profile_dir && profile_dir[0]) {
		size_t plen = strlen(profile_dir);
		while (plen > 0 && (profile_dir[plen - 1] == '\\' || profile_dir[plen - 1] == '/'))
			plen--;
		size_t cap = plen + strlen(suffix) + 4;
		char *buf = malloc(cap);
		if (!buf)
			return NULL;
		snprintf(buf, cap, "%.*s\\%s", (int) plen, profile_dir, suffix);
		return buf;
	}
	char tmp[MAX_PATH] = {0};
	DWORD n = GetTempPathA(MAX_PATH, tmp);
	if (n == 0 || n >= MAX_PATH)
		return NULL;
	while (n > 0 && (tmp[n - 1] == '\\' || tmp[n - 1] == '/'))
		n--;
	size_t cap = (size_t) n + strlen(suffix) + 16;
	char *buf = malloc(cap);
	if (!buf)
		return NULL;
	snprintf(buf, cap, "%.*s\\egfx-%s", (int) n, tmp, suffix);
	return buf;
}

static HRESULT wv2_launch_env (egfx_wv_t *wv, const char *data_dir, const char *proxy);

static HRESULT STDMETHODCALLTYPE
env_invoke (void *self, void *hr_as_ptr, void *env_ptr)
{
	wv2_handler_env_t *h = (wv2_handler_env_t *) self;
	HRESULT hr = (HRESULT) (intptr_t) hr_as_ptr;
	ICoreWebView2Environment *env = (ICoreWebView2Environment *) env_ptr;
	egfx_wv_t *wv = h->wv;
	bool own_ref = (wv && wv->h_env == h);
	if (own_ref)
		wv->h_env = NULL;
	h->wv = NULL;
	if (!wv || wv->destroyed) {
		if (own_ref)
			h->lpVtbl->Release(h);
		return S_OK;
	}
	if (FAILED(hr) || !env) {
		/* ERROR_INVALID_STATE (0x8007139F): userDataFolder already in use
		   with different browser arguments (e.g. another proxy or process).
		   Retry once with a proxy-scoped subfolder. */
		if (hr == (HRESULT) 0x8007139FL && !wv->env_retried_isolated) {
			wv->env_retried_isolated = true;
			char *iso = wv2_build_isolated_data_dir(wv->profile_dir, wv->proxy);
			if (iso) {
				HRESULT rhr = wv2_launch_env(wv, iso, wv->proxy);
				free(iso);
				if (SUCCEEDED(rhr)) {
					if (own_ref)
						h->lpVtbl->Release(h);
					return S_OK;
				}
				hr = rhr;
			}
		}
		if (wv->cbs.on_load_error) {
			char msg[320];
			if (wv->proxy && wv->proxy[0])
				snprintf(msg, sizeof msg,
				         "WebView2 environment failed with proxy \"%s\" (HRESULT 0x%08lX)",
				         wv->proxy, (unsigned long) hr);
			else
				snprintf(msg, sizeof msg,
				         "WebView2 environment initialization failed (HRESULT 0x%08lX)",
				         (unsigned long) hr);
			wv->cbs.on_load_error(wv->cb_ctx,
			                      wv->pending_url ? wv->pending_url : "",
			                      (int) hr, msg, false, false);
		}
		if (own_ref)
			h->lpVtbl->Release(h);
		return S_OK;
	}
	wv2_env_cache_put(wv->env_key ? wv->env_key : wv->profile_dir,
	                  wv->profile_dir, env);
	wv2_start_controller(wv, env);
	if (own_ref)
		h->lpVtbl->Release(h);
	return S_OK;
}

static const wv2_generic_vtbl_t g_env_vtbl = {
	gen_qi, gen_addref, gen_release, env_invoke
};

static HRESULT
wv2_launch_env (egfx_wv_t *wv, const char *data_dir, const char *proxy)
{
	wv2_handler_env_t *eh = calloc(1, sizeof *eh);
	if (!eh)
		return E_OUTOFMEMORY;
	eh->lpVtbl = &g_env_vtbl;
	eh->ref = 1;
	eh->wv = wv;
	if (wv->h_env) {
		wv->h_env->wv = NULL;
		wv->h_env->lpVtbl->Release(wv->h_env);
		wv->h_env = NULL;
	}
	wv->h_env = eh;

	wv2_env_options_t *env_opts = NULL;
	char arg_buf[600];
	if (wv2_format_proxy_arg(proxy, arg_buf, sizeof arg_buf)) {
		env_opts = calloc(1, sizeof *env_opts);
		if (env_opts) {
			env_opts->lpVtbl = &g_env_opt_vtbl;
			env_opts->ref = 1;
			env_opts->additional_args = utf8_to_wide(arg_buf);
		}
	}

	wchar_t *wprof = (data_dir && data_dir[0]) ? utf8_to_wide(data_dir) : NULL;
	HRESULT hr = E_FAIL;
	if (g_wv2_create_loader)
		hr = g_wv2_create_loader(NULL, wprof, env_opts, eh);
	else if (g_wv2_create_internal)
		hr = g_wv2_create_internal(TRUE, 0, wprof, env_opts, eh);
	free(wprof);
	if (env_opts)
		env_opts->lpVtbl->Release((ICoreWebView2EnvironmentOptions *) env_opts);
	if (FAILED(hr) && wv->h_env == eh) {
		wv->h_env = NULL;
		eh->wv = NULL;
		eh->lpVtbl->Release(eh);
	}
	return hr;
}

/* -------------------------------------------------------------------------
   Public C backend implementation
   ------------------------------------------------------------------------- */

bool
egfx_wv_backend_available (void)
{
	return wv2_ensure_loaded();
}

const char *
egfx_wv_backend_name (void)
{
	return wv2_ensure_loaded() ? "webview2" : "unsupported";
}

const char *
egfx_wv_capabilities (void)
{
	return wv2_ensure_loaded()
		? "web-message,downloads,load-error,auth,permission,js-dialog,audio,mute,counted-find,ephemeral,content-blocker,clear-data,clear-site-data,cookies,get-cookies,export-cookies,delete-profile-store,user-agent,proxy,user-scripts,color-scheme,print,pdf,screenshot,devtools"
		: "";
}

egfx_wv_t *
egfx_wv_create (const egfx_raw_window_handle_t *raw,
                const egfx_wv_config_t *cfg_in,
                const egfx_wv_callbacks_t *cbs,
                void *cb_ctx)
{
	if (!raw || raw->platform != EGFX_PLATFORM_WIN32 || !raw->handle.win32.hwnd)
		return NULL;
	if (!wv2_ensure_loaded())
		return NULL;

	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

	egfx_wv_t *wv = calloc(1, sizeof *wv);
	if (!wv)
		return NULL;
	if (cbs)
		wv->cbs = *cbs;
	wv->cb_ctx = cb_ctx;
	wv->hwnd = (HWND) raw->handle.win32.hwnd;
	const char *profile_dir = (cfg_in && cfg_in->profile_dir) ? cfg_in->profile_dir : "";
	const char *proxy = (cfg_in && cfg_in->proxy) ? cfg_in->proxy : "";
	wv->profile_dir = wv2_strdup(profile_dir);
	if (cfg_in && cfg_in->download_dir && cfg_in->download_dir[0])
		wv->download_dir = wv2_strdup(cfg_in->download_dir);
	if (cfg_in && cfg_in->user_agent && cfg_in->user_agent[0])
		wv->user_agent = wv2_strdup(cfg_in->user_agent);
	if (proxy[0])
		wv->proxy = wv2_strdup(proxy);
	egfx_wv_scheme_policy_init(&wv->scheme_policy);
	if (cfg_in) {
		const char *def = (cfg_in->color_scheme_default && cfg_in->color_scheme_default[0])
			? cfg_in->color_scheme_default : cfg_in->color_scheme;
		egfx_wv_scheme_policy_set(&wv->scheme_policy, def, cfg_in->color_scheme_overrides);
	}
	if (cfg_in && cfg_in->color_scheme && cfg_in->color_scheme[0])
		wv->pending_color_scheme = wv2_strdup(cfg_in->color_scheme);
	if (cfg_in)
		wv->ephemeral = cfg_in->ephemeral;

	size_t kcap = strlen(profile_dir) + strlen(proxy) + 4;
	wv->env_key = malloc(kcap);
	if (wv->env_key)
		snprintf(wv->env_key, kcap, "%s\n%s", profile_dir, proxy);

	ICoreWebView2Environment *cached = wv2_env_cache_find(wv->env_key ? wv->env_key : profile_dir);
	if (cached) {
		if (!wv2_start_controller(wv, cached)) {
			egfx_wv_scheme_policy_free(&wv->scheme_policy);
			free(wv->profile_dir);
			free(wv->env_key);
			free(wv->download_dir);
			free(wv->proxy);
			free(wv->user_agent);
			free(wv->pending_color_scheme);
			free(wv);
			return NULL;
		}
		wv->next_live = g_wv2_live;
		g_wv2_live = wv;
		return wv;
	}

	char *isolated_dir = NULL;
	const char *use_dir = profile_dir;
	if (wv2_env_cache_has_profile_conflict(profile_dir, wv->env_key ? wv->env_key : profile_dir)) {
		isolated_dir = wv2_build_isolated_data_dir(profile_dir, proxy);
		if (isolated_dir) {
			use_dir = isolated_dir;
			wv->env_retried_isolated = true;
		}
	}

	HRESULT hr = wv2_launch_env(wv, use_dir, proxy);
	if (FAILED(hr) && !wv->env_retried_isolated) {
		wv->env_retried_isolated = true;
		free(isolated_dir);
		isolated_dir = wv2_build_isolated_data_dir(profile_dir, proxy);
		if (isolated_dir)
			hr = wv2_launch_env(wv, isolated_dir, proxy);
	}
	free(isolated_dir);

	if (FAILED(hr)) {
		wv->destroyed = true;
		egfx_wv_scheme_policy_free(&wv->scheme_policy);
		free(wv->profile_dir);
		free(wv->env_key);
		free(wv->download_dir);
		free(wv->proxy);
		free(wv->user_agent);
		free(wv->pending_color_scheme);
		free(wv);
		return NULL;
	}
	wv->next_live = g_wv2_live;
	g_wv2_live = wv;
	return wv;
}

void
egfx_wv_resize (egfx_wv_t *wv, int phys_w, int phys_h, double scale)
{
	(void) scale;
	if (!wv || wv->destroyed)
		return;
	wv->last_w = phys_w;
	wv->last_h = phys_h;
	if (wv->ctrl) {
		RECT r = { 0, 0, phys_w > 0 ? phys_w : 1, phys_h > 0 ? phys_h : 1 };
		wv->ctrl->lpVtbl->put_Bounds(wv->ctrl, r);
		wv->ctrl->lpVtbl->NotifyParentWindowPositionChanged(wv->ctrl);
	}
}

void
egfx_wv_destroy (egfx_wv_t *wv)
{
	if (!wv)
		return;
	wv->destroyed = true;
	wv2_doc_pip_close(wv);
	wv2_popups_close_all(wv);
	egfx_wv_t **lp = &g_wv2_live;
	while (*lp) {
		if (*lp == wv) { *lp = wv->next_live; break; }
		lp = &(*lp)->next_live;
	}
	if (wv->h_env) {
		wv->h_env->wv = NULL;
		wv->h_env->lpVtbl->Release(wv->h_env);
		wv->h_env = NULL;
	}
	if (wv->h_ctrl) {
		wv->h_ctrl->wv = NULL;
		wv->h_ctrl->lpVtbl->Release(wv->h_ctrl);
		wv->h_ctrl = NULL;
	}
	for (int i = 0; i < wv->h_ev_count; i++) {
		if (wv->h_evs[i]) {
			wv->h_evs[i]->wv = NULL;
			wv->h_evs[i]->lpVtbl->Release(wv->h_evs[i]);
			wv->h_evs[i] = NULL;
		}
	}
	wv->h_ev_count = 0;
	while (wv->pending) {
		wv2_pending_t *p = wv->pending;
		wv->pending = p->next;
		wv2_pending_release(p, true);
	}
	while (wv->downloads) {
		wv2_download_t *d = wv->downloads;
		if (d->op)
			d->op->lpVtbl->Cancel(d->op);
		wv2_dl_unlink_and_free(d);
	}
	if (wv->settings2) { wv->settings2->lpVtbl->Release(wv->settings2); wv->settings2 = NULL; }
	if (wv->view13)    { wv->view13->lpVtbl->Release(wv->view13);       wv->view13 = NULL; }
	if (wv->view10)    { wv->view10->lpVtbl->Release(wv->view10);       wv->view10 = NULL; }
	if (wv->view8)     { wv->view8->lpVtbl->Release(wv->view8);         wv->view8 = NULL; }
	if (wv->view4)     { wv->view4->lpVtbl->Release(wv->view4);         wv->view4 = NULL; }
	if (wv->view) {
		wv->view->lpVtbl->Stop(wv->view);
		wv->view->lpVtbl->Release(wv->view);
		wv->view = NULL;
	}
	if (wv->ctrl2) {
		wv->ctrl2->lpVtbl->Release(wv->ctrl2);
		wv->ctrl2 = NULL;
	}
	if (wv->ctrl) {
		wv->ctrl->lpVtbl->Close(wv->ctrl);
		wv->ctrl->lpVtbl->Release(wv->ctrl);
		wv->ctrl = NULL;
	}
	if (wv->env) {
		wv->env->lpVtbl->Release(wv->env);
		wv->env = NULL;
	}
	wv2_clear_resource_filters(wv, false);
	wv2_ruleset_clear(&wv->ruleset);
	egfx_wv_scheme_policy_free(&wv->scheme_policy);
	free(wv->profile_dir);
	free(wv->env_key);
	free(wv->download_dir);
	free(wv->proxy);
	free(wv->user_agent);
	free(wv->default_ua);
	free(wv->pending_rules_json);
	free(wv->pending_user_start_js);
	free(wv->pending_user_end_js);
	free(wv->pending_color_scheme);
	free(wv->user_script_start_id);
	free(wv->user_script_end_id);
	free(wv->pending_url);
	free(wv->pending_html);
	free(wv);
}

bool
egfx_wv_load_url (egfx_wv_t *wv, const char *url)
{
	if (!wv || wv->destroyed || !url || !url[0])
		return false;
	egfx_wv_set_color_scheme(wv, egfx_wv_scheme_policy_resolve(&wv->scheme_policy, url));
	if (!wv->view || wv->init_scripts_inflight > 0) {
		free(wv->pending_url);
		wv->pending_url = wv2_strdup(url);
		return true;
	}
	wchar_t *w = utf8_to_wide(url);
	if (!w) return false;
	HRESULT hr = wv->view->lpVtbl->Navigate(wv->view, w);
	free(w);
	return SUCCEEDED(hr);
}

bool
egfx_wv_load_html (egfx_wv_t *wv, const char *html, const char *base_url)
{
	(void) base_url;
	if (!wv || wv->destroyed || !html)
		return false;
	if (!wv->view || wv->init_scripts_inflight > 0) {
		free(wv->pending_html);
		wv->pending_html = wv2_strdup(html);
		return true;
	}
	wchar_t *w = utf8_to_wide(html);
	if (!w) return false;
	HRESULT hr = wv->view->lpVtbl->NavigateToString(wv->view, w);
	free(w);
	return SUCCEEDED(hr);
}

bool egfx_wv_go_back (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->view) return false;
	return SUCCEEDED(wv->view->lpVtbl->GoBack(wv->view));
}

bool egfx_wv_go_forward (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->view) return false;
	return SUCCEEDED(wv->view->lpVtbl->GoForward(wv->view));
}

bool egfx_wv_reload (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->view) return false;
	return SUCCEEDED(wv->view->lpVtbl->Reload(wv->view));
}

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(void *);
	ULONG   (STDMETHODCALLTYPE *Release)(void *);
	HRESULT (STDMETHODCALLTYPE *Invoke)(void *, HRESULT);
} wv2_clear_reload_vtbl_t;

typedef struct {
	const wv2_clear_reload_vtbl_t *lpVtbl;
	LONG                           ref;
	egfx_wv_t                     *wv;
} wv2_handler_clear_reload_t;

static HRESULT STDMETHODCALLTYPE
wv2_clear_reload_invoke (void *self, HRESULT hr)
{
	(void) hr;
	wv2_handler_clear_reload_t *h = (wv2_handler_clear_reload_t *) self;
	egfx_wv_t *wv = h->wv;
	if (wv2_is_live(wv) && wv->view)
		wv->view->lpVtbl->Reload(wv->view);
	return S_OK;
}

static const wv2_clear_reload_vtbl_t g_clear_reload_vtbl = {
	gen_qi, gen_addref, gen_release, wv2_clear_reload_invoke
};

bool egfx_wv_reload_bypass_cache (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->view) return false;
	if (wv->view13) {
		ICoreWebView2Profile *prof = NULL;
		if (SUCCEEDED(wv->view13->lpVtbl->get_Profile(wv->view13, &prof)) && prof) {
			void *p2_out = NULL;
			HRESULT qi_hr = prof->lpVtbl->QueryInterface(
				prof, &WV2_IID_ICoreWebView2Profile2, &p2_out);
			prof->lpVtbl->Release(prof);
			if (SUCCEEDED(qi_hr) && p2_out) {
				ICoreWebView2Profile2 *prof2 = (ICoreWebView2Profile2 *) p2_out;
				wv2_handler_clear_reload_t *h = calloc(1, sizeof *h);
				if (h) {
					h->lpVtbl = &g_clear_reload_vtbl;
					h->ref = 1;
					h->wv = wv;
					uint32_t kinds = WV2_BDATA_DISK_CACHE | WV2_BDATA_CACHE_STORAGE;
					HRESULT hr = prof2->lpVtbl->ClearBrowsingData(prof2, kinds, h);
					h->lpVtbl->Release(h);
					prof2->lpVtbl->Release(prof2);
					if (SUCCEEDED(hr))
						return true;
					return SUCCEEDED(wv->view->lpVtbl->Reload(wv->view));
				}
				prof2->lpVtbl->Release(prof2);
			}
		}
	}
	return SUCCEEDED(wv->view->lpVtbl->Reload(wv->view));
}

bool egfx_wv_stop (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->view) return false;
	return SUCCEEDED(wv->view->lpVtbl->Stop(wv->view));
}

/* Native wheel injection is macOS-only; callers fall back to JavaScript.  */
bool egfx_wv_scroll_wheel (egfx_wv_t *wv, double dx, double dy, bool page,
                           double x, double y)
{
	(void) wv; (void) dx; (void) dy; (void) page; (void) x; (void) y;
	return false;
}

bool egfx_wv_set_zoom (egfx_wv_t *wv, double zoom)
{
	if (!wv || wv->destroyed) return false;
	if (zoom < 0.25) zoom = 0.25;
	if (zoom > 5.0)  zoom = 5.0;
	wv->pending_zoom = zoom;
	if (!wv->ctrl) return true;
	return SUCCEEDED(wv->ctrl->lpVtbl->put_ZoomFactor(wv->ctrl, zoom));
}

static bool
wv2_exec_js_internal (egfx_wv_t *wv, int64_t req_id, const char *script, bool is_find)
{
	if (!wv || wv->destroyed || !wv->view || !script)
		return false;
	wchar_t *w = utf8_to_wide(script);
	if (!w) return false;
	wv2_handler_js_t *h = calloc(1, sizeof *h);
	if (!h) { free(w); return false; }
	h->lpVtbl = &g_js_vtbl;
	h->ref = 1;
	h->wv = wv;
	h->req_id = req_id;
	h->is_find = is_find;
	HRESULT hr = wv->view->lpVtbl->ExecuteScript(wv->view, w, h);
	h->lpVtbl->Release(h);
	free(w);
	return SUCCEEDED(hr);
}

bool egfx_wv_eval_js (egfx_wv_t *wv, int64_t req_id, const char *script)
{
	return wv2_exec_js_internal(wv, req_id, script, false);
}

bool egfx_wv_find (egfx_wv_t *wv, const char *query, bool backward, bool case_sensitive)
{
	if (!wv || wv->destroyed || !wv->view || !query)
		return false;
	if (!query[0])
		return egfx_wv_find_clear(wv);
	char *js = egfx_wv_build_find_js(query, backward, case_sensitive);
	if (!js)
		return false;
	bool ok = wv2_exec_js_internal(wv, 0, js, false);
	free(js);
	return ok;
}

bool egfx_wv_find_clear (egfx_wv_t *wv)
{
	return wv2_exec_js_internal(wv, 0, egfx_wv_find_clear_js(), false);
}

bool egfx_wv_focus (egfx_wv_t *wv, bool focus_web)
{
	if (!wv || wv->destroyed) return false;
	wv->allow_web_focus = focus_web;
	if (focus_web) {
		if (wv->ctrl) {
			HWND par = wv->hwnd ? GetParent(wv->hwnd) : NULL;
			DWORD cur_tid = GetCurrentThreadId();
			DWORD par_tid = par ? GetWindowThreadProcessId(par, NULL) : 0;
			bool attached = false;
			if (par_tid && par_tid != cur_tid)
				attached = AttachThreadInput(cur_tid, par_tid, TRUE) != FALSE;
			HRESULT hr = wv->ctrl->lpVtbl->MoveFocus(wv->ctrl, 0);
			if (attached)
				AttachThreadInput(cur_tid, par_tid, FALSE);
			if (SUCCEEDED(hr))
				return true;
		}
		wv->allow_web_focus = false;
		return false;
	}
	return wv2_focus_parent(wv);
}

bool egfx_wv_is_focused (egfx_wv_t *wv)
{
	return wv && !wv->destroyed && wv->focused;
}

char *egfx_wv_copy_url (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->view)
		return wide_to_utf8(L"");
	LPWSTR wu = NULL;
	wv->view->lpVtbl->get_Source(wv->view, &wu);
	char *u = wide_to_utf8(wu);
	if (wu) CoTaskMemFree(wu);
	return u;
}

char *egfx_wv_copy_title (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->view)
		return wide_to_utf8(L"");
	LPWSTR wt = NULL;
	wv->view->lpVtbl->get_DocumentTitle(wv->view, &wt);
	char *t = wide_to_utf8(wt);
	if (wt) CoTaskMemFree(wt);
	return t;
}

bool egfx_wv_download_cancel (egfx_wv_t *wv, int64_t dl_id)
{
	if (!wv || wv->destroyed) return false;
	for (wv2_download_t *d = wv->downloads; d; d = d->next) {
		if (d->id == dl_id && d->op) {
			d->canceled = true;
			return SUCCEEDED(d->op->lpVtbl->Cancel(d->op));
		}
	}
	return false;
}

bool egfx_wv_file_chooser_respond (egfx_wv_t *wv, int64_t req_id,
                                   bool ok, const char *const *paths, size_t npaths)
{
	(void) wv; (void) req_id; (void) ok; (void) paths; (void) npaths;
	return false;
}

bool egfx_wv_permission_respond (egfx_wv_t *wv, int64_t req_id, bool allow)
{
	if (!wv || wv->destroyed) return false;
	wv2_pending_t *p = wv2_pending_take(wv, req_id, WV2_PEND_PERM);
	if (!p) return false;
	ICoreWebView2PermissionRequestedEventArgs *ea =
		(ICoreWebView2PermissionRequestedEventArgs *) p->args;
	/* COREWEBVIEW2_PERMISSION_STATE: 0=DEFAULT, 1=ALLOW, 2=DENY */
	if (ea)
		ea->lpVtbl->put_State(ea, allow ? 1 : 2);
	wv2_pending_release(p, true);
	return true;
}

bool egfx_wv_auth_respond (egfx_wv_t *wv, int64_t req_id,
                           bool ok, const char *user, const char *pass)
{
	if (!wv || wv->destroyed) return false;
	wv2_pending_t *p = wv2_pending_take(wv, req_id, WV2_PEND_AUTH);
	if (!p) return false;
	ICoreWebView2BasicAuthenticationRequestedEventArgs *ea =
		(ICoreWebView2BasicAuthenticationRequestedEventArgs *) p->args;
	if (ea) {
		if (ok) {
			ICoreWebView2BasicAuthenticationResponse *resp = NULL;
			if (SUCCEEDED(ea->lpVtbl->get_Response(ea, &resp)) && resp) {
				wchar_t *wu = utf8_to_wide(user ? user : "");
				wchar_t *wp = utf8_to_wide(pass ? pass : "");
				if (wu) resp->lpVtbl->put_UserName(resp, wu);
				if (wp) resp->lpVtbl->put_Password(resp, wp);
				free(wu);
				free(wp);
				resp->lpVtbl->Release(resp);
			}
		} else {
			ea->lpVtbl->put_Cancel(ea, TRUE);
		}
	}
	wv2_pending_release(p, true);
	return true;
}

bool egfx_wv_dialog_respond (egfx_wv_t *wv, int64_t req_id, bool ok, const char *text)
{
	if (!wv || wv->destroyed) return false;
	wv2_pending_t *p = wv2_pending_take(wv, req_id, WV2_PEND_DLG);
	if (!p) return false;
	ICoreWebView2ScriptDialogOpeningEventArgs *ea =
		(ICoreWebView2ScriptDialogOpeningEventArgs *) p->args;
	if (ea && ok) {
		if (p->dlg_kind == 2 && text) {
			wchar_t *wt = utf8_to_wide(text);
			if (wt) {
				ea->lpVtbl->put_ResultText(ea, wt);
				free(wt);
			}
		}
		ea->lpVtbl->Accept(ea);
	}
	wv2_pending_release(p, true);
	return true;
}

bool egfx_wv_set_muted (egfx_wv_t *wv, bool muted)
{
	if (!wv || wv->destroyed) return false;
	wv->muted = muted;
	if (wv->view8) {
		HRESULT hr = wv->view8->lpVtbl->put_IsMuted(wv->view8, muted ? TRUE : FALSE);
		wv2_emit_audio(wv);
		return SUCCEEDED(hr);
	}
	bool ok = wv2_exec_js_internal(wv, 0, egfx_wv_set_muted_js(muted), false);
	if (wv->cbs.on_audio_changed)
		wv->cbs.on_audio_changed(wv->cb_ctx, wv->playing_audio, wv->muted);
	return ok;
}

bool egfx_wv_set_user_agent (egfx_wv_t *wv, const char *ua)
{
	if (!wv || wv->destroyed) return false;
	free(wv->user_agent);
	wv->user_agent = (ua && ua[0]) ? wv2_strdup(ua) : NULL;
	if (!wv->settings2)
		return true;
	const char *use = (wv->user_agent && wv->user_agent[0])
		? wv->user_agent
		: (wv->default_ua ? wv->default_ua : "");
	wchar_t *wua = utf8_to_wide(use);
	if (!wua) return false;
	HRESULT hr = wv->settings2->lpVtbl->put_UserAgent(wv->settings2, wua);
	free(wua);
	return SUCCEEDED(hr);
}

bool egfx_wv_set_content_rules (egfx_wv_t *wv, const char *rules_json)
{
	if (!wv || wv->destroyed) return false;
	if (!wv->view) {
		free(wv->pending_rules_json);
		wv->pending_rules_json = (rules_json && rules_json[0]) ? wv2_strdup(rules_json) : NULL;
		return true;
	}
	wv2_ruleset_parse_json(&wv->ruleset, rules_json);
	wv2_sync_resource_filters(wv);
	return true;
}

typedef struct {
	const wv2_clear_reload_vtbl_t *lpVtbl;
	LONG                           ref;
} wv2_handler_clear_noop_t;

static HRESULT STDMETHODCALLTYPE
wv2_clear_noop_invoke (void *self, HRESULT hr)
{
	(void) self;
	(void) hr;
	return S_OK;
}

static const wv2_clear_reload_vtbl_t g_clear_noop_vtbl = {
	gen_qi, gen_addref, gen_release, wv2_clear_noop_invoke
};

bool egfx_wv_clear_data (egfx_wv_t *wv, const char *types_csv, double since_epoch)
{
	if (!wv || wv->destroyed || !wv->view13)
		return false;
	ICoreWebView2Profile *prof = NULL;
	if (FAILED(wv->view13->lpVtbl->get_Profile(wv->view13, &prof)) || !prof)
		return false;
	void *p2_out = NULL;
	HRESULT hr = prof->lpVtbl->QueryInterface(prof, &WV2_IID_ICoreWebView2Profile2, &p2_out);
	prof->lpVtbl->Release(prof);
	if (FAILED(hr) || !p2_out)
		return false;
	ICoreWebView2Profile2 *prof2 = (ICoreWebView2Profile2 *) p2_out;
	bool want_all = (!types_csv || !types_csv[0] || strstr(types_csv, "all") != NULL);
	uint32_t kinds = 0;
	if (!(want_all && since_epoch <= 0.0)) {
		if (want_all) {
			kinds = WV2_BDATA_ALL_DOM | WV2_BDATA_COOKIES | WV2_BDATA_ALL_SITE
				| WV2_BDATA_DISK_CACHE | WV2_BDATA_CACHE_STORAGE;
		} else {
			if (strstr(types_csv, "cookies") != NULL)
				kinds |= WV2_BDATA_COOKIES;
			if (strstr(types_csv, "cache") != NULL)
				kinds |= WV2_BDATA_DISK_CACHE | WV2_BDATA_CACHE_STORAGE;
			if (strstr(types_csv, "storage") != NULL)
				kinds |= WV2_BDATA_ALL_DOM | WV2_BDATA_LOCAL_STORAGE
					| WV2_BDATA_INDEXED_DB | WV2_BDATA_WEB_SQL | WV2_BDATA_FILE_SYSTEMS;
		}
		if (kinds == 0) {
			prof2->lpVtbl->Release(prof2);
			return true;
		}
	}
	wv2_handler_clear_noop_t *h = calloc(1, sizeof *h);
	if (!h) {
		prof2->lpVtbl->Release(prof2);
		return false;
	}
	h->lpVtbl = &g_clear_noop_vtbl;
	h->ref = 1;
	if (want_all && since_epoch <= 0.0) {
		hr = prof2->lpVtbl->ClearBrowsingDataAll(prof2, h);
	} else if (since_epoch > 0.0) {
		/* ClearBrowsingDataInTimeRange clears [startTime, endTime) with
		   endTime exclusive; add margin so items written in the current
		   second are always included. */
		double now = (double) time(NULL);
		double end_time = (now > since_epoch ? now : since_epoch) + 60.0;
		hr = prof2->lpVtbl->ClearBrowsingDataInTimeRange(prof2, kinds, since_epoch, end_time, h);
	} else {
		hr = prof2->lpVtbl->ClearBrowsingData(prof2, kinds, h);
	}
	h->lpVtbl->Release(h);
	prof2->lpVtbl->Release(prof2);
	return SUCCEEDED(hr);
}

typedef struct ICoreWebView2Cookie ICoreWebView2Cookie;
typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2Cookie *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2Cookie *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2Cookie *);
	HRESULT (STDMETHODCALLTYPE *get_Name)(ICoreWebView2Cookie *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_Value)(ICoreWebView2Cookie *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *put_Value)(ICoreWebView2Cookie *, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *get_Domain)(ICoreWebView2Cookie *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_Path)(ICoreWebView2Cookie *, LPWSTR *);
	HRESULT (STDMETHODCALLTYPE *get_Expires)(ICoreWebView2Cookie *, double *);
	HRESULT (STDMETHODCALLTYPE *put_Expires)(ICoreWebView2Cookie *, double);
	HRESULT (STDMETHODCALLTYPE *get_IsHttpOnly)(ICoreWebView2Cookie *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *put_IsHttpOnly)(ICoreWebView2Cookie *, BOOL);
	HRESULT (STDMETHODCALLTYPE *get_SameSite)(ICoreWebView2Cookie *, int *);
	HRESULT (STDMETHODCALLTYPE *put_SameSite)(ICoreWebView2Cookie *, int);
	HRESULT (STDMETHODCALLTYPE *get_IsSecure)(ICoreWebView2Cookie *, BOOL *);
	HRESULT (STDMETHODCALLTYPE *put_IsSecure)(ICoreWebView2Cookie *, BOOL);
	HRESULT (STDMETHODCALLTYPE *get_IsSession)(ICoreWebView2Cookie *, BOOL *);
} ICoreWebView2CookieVtbl;
struct ICoreWebView2Cookie { const ICoreWebView2CookieVtbl *lpVtbl; };

typedef struct ICoreWebView2CookieList ICoreWebView2CookieList;
typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2CookieList *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2CookieList *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2CookieList *);
	HRESULT (STDMETHODCALLTYPE *get_Count)(ICoreWebView2CookieList *, UINT *);
	HRESULT (STDMETHODCALLTYPE *GetValueAtIndex)(ICoreWebView2CookieList *, UINT, ICoreWebView2Cookie **);
} ICoreWebView2CookieListVtbl;
struct ICoreWebView2CookieList { const ICoreWebView2CookieListVtbl *lpVtbl; };

typedef struct ICoreWebView2CookieManager ICoreWebView2CookieManager;
typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(ICoreWebView2CookieManager *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(ICoreWebView2CookieManager *);
	ULONG   (STDMETHODCALLTYPE *Release)(ICoreWebView2CookieManager *);
	HRESULT (STDMETHODCALLTYPE *CreateCookie)(ICoreWebView2CookieManager *, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, ICoreWebView2Cookie **);
	HRESULT (STDMETHODCALLTYPE *CopyCookie)(ICoreWebView2CookieManager *, ICoreWebView2Cookie *, ICoreWebView2Cookie **);
	HRESULT (STDMETHODCALLTYPE *GetCookies)(ICoreWebView2CookieManager *, LPCWSTR, void *);
	HRESULT (STDMETHODCALLTYPE *AddOrUpdateCookie)(ICoreWebView2CookieManager *, ICoreWebView2Cookie *);
	HRESULT (STDMETHODCALLTYPE *DeleteCookie)(ICoreWebView2CookieManager *, ICoreWebView2Cookie *);
	HRESULT (STDMETHODCALLTYPE *DeleteCookies)(ICoreWebView2CookieManager *, LPCWSTR, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *DeleteCookiesWithDomainAndPath)(ICoreWebView2CookieManager *, LPCWSTR, LPCWSTR, LPCWSTR);
	HRESULT (STDMETHODCALLTYPE *DeleteAllCookies)(ICoreWebView2CookieManager *);
} ICoreWebView2CookieManagerVtbl;
struct ICoreWebView2CookieManager { const ICoreWebView2CookieManagerVtbl *lpVtbl; };

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(void *);
	ULONG   (STDMETHODCALLTYPE *Release)(void *);
	HRESULT (STDMETHODCALLTYPE *Invoke)(void *, HRESULT, ICoreWebView2CookieList *);
} wv2_get_cookies_vtbl_t;

typedef struct {
	const wv2_get_cookies_vtbl_t *lpVtbl;
	LONG                          ref;
	egfx_wv_t                    *wv;
	int64_t                       req_id;
	bool                          has_filter;
	bool                          include_values;
	char                          filter_host[256];
} wv2_handler_get_cookies_t;

static HRESULT STDMETHODCALLTYPE
wv2_get_cookies_invoke (void *self, HRESULT hr, ICoreWebView2CookieList *list)
{
	wv2_handler_get_cookies_t *h = (wv2_handler_get_cookies_t *) self;
	egfx_wv_t *wv = h->wv;
	if (!wv2_is_live(wv) || !wv->cbs.on_cookies_list)
		return S_OK;
	if (FAILED(hr) || !list) {
		wv->cbs.on_cookies_list(wv->cb_ctx, h->req_id, false, "[]", "GetCookies failed");
		return S_OK;
	}
	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	egfx_wv_sb_append(&sb, "[");
	bool first = true;
	UINT count = 0;
	if (SUCCEEDED(list->lpVtbl->get_Count(list, &count))) {
		for (UINT i = 0; i < count; i++) {
			ICoreWebView2Cookie *ck = NULL;
			if (FAILED(list->lpVtbl->GetValueAtIndex(list, i, &ck)) || !ck)
				continue;
			LPWSTR wn = NULL, wval = NULL, wd = NULL, wp = NULL;
			double exp = 0.0;
			BOOL b_http = FALSE, b_sec = FALSE, b_sess = FALSE;
			int ss_kind = -1;
			ck->lpVtbl->get_Name(ck, &wn);
			ck->lpVtbl->get_Value(ck, &wval);
			ck->lpVtbl->get_Domain(ck, &wd);
			ck->lpVtbl->get_Path(ck, &wp);
			ck->lpVtbl->get_Expires(ck, &exp);
			ck->lpVtbl->get_IsHttpOnly(ck, &b_http);
			ck->lpVtbl->get_SameSite(ck, &ss_kind);
			ck->lpVtbl->get_IsSecure(ck, &b_sec);
			ck->lpVtbl->get_IsSession(ck, &b_sess);
			const char *ss_str = (ss_kind == 2) ? "Strict"
			                   : (ss_kind == 1) ? "Lax"
			                   : (ss_kind == 0) ? "None"
			                   : "";
			char *dn = wd ? wide_to_utf8(wd) : NULL;
			if (!h->has_filter || (dn && egfx_wv_domain_matches(dn, h->filter_host))) {
				char *nm = wn ? wide_to_utf8(wn) : NULL;
				char *vl = wval ? wide_to_utf8(wval) : NULL;
				char *pt = wp ? wide_to_utf8(wp) : NULL;
				if (h->include_values) {
					egfx_wv_sb_append_cookie_export_json(&sb, &first,
					                                     nm ? nm : "",
					                                     vl ? vl : "",
					                                     dn ? dn : "",
					                                     pt ? pt : "/",
					                                     b_sec ? true : false,
					                                     b_http ? true : false,
					                                     b_sess ? true : false,
					                                     (b_sess || exp <= 0.0) ? 0.0 : exp,
					                                     ss_str);
				} else {
					egfx_wv_sb_append_cookie_json(&sb, &first,
					                              nm ? nm : "",
					                              dn ? dn : "",
					                              pt ? pt : "/",
					                              b_sec ? true : false,
					                              b_http ? true : false,
					                              b_sess ? true : false,
					                              (b_sess || exp <= 0.0) ? 0.0 : exp,
					                              vl ? strlen(vl) : 0);
				}
				free(nm);
				free(vl);
				free(pt);
			}
			free(dn);
			if (wn)   CoTaskMemFree(wn);
			if (wval) CoTaskMemFree(wval);
			if (wd)   CoTaskMemFree(wd);
			if (wp)   CoTaskMemFree(wp);
			ck->lpVtbl->Release(ck);
		}
	}
	egfx_wv_sb_append(&sb, "]");
	if (!sb.oom && sb.buf)
		wv->cbs.on_cookies_list(wv->cb_ctx, h->req_id, true, sb.buf, "");
	else
		wv->cbs.on_cookies_list(wv->cb_ctx, h->req_id, false, "[]", "out of memory");
	egfx_wv_sb_free(&sb);
	return S_OK;
}

static const wv2_get_cookies_vtbl_t g_get_cookies_vtbl = {
	gen_qi, gen_addref, gen_release, wv2_get_cookies_invoke
};

static bool
wv2_query_cookies (egfx_wv_t *wv, int64_t req_id,
                   const char *url_or_domain, bool include_values)
{
	if (!wv || wv->destroyed || !wv->view13)
		return false;
	void *cm_raw = NULL;
	if (FAILED(wv->view13->lpVtbl->get_CookieManager(wv->view13, &cm_raw)) || !cm_raw)
		return false;
	ICoreWebView2CookieManager *cm = (ICoreWebView2CookieManager *) cm_raw;
	wv2_handler_get_cookies_t *h = calloc(1, sizeof *h);
	if (!h) {
		cm->lpVtbl->Release(cm);
		return false;
	}
	h->lpVtbl = &g_get_cookies_vtbl;
	h->ref = 1;
	h->wv = wv;
	h->req_id = req_id;
	h->include_values = include_values;
	if (url_or_domain && url_or_domain[0])
		h->has_filter = egfx_wv_extract_host(url_or_domain, h->filter_host, sizeof h->filter_host);
	HRESULT hr = cm->lpVtbl->GetCookies(cm, NULL, h);
	h->lpVtbl->Release(h);
	cm->lpVtbl->Release(cm);
	return SUCCEEDED(hr);
}

bool egfx_wv_get_cookies (egfx_wv_t *wv, int64_t req_id, const char *url_or_domain)
{
	return wv2_query_cookies(wv, req_id, url_or_domain, false);
}

bool egfx_wv_export_cookies (egfx_wv_t *wv, int64_t req_id, const char *url_or_domain)
{
	return wv2_query_cookies(wv, req_id, url_or_domain, true);
}

typedef struct {
	egfx_wv_t                  *wv;
	int64_t                     req_id;
	int                         remaining;
	bool                        any_ok;
	char                        match_host[256];
	ICoreWebView2CookieManager *cm;
} wv2_site_clear_ctx_t;

static void
wv2_site_clear_step_done (wv2_site_clear_ctx_t *ctx, bool ok)
{
	if (!ctx)
		return;
	if (ok)
		ctx->any_ok = true;
	ctx->remaining--;
	if (ctx->remaining <= 0) {
		if (ctx->req_id > 0 && wv2_is_live(ctx->wv) && ctx->wv->cbs.on_site_data_cleared)
			ctx->wv->cbs.on_site_data_cleared(ctx->wv->cb_ctx, ctx->req_id,
			                                  ctx->any_ok,
			                                  ctx->any_ok ? "" : "clear-site-data failed");
		if (ctx->cm)
			ctx->cm->lpVtbl->Release(ctx->cm);
		free(ctx);
	}
}

typedef struct {
	const wv2_get_cookies_vtbl_t *lpVtbl;
	LONG                          ref;
	wv2_site_clear_ctx_t         *ctx;
} wv2_handler_del_cookies_t;

static HRESULT STDMETHODCALLTYPE
wv2_del_cookies_invoke (void *self, HRESULT hr, ICoreWebView2CookieList *list)
{
	wv2_handler_del_cookies_t *h = (wv2_handler_del_cookies_t *) self;
	wv2_site_clear_ctx_t *ctx = h->ctx;
	h->ctx = NULL;
	if (!ctx)
		return S_OK;
	bool ok = SUCCEEDED(hr);
	if (ok && list && ctx->cm) {
		UINT count = 0;
		if (SUCCEEDED(list->lpVtbl->get_Count(list, &count))) {
			for (UINT i = 0; i < count; i++) {
				ICoreWebView2Cookie *ck = NULL;
				if (FAILED(list->lpVtbl->GetValueAtIndex(list, i, &ck)) || !ck)
					continue;
				LPWSTR wd = NULL;
				if (SUCCEEDED(ck->lpVtbl->get_Domain(ck, &wd)) && wd) {
					char *dn = wide_to_utf8(wd);
					if (dn && egfx_wv_domain_matches(dn, ctx->match_host))
						ctx->cm->lpVtbl->DeleteCookie(ctx->cm, ck);
					free(dn);
					CoTaskMemFree(wd);
				}
				ck->lpVtbl->Release(ck);
			}
		}
	}
	wv2_site_clear_step_done(ctx, ok);
	return S_OK;
}

static const wv2_get_cookies_vtbl_t g_del_cookies_vtbl = {
	gen_qi, gen_addref, gen_release, wv2_del_cookies_invoke
};

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(void *);
	ULONG   (STDMETHODCALLTYPE *Release)(void *);
	HRESULT (STDMETHODCALLTYPE *Invoke)(void *, HRESULT, LPCWSTR);
} wv2_cdp_done_vtbl_t;

typedef struct {
	const wv2_cdp_done_vtbl_t *lpVtbl;
	LONG                       ref;
	wv2_site_clear_ctx_t      *ctx;
} wv2_handler_cdp_clear_t;

static HRESULT STDMETHODCALLTYPE
wv2_cdp_clear_invoke (void *self, HRESULT hr, LPCWSTR json_res)
{
	(void) json_res;
	wv2_handler_cdp_clear_t *h = (wv2_handler_cdp_clear_t *) self;
	wv2_site_clear_ctx_t *ctx = h->ctx;
	h->ctx = NULL;
	wv2_site_clear_step_done(ctx, SUCCEEDED(hr));
	return S_OK;
}

static const wv2_cdp_done_vtbl_t g_cdp_clear_vtbl = {
	gen_qi, gen_addref, gen_release, wv2_cdp_clear_invoke
};

bool egfx_wv_clear_site_data (egfx_wv_t *wv, int64_t req_id,
                              const char *origin, const char *domain,
                              const char *types_csv)
{
	if (!wv || wv->destroyed || !wv->view || !wv->view13)
		return false;
	char match_host[256];
	if (!((domain && domain[0] && egfx_wv_extract_host(domain, match_host, sizeof match_host))
	      || (origin && origin[0] && egfx_wv_extract_host(origin, match_host, sizeof match_host))))
		return false;

	bool want_all = (!types_csv || !types_csv[0] || strstr(types_csv, "all") != NULL);
	bool want_cookies = want_all || (types_csv && strstr(types_csv, "cookies") != NULL);
	bool want_cache = want_all || (types_csv && strstr(types_csv, "cache") != NULL);
	bool want_storage = want_all || (types_csv && strstr(types_csv, "storage") != NULL);

	wv2_site_clear_ctx_t *ctx = calloc(1, sizeof *ctx);
	if (!ctx)
		return false;
	ctx->wv = wv;
	ctx->req_id = req_id;
	ctx->remaining = 1; /* sentinel until all async steps are dispatched */
	snprintf(ctx->match_host, sizeof ctx->match_host, "%s", match_host);

	bool started = false;

	/* 1. Delete matching cookies across domain + subdomains via CookieManager. */
	if (want_cookies) {
		void *cm_raw = NULL;
		if (SUCCEEDED(wv->view13->lpVtbl->get_CookieManager(wv->view13, &cm_raw)) && cm_raw) {
			ctx->cm = (ICoreWebView2CookieManager *) cm_raw;
			wv2_handler_del_cookies_t *ch = calloc(1, sizeof *ch);
			if (ch) {
				ch->lpVtbl = &g_del_cookies_vtbl;
				ch->ref = 1;
				ch->ctx = ctx;
				ctx->remaining++;
				HRESULT hr = ctx->cm->lpVtbl->GetCookies(ctx->cm, NULL, ch);
				ch->lpVtbl->Release(ch);
				if (SUCCEEDED(hr)) {
					started = true;
				} else {
					ctx->remaining--;
				}
			}
		}
	}

	/* 2. Clear per-origin DOM storage, IndexedDB, CacheStorage, ServiceWorkers via CDP. */
	if (want_storage || want_cache || want_cookies) {
		const char *cdp_types = NULL;
		if (want_all)
			cdp_types = "cookies,local_storage,indexeddb,websql,cache_storage,service_workers,file_systems,storage_buckets";
		else if (want_storage && want_cache)
			cdp_types = want_cookies
				? "cookies,local_storage,indexeddb,websql,cache_storage,service_workers,file_systems,storage_buckets"
				: "local_storage,indexeddb,websql,cache_storage,service_workers,file_systems,storage_buckets";
		else if (want_storage)
			cdp_types = want_cookies
				? "cookies,local_storage,indexeddb,websql,service_workers,file_systems,storage_buckets"
				: "local_storage,indexeddb,websql,service_workers,file_systems,storage_buckets";
		else if (want_cache)
			cdp_types = want_cookies ? "cookies,cache_storage,shader_cache" : "cache_storage,shader_cache";

		char origin_buf[320];
		const char *use_origin = NULL;
		if (origin && (strncmp(origin, "http://", 7) == 0 || strncmp(origin, "https://", 8) == 0)) {
			use_origin = origin;
		} else if (match_host[0]) {
			snprintf(origin_buf, sizeof origin_buf, "https://%s", match_host);
			use_origin = origin_buf;
		}
		if (cdp_types && use_origin) {
			egfx_wv_strbuf_t sb;
			egfx_wv_sb_init(&sb);
			egfx_wv_sb_append(&sb, "{\"origin\":");
			egfx_wv_sb_append_json_str(&sb, use_origin);
			egfx_wv_sb_append(&sb, ",\"storageTypes\":");
			egfx_wv_sb_append_json_str(&sb, cdp_types);
			egfx_wv_sb_append(&sb, "}");
			if (!sb.oom && sb.buf) {
				wchar_t *wparams = utf8_to_wide(sb.buf);
				if (wparams) {
					wv2_handler_cdp_clear_t *dh = calloc(1, sizeof *dh);
					if (dh) {
						dh->lpVtbl = &g_cdp_clear_vtbl;
						dh->ref = 1;
						dh->ctx = ctx;
						ctx->remaining++;
						HRESULT hr = wv->view->lpVtbl->CallDevToolsProtocolMethod(
							wv->view, L"Storage.clearDataForOrigin", wparams, dh);
						dh->lpVtbl->Release(dh);
						if (SUCCEEDED(hr)) {
							started = true;
						} else {
							ctx->remaining--;
						}
					}
					free(wparams);
				}
			}
			egfx_wv_sb_free(&sb);
		}
	}

	/* Release sentinel step; if nothing started, finalize immediately as failure. */
	wv2_site_clear_step_done(ctx, false);
	return started;
}

static bool
wv2_same_profile_path (const char *a, const char *b)
{
	if (!a || !b || !a[0] || !b[0])
		return false;
	size_t la = strlen(a), lb = strlen(b);
	while (la > 1 && (a[la - 1] == '/' || a[la - 1] == '\\')) la--;
	while (lb > 1 && (b[lb - 1] == '/' || b[lb - 1] == '\\')) lb--;
	if (la != lb)
		return false;
	for (size_t i = 0; i < la; i++) {
		char ca = (a[i] == '\\') ? '/' : a[i];
		char cb = (b[i] == '\\') ? '/' : b[i];
		if (ca >= 'A' && ca <= 'Z') ca = (char) (ca - 'A' + 'a');
		if (cb >= 'A' && cb <= 'Z') cb = (char) (cb - 'A' + 'a');
		if (ca != cb)
			return false;
	}
	return true;
}

bool egfx_wv_delete_profile_store (const char *profile_dir)
{
	if (!profile_dir || !profile_dir[0])
		return false;
	int dst = 0;
	for (int i = 0; i < g_env_cache_count; i++) {
		if (wv2_same_profile_path(g_env_cache[i].profile_dir, profile_dir)) {
			if (g_env_cache[i].env)
				g_env_cache[i].env->lpVtbl->Release(g_env_cache[i].env);
			free(g_env_cache[i].env_key);
			free(g_env_cache[i].profile_dir);
		} else {
			if (dst != i)
				g_env_cache[dst] = g_env_cache[i];
			dst++;
		}
	}
	g_env_cache_count = dst;
	return true;
}

bool egfx_wv_set_cookies (egfx_wv_t *wv, int64_t req_id,
                          const egfx_wv_cookie_t *cookies, size_t ncookies)
{
	if (!wv || wv->destroyed || !wv->view13)
		return false;
	void *cm_raw = NULL;
	if (FAILED(wv->view13->lpVtbl->get_CookieManager(wv->view13, &cm_raw)) || !cm_raw)
		return false;
	ICoreWebView2CookieManager *cm = (ICoreWebView2CookieManager *) cm_raw;
	double now = (double) time(NULL);
	int applied = 0;
	for (size_t i = 0; i < ncookies; i++) {
		const egfx_wv_cookie_t *c = &cookies[i];
		if (!c->name || !c->name[0] || !c->domain || !c->domain[0])
			continue;
		if (c->expires > 0.0 && c->expires <= now)
			continue;
		wchar_t *wn = utf8_to_wide(c->name);
		wchar_t *wv_s = utf8_to_wide(c->value ? c->value : "");
		wchar_t *wd = utf8_to_wide(c->domain);
		wchar_t *wp = utf8_to_wide((c->path && c->path[0]) ? c->path : "/");
		if (wn && wv_s && wd && wp) {
			ICoreWebView2Cookie *ck = NULL;
			if (SUCCEEDED(cm->lpVtbl->CreateCookie(cm, wn, wv_s, wd, wp, &ck)) && ck) {
				bool want_none = (c->same_site && c->same_site[0]
				                  && _stricmp(c->same_site, "None") == 0);
				if (c->expires > 0.0)
					ck->lpVtbl->put_Expires(ck, c->expires);
				ck->lpVtbl->put_IsHttpOnly(ck, c->http_only ? TRUE : FALSE);
				ck->lpVtbl->put_IsSecure(ck, (c->secure || want_none) ? TRUE : FALSE);
				if (c->same_site && c->same_site[0]) {
					int ss = -1;
					if (_stricmp(c->same_site, "Lax") == 0) ss = 1;
					else if (_stricmp(c->same_site, "Strict") == 0) ss = 2;
					else if (want_none) ss = 0;
					if (ss >= 0)
						ck->lpVtbl->put_SameSite(ck, ss);
				}
				if (SUCCEEDED(cm->lpVtbl->AddOrUpdateCookie(cm, ck)))
					applied++;
				ck->lpVtbl->Release(ck);
			}
		}
		free(wn);
		free(wv_s);
		free(wd);
		free(wp);
	}
	cm->lpVtbl->Release(cm);
	if (req_id > 0 && wv->cbs.on_cookies_result)
		wv->cbs.on_cookies_result(wv->cb_ctx, req_id, true, applied, "");
	return true;
}

/* --- Phase 4: UserScripts, Color Scheme, Print, PDF, Screenshot & DevTools --- */

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(void *);
	ULONG   (STDMETHODCALLTYPE *Release)(void *);
	HRESULT (STDMETHODCALLTYPE *Invoke)(void *, HRESULT, LPCWSTR);
} wv2_script_id_vtbl_t;

typedef struct {
	const wv2_script_id_vtbl_t *lpVtbl;
	LONG                        ref;
	egfx_wv_t                  *wv;
	uint64_t                    gen;
	bool                        is_end;
	bool                        is_init;
	bool                        is_bootstrap;
} wv2_handler_script_t;

static void
wv2_flush_pending_nav (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->view || wv->init_scripts_inflight > 0)
		return;
	if (wv->pending_url) {
		char *u = wv->pending_url;
		wv->pending_url = NULL;
		egfx_wv_load_url(wv, u);
		free(u);
	} else if (wv->pending_html) {
		char *html = wv->pending_html;
		wv->pending_html = NULL;
		egfx_wv_load_html(wv, html, NULL);
		free(html);
	}
}

static HRESULT STDMETHODCALLTYPE
wv2_script_id_invoke (void *self, HRESULT hr, LPCWSTR id)
{
	wv2_handler_script_t *h = (wv2_handler_script_t *) self;
	egfx_wv_t *wv = h->wv;
	if (!wv2_is_live(wv))
		return S_OK;
	if (!h->is_bootstrap && SUCCEEDED(hr) && id && id[0]) {
		if (wv->user_scripts_gen != h->gen) {
			if (wv->view)
				wv->view->lpVtbl->RemoveScriptToExecuteOnDocumentCreated(wv->view, id);
		} else {
			size_t n = wcslen(id) + 1;
			wchar_t *copy = malloc(n * sizeof(wchar_t));
			if (copy) {
				memcpy(copy, id, n * sizeof(wchar_t));
				if (h->is_end) {
					free(wv->user_script_end_id);
					wv->user_script_end_id = copy;
				} else {
					free(wv->user_script_start_id);
					wv->user_script_start_id = copy;
				}
			}
		}
	}
	if (h->is_init && wv->init_scripts_inflight > 0) {
		wv->init_scripts_inflight--;
		if (wv->init_scripts_inflight == 0)
			wv2_flush_pending_nav(wv);
	}
	return S_OK;
}

static const wv2_script_id_vtbl_t g_script_id_vtbl = {
	gen_qi, gen_addref, gen_release, wv2_script_id_invoke
};

static bool
wv2_add_bootstrap_script (egfx_wv_t *wv, const char *utf8_js)
{
	if (!wv || !wv->view || !utf8_js || !utf8_js[0])
		return false;
	wchar_t *wjs = utf8_to_wide(utf8_js);
	if (!wjs)
		return false;
	wv2_handler_script_t *h = calloc(1, sizeof *h);
	if (!h) {
		free(wjs);
		return false;
	}
	h->lpVtbl = &g_script_id_vtbl;
	h->ref = 1;
	h->wv = wv;
	h->is_init = true;
	h->is_bootstrap = true;
	wv->init_scripts_inflight++;
	HRESULT hr = wv->view->lpVtbl->AddScriptToExecuteOnDocumentCreated(wv->view, wjs, h);
	if (FAILED(hr) && wv->init_scripts_inflight > 0)
		wv->init_scripts_inflight--;
	h->lpVtbl->Release(h);
	free(wjs);
	return SUCCEEDED(hr);
}

static bool
wv2_set_user_scripts_ex (egfx_wv_t *wv, const char *start_js, const char *end_js, bool track_init)
{
	if (!wv || wv->destroyed)
		return false;
	if (!wv->view) {
		free(wv->pending_user_start_js);
		free(wv->pending_user_end_js);
		wv->pending_user_start_js = (start_js && start_js[0]) ? wv2_strdup(start_js) : NULL;
		wv->pending_user_end_js   = (end_js && end_js[0]) ? wv2_strdup(end_js) : NULL;
		return true;
	}
	uint64_t gen = ++wv->user_scripts_gen;
	if (wv->user_script_start_id) {
		wv->view->lpVtbl->RemoveScriptToExecuteOnDocumentCreated(wv->view, wv->user_script_start_id);
		free(wv->user_script_start_id);
		wv->user_script_start_id = NULL;
	}
	if (wv->user_script_end_id) {
		wv->view->lpVtbl->RemoveScriptToExecuteOnDocumentCreated(wv->view, wv->user_script_end_id);
		free(wv->user_script_end_id);
		wv->user_script_end_id = NULL;
	}
	if (start_js && start_js[0]) {
		wchar_t *ws = utf8_to_wide(start_js);
		if (ws) {
			wv2_handler_script_t *h = calloc(1, sizeof *h);
			if (h) {
				h->lpVtbl = &g_script_id_vtbl;
				h->ref = 1;
				h->wv = wv;
				h->gen = gen;
				h->is_end = false;
				h->is_init = track_init;
				if (track_init)
					wv->init_scripts_inflight++;
				HRESULT hr = wv->view->lpVtbl->AddScriptToExecuteOnDocumentCreated(wv->view, ws, h);
				if (track_init && FAILED(hr) && wv->init_scripts_inflight > 0)
					wv->init_scripts_inflight--;
				h->lpVtbl->Release(h);
			}
			free(ws);
		}
	}
	if (end_js && end_js[0]) {
		const char *pre = "(function(){var fn=function(){";
		const char *post = "};if(document.readyState==='loading')"
			"document.addEventListener('DOMContentLoaded',fn,{once:true});else fn();})();";
		size_t cap = strlen(pre) + strlen(end_js) + strlen(post) + 1;
		char *wrapped = malloc(cap);
		if (wrapped) {
			snprintf(wrapped, cap, "%s%s%s", pre, end_js, post);
			wchar_t *we = utf8_to_wide(wrapped);
			free(wrapped);
			if (we) {
				wv2_handler_script_t *h = calloc(1, sizeof *h);
				if (h) {
					h->lpVtbl = &g_script_id_vtbl;
					h->ref = 1;
					h->wv = wv;
					h->gen = gen;
					h->is_end = true;
					h->is_init = track_init;
					if (track_init)
						wv->init_scripts_inflight++;
					HRESULT hr = wv->view->lpVtbl->AddScriptToExecuteOnDocumentCreated(wv->view, we, h);
					if (track_init && FAILED(hr) && wv->init_scripts_inflight > 0)
						wv->init_scripts_inflight--;
					h->lpVtbl->Release(h);
				}
				free(we);
			}
		}
	}
	return true;
}

bool
egfx_wv_set_user_scripts (egfx_wv_t *wv, const char *start_js, const char *end_js)
{
	return wv2_set_user_scripts_ex(wv, start_js, end_js, false);
}

static bool
wv2_set_color_scheme_ex (egfx_wv_t *wv, const char *scheme, bool track_init)
{
	if (!wv || wv->destroyed)
		return false;
	if (wv->ctrl2) {
		COREWEBVIEW2_COLOR bg = (scheme && strcmp(scheme, "dark") == 0)
			? (COREWEBVIEW2_COLOR){ 255, 24, 26, 27 }
			: (COREWEBVIEW2_COLOR){ 255, 255, 255, 255 };
		wv->ctrl2->lpVtbl->put_DefaultBackgroundColor(wv->ctrl2, bg);
	}
	if (!wv->view) {
		free(wv->pending_color_scheme);
		wv->pending_color_scheme = (scheme && scheme[0]) ? wv2_strdup(scheme) : NULL;
		return true;
	}
	/* Use per-WebView CDP Emulation.setEmulatedMedia instead of profile-wide
	   ICoreWebView2Profile::put_PreferredColorScheme so toggling dark/light on
	   one tab never flips prefers-color-scheme in sibling tabs. */
	const wchar_t *params = L"{\"features\":[{\"name\":\"prefers-color-scheme\",\"value\":\"\"}]}";
	if (scheme && strcmp(scheme, "dark") == 0)
		params = L"{\"features\":[{\"name\":\"prefers-color-scheme\",\"value\":\"dark\"}]}";
	else if (scheme && strcmp(scheme, "light") == 0)
		params = L"{\"features\":[{\"name\":\"prefers-color-scheme\",\"value\":\"light\"}]}";
	wv2_handler_script_t *h = calloc(1, sizeof *h);
	if (!h)
		return false;
	h->lpVtbl = &g_script_id_vtbl;
	h->ref = 1;
	h->wv = wv;
	h->is_bootstrap = true;
	h->is_init = track_init;
	if (track_init)
		wv->init_scripts_inflight++;
	HRESULT hr = wv->view->lpVtbl->CallDevToolsProtocolMethod(
		wv->view, L"Emulation.setEmulatedMedia", params, h);
	if (track_init && FAILED(hr) && wv->init_scripts_inflight > 0)
		wv->init_scripts_inflight--;
	h->lpVtbl->Release(h);
	return SUCCEEDED(hr);
}

bool
egfx_wv_set_color_scheme (egfx_wv_t *wv, const char *scheme)
{
	return wv2_set_color_scheme_ex(wv, scheme, false);
}

bool
egfx_wv_set_color_scheme_policy (egfx_wv_t *wv, const char *default_scheme,
                                 const char *overrides)
{
	if (!wv || wv->destroyed)
		return false;
	egfx_wv_scheme_policy_set(&wv->scheme_policy, default_scheme, overrides);
	return true;
}

bool
egfx_wv_print (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->view)
		return false;
	return wv2_exec_js_internal(wv, 0, "window.print();", false);
}

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(void *);
	ULONG   (STDMETHODCALLTYPE *Release)(void *);
	HRESULT (STDMETHODCALLTYPE *Invoke)(void *, HRESULT, BOOL);
} wv2_pdf_vtbl_t;

typedef struct {
	const wv2_pdf_vtbl_t *lpVtbl;
	LONG                  ref;
	egfx_wv_t            *wv;
	int64_t               req_id;
	char                 *path;
} wv2_handler_pdf_t;

static ULONG STDMETHODCALLTYPE
wv2_pdf_release (void *self)
{
	wv2_handler_pdf_t *h = (wv2_handler_pdf_t *) self;
	LONG r = InterlockedDecrement(&h->ref);
	if (r == 0) {
		free(h->path);
		free(h);
	}
	return (ULONG) r;
}

static HRESULT STDMETHODCALLTYPE
wv2_pdf_invoke (void *self, HRESULT hr, BOOL ok_flag)
{
	wv2_handler_pdf_t *h = (wv2_handler_pdf_t *) self;
	egfx_wv_t *wv = h->wv;
	if (wv2_is_live(wv) && wv->cbs.on_export_result) {
		bool ok = SUCCEEDED(hr) && (ok_flag != FALSE);
		wv->cbs.on_export_result(wv->cb_ctx, h->req_id, ok,
		                         "pdf", h->path ? h->path : "",
		                         ok ? "" : "PrintToPdf failed");
	}
	return S_OK;
}

static const wv2_pdf_vtbl_t g_pdf_vtbl = {
	gen_qi, gen_addref, wv2_pdf_release, wv2_pdf_invoke
};

bool
egfx_wv_export_pdf (egfx_wv_t *wv, int64_t req_id, const char *path)
{
	if (!wv || wv->destroyed || !wv->view8 || !path || !path[0])
		return false;
	wchar_t *wpath = utf8_to_wide(path);
	if (!wpath)
		return false;
	wv2_handler_pdf_t *h = calloc(1, sizeof *h);
	if (!h) {
		free(wpath);
		return false;
	}
	h->lpVtbl = &g_pdf_vtbl;
	h->ref = 1;
	h->wv = wv;
	h->req_id = req_id;
	h->path = wv2_strdup(path);
	HRESULT hr = wv->view8->lpVtbl->PrintToPdf(wv->view8, wpath, NULL, h);
	h->lpVtbl->Release(h);
	free(wpath);
	return SUCCEEDED(hr);
}

typedef struct {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
	ULONG   (STDMETHODCALLTYPE *AddRef)(void *);
	ULONG   (STDMETHODCALLTYPE *Release)(void *);
	HRESULT (STDMETHODCALLTYPE *Invoke)(void *, HRESULT);
} wv2_snap_vtbl_t;

typedef struct {
	const wv2_snap_vtbl_t *lpVtbl;
	LONG                   ref;
	egfx_wv_t             *wv;
	int64_t                req_id;
	char                  *path;
	IStream               *stream;
} wv2_handler_snap_t;

static ULONG STDMETHODCALLTYPE
wv2_snap_release (void *self)
{
	wv2_handler_snap_t *h = (wv2_handler_snap_t *) self;
	LONG r = InterlockedDecrement(&h->ref);
	if (r == 0) {
		if (h->stream)
			h->stream->lpVtbl->Release(h->stream);
		free(h->path);
		free(h);
	}
	return (ULONG) r;
}

static HRESULT STDMETHODCALLTYPE
wv2_snap_invoke (void *self, HRESULT hr)
{
	wv2_handler_snap_t *h = (wv2_handler_snap_t *) self;
	if (h->stream) {
		h->stream->lpVtbl->Commit(h->stream, STGC_DEFAULT);
		h->stream->lpVtbl->Release(h->stream);
		h->stream = NULL;
	}
	egfx_wv_t *wv = h->wv;
	if (wv2_is_live(wv) && wv->cbs.on_export_result) {
		bool ok = SUCCEEDED(hr);
		wv->cbs.on_export_result(wv->cb_ctx, h->req_id, ok,
		                         "screenshot", h->path ? h->path : "",
		                         ok ? "" : "CapturePreview failed");
	}
	return S_OK;
}

static const wv2_snap_vtbl_t g_snap_vtbl = {
	gen_qi, gen_addref, wv2_snap_release, wv2_snap_invoke
};

bool
egfx_wv_screenshot (egfx_wv_t *wv, int64_t req_id, const char *path, bool full_page)
{
	(void) full_page;
	if (!wv || wv->destroyed || !wv->view || !path || !path[0])
		return false;
	wchar_t *wpath = utf8_to_wide(path);
	if (!wpath)
		return false;
	IStream *stream = NULL;
	HRESULT hr = SHCreateStreamOnFileEx(
		wpath, STGM_CREATE | STGM_WRITE | STGM_SHARE_DENY_WRITE,
		FILE_ATTRIBUTE_NORMAL, TRUE, NULL, &stream);
	free(wpath);
	if (FAILED(hr) || !stream)
		return false;
	wv2_handler_snap_t *h = calloc(1, sizeof *h);
	if (!h) {
		stream->lpVtbl->Release(stream);
		return false;
	}
	h->lpVtbl = &g_snap_vtbl;
	h->ref = 1;
	h->wv = wv;
	h->req_id = req_id;
	h->path = wv2_strdup(path);
	h->stream = stream; /* takes ownership */
	/* COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG = 0 */
	hr = wv->view->lpVtbl->CapturePreview(wv->view, 0, stream, h);
	h->lpVtbl->Release(h);
	return SUCCEEDED(hr);
}

int
egfx_wv_open_devtools (egfx_wv_t *wv, bool detach)
{
	(void) detach;
	if (!wv || wv->destroyed)
		return EGFX_WV_DEVTOOLS_UNAVAILABLE;
	if (!wv->view) {
		wv->pending_devtools = true;
		return EGFX_WV_DEVTOOLS_OPENED;
	}
	return SUCCEEDED(wv->view->lpVtbl->OpenDevToolsWindow(wv->view))
		? EGFX_WV_DEVTOOLS_OPENED : EGFX_WV_DEVTOOLS_UNAVAILABLE;
}

bool
egfx_wv_capture_frame (egfx_wv_t *wv, int64_t req_id,
                       const char *format, int quality,
                       int max_width, uint64_t prev_hash,
                       const char *shm_name)
{
	(void) wv;
	(void) req_id;
	(void) format;
	(void) quality;
	(void) max_width;
	(void) prev_hash;
	(void) shm_name;
	return false;
}
