# Emacs Web Runtime

一个应用实例对应一个 Emacs Buffer。EGFX 把系统 WebView 嵌入 Emacs 窗口。网页使用 HTML、CSS 和 JavaScript，后端自行管理应用数据。外部 Brave 路由与通用网页 Agent 留待单独迁移。

## 宿主与窗口

`ewv.el` 是应用入口。`webview-canvas.el` 负责创建和回收容器、窗口几何和原生事件。Agent Shell 已经直接使用这一层，正文之下的原生草稿继续由 Emacs 编辑。常规 Web 应用使用普通 Buffer，由 `display-buffer` 决定普通窗口、侧窗或其他 Frame。一个 Buffer 同时显示在多个窗口时，容器跟随其中的活动窗口。关闭 Buffer 会销毁容器并取消未完成请求。

鼠标、滚动、IME 和网页内快捷键走 WebView 的原生输入。显式焦点切换把控制权交给 Emacs 或 WebView。全局键位仲裁须按原生平台验证，尤其是组合键前缀、IME 候选窗和取消后的焦点恢复。

## 页面与能力

默认使用临时网站数据存储。需要持久状态的应用显式指定原生持久 Data Store 和应用数据目录。在缺少命名 Data Store API 的旧版 macOS 上，底层 provider 会使用 WKWebView 的默认持久存储。应用数据库、会话和文件继续由各自后端管理。临时网站数据存储只限制网站数据的持久化。

Elisp 向已登记的 HTTP(S) Origin 的顶层文档安装 `emacs` 桥接。安装时重新核对真实的 `location.origin`，每个文档生成独立凭据。宿主只接收携带当前文档凭据的请求。跨文档导航、错误和关闭撤销凭据、取消未完成的请求。来源字符串出自页面消息时无法作为授权依据。应用方法由 Elisp 显式登记。

页面和 Elisp 通过异步请求、通知和订阅交换 JSON。Elisp 调用方通过 `ewv-agent-grant` 单独授权视图和操作。通用 DOM 操作、原生截图和显式业务方法使用同一个授权对象。任意 JavaScript 只由可信 Elisp 调用。CLI、RPC 和 MCP 可以在各自的会话授权层接入这一接口。

`ewv-state` 返回页面加载状态、当前 URL、文档代数、可见性、焦点和桥接状态。`ewv-subscribe` 可监听 `ready` 和 `bridge-ready`，分别对应系统 WebView 加载完成和 JS 消息可用。隐藏保持文档与应用状态，挂载回来时恢复可见状态。页面可订阅 `emacs.on("view.lifecycle", handler)` 按可见性调整自己的任务，也可读取 `emacs.state`。前进、后退、重载或网页进程失败会使旧文档请求失效。关闭 Buffer 释放原生容器、监听器和待处理请求。

`view.inspect` 返回编号控件和 `snapshot`。配合 `{snapshot, index}` 执行 DOM 操作，每次操作后重新观察。控件离开文档、语义发生变化或者页面路由改变时，需要获取新快照。当前快照用于顶层文档，最多包含 80 个在布局中可见的控件，忽略字段当前值。DOM 按键由页面处理合成事件。

Noema 的 `@@pack(noema-webview)` 提供交互和开发两份 Skill。`noema:api:emacs:webview` 接收用户在 Emacs 授出的临时凭据，可分配只读检查或页面交互权限。授权绑定单个 Buffer 和来源，20 分钟后过期。关闭、跨来源导航和手动撤销结束授权。

## 应用迁移与验收

| 阶段 | 可验证结果 |
| --- | --- |
| 应用宿主 | URL、临时和持久存储、Buffer 回收、焦点、窗口迁移、按来源授权的消息均有批处理覆盖。 |
| Agent Shell | 沿用现有原生草稿和 ACP，通过同一个 EGFX 容器展示对话。 |
| Noema 与 Lean | 优先使用 `ewv`。Noema 复用客户端及文档登记，Lean 保留 LSP 与 HTTP/SSE 通道。宿主不可用时沿用各自原有入口。 |
| Agent 能力 | Elisp 支持 DOM 检查与交互、原生截图及命名业务调用。Noema API 接入授权 DOM 检查和交互。 |
| Brave | 暂缓。 |
| 真机验收 | 待测可见及隐藏内存、输入到呈现延迟、滚动、IME、分屏、焦点和关闭后的资源释放。 |

原生 provider 与上游版本见 [UPSTREAM.md](../vendor/egfx-browser/UPSTREAM.md)。浏览器业务层与应用宿主的建立顺序见 [实施计划](superpowers/plans/2026-12-14-emacs-web-runtime.md)。
