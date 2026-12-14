# Emacs Web Runtime implementation plan

**Goal** 提交可由旧应用逐步接入的轻量 Emacs Web 应用宿主。

**Architecture** 原生渲染和窗口几何继续由 EGFX 及系统 WebView 管理。新增 Elisp 应用接口负责生命周期、Origin 授权和消息。应用服务各自持有状态。

**Tech Stack** Emacs Lisp、HTML、JavaScript、EGFX Native Container、系统 WebView。

**Spec** [Emacs Web Runtime](../../runtime.md)

## 宿主与桥接

- [x] 在 `tests/webview-canvas-tests.el` 加 URL、存储、关闭与窗口所有权回归。
- [x] 接入 provider 的 URL、导航、焦点、截图回调和可选持久存储，复用 Agent Shell 的现有容器。
- [x] 在 `tests/ewv-tests.el` 覆盖来源规范化、过期文档、请求取消、主题和键位。
- [x] 在 `lisp/ewv.el` 和 `assets/ewv-bridge.js` 接通应用请求。用 JavaScript 测试覆盖同源、凭据撤销和异步错误。
- [ ] 在有桌面会话的平台检查输入、分屏和关闭。

## 应用和 Agent 接入

- [x] 把 Noema 的页面创建、聚焦和命令改接应用宿主，保留已有文档客户端。
- [x] 把 Lean Infoview 的显示层从 xwidget 换成应用宿主，继续使用现有 LSP proxy 与 HTTP/SSE。
- [x] 通过 Elisp 视图授权提供检查、点击、输入、按键、滚动、截图和业务调用，并验证跨 Origin 拦截。
- [ ] 对接 CLI、RPC 或 MCP 的会话授权。
- [ ] Brave 暂缓，先保留现有普通 URL 和搜索配置。
- [ ] 按同一真机负载比较输入延迟、内存、滚动和隐藏资源。
