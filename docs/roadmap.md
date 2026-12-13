# Emacs–Flutter 技术路线

2026-12-13 · 设计与可行性调研

首版支持 Apple Silicon macOS、Emacs 32 Native Canvas 与官方 Flutter Engine。
宿主可独立分发，应用可接入原生 Emacs 编辑、命令与已有网页视图。

## 架构

Flutter 提供 Widget、布局、文字、主题、动画和局部状态。Elisp 管理 Buffer、
Window、Command、Project、Org 和 TRAMP，Native embedder 管理 Engine、帧、
线程和平台消息。Dart SDK 通过版本化 RPC 与 Elisp 交互，使应用的业务逻辑可
更换宿主。每一份应用状态明确指定所有者。

Flutter 可以管理应用内文本。需要 Evil、isearch、Org、LSP 或 Emacs 撤销语义
时打开真实 Buffer。Canvas 版的键盘、鼠标和 IME 分别验收，中文输入覆盖
preedit、selection、commit 和焦点切换。Dart–Elisp 方法显式登记权限，使用
请求 ID、超时与取消。宿主调用如 `buffer/open` 和 `project/context` 通过
能力协商启用。Emacs 进程内的原生模块与 Emacs 共享权限。

## 两个原型

| 路径 | 第一阶段 | 后续 |
| --- | --- | --- |
| Canvas | 软件 present 回调在合法生命周期内把帧复制进有界 mailbox，Emacs 主线程写 Canvas 并刷新。单独传递输入和 RPC，使用 generation 隔离过时帧。 | 比较 `FlutterSoftwareBackingStore2` 和宿主所有的 BGRA backing store。只有证明生命周期、Engine 重用和 redisplay 同步都安全，才研究直接写 Canvas。 |
| macOS 原生 View | 用官方 `FlutterEngine` 和 `FlutterViewController` 运行同一个 Counter，验证在 Emacs 窗格内接入 AppKit 视图并释放。 | 比较焦点、裁剪、尺寸、多窗口、插件和 GPU 呈现。按实测决定是否作为 macOS 默认后端。 |

两条路径共用同一个最小 Dart 应用，各自可独立验证。Flutter 和 Emacs 优先
匹配现成的官方 SDK、Engine framework 和 Emacs app。Rust 是原生桥的首选候选，
AppKit 部分可用 Objective-C 或 Swift，ABI 探针可直接使用 C。通过 macOS CI
编译项目自己的小型模块及 demo，向本机分发预编译产物。本机编译用于必要的
诊断。优先在 CI 或本机核验归档的 arm64 slice、导出符号和对应的 Dart 资源，
再冻结版本。详见 [M0 核验](m0-environment.md)。

## 阶段与验收

| 阶段 | 可验证的交付 |
| --- | --- |
| M0 | 固定 Emacs 提交、SDK、Engine 和资源，确认 arm64 ABI、Canvas 像素写入与 Cocoa 显示。 |
| M1 | Counter 软件帧进入 Canvas，可点击、动画、resize、关闭，Emacs 命令保持响应。原生 View 可行性演示独立推进。 |
| M2 | 通用宿主、资源清理、帧调度、版本化 Dart–Elisp RPC；重复 resize/kill/reopen 后没有迟到事件进入已关闭或改尺寸的视图。 |
| M3 | 精确滚动、键盘、剪贴板和中文 IME；验证 Retina、分屏、窗口焦点、隐藏后停止发帧。 |
| M4 | Canvas 原始填充、官方独立 Flutter 窗口、Canvas 宿主、原生 View 同场景对照；分开记录 Engine、帧交接、redisplay 和实际呈现。 |
| M5 | 基于已有 Agent Shell 与 ACP 迁移第一个完整应用，覆盖流式内容、工具、权限、取消、恢复、长历史和打开原生编辑 Buffer。Agent 队列可作为迁移前的小型验证应用。 |
| M6 | Agent Flow、科研界面及其他工具逐项迁移。节点编辑按实际组件生态选择 Flutter 或 Portal，Web 和 Ghostty 继续使用 Portal。 |

基准按相同机器、物理像素尺寸、DPR、SDK 和构建模式运行。记录启动、光栅化、
帧交付、复制和呈现延迟，输入延迟 p50/p95/p99、丢帧、Emacs 命令响应、CPU、
RSS 和空闲消耗。一次满帧复制的逻辑字节量是 `width × height × 4 × FPS`。
60 FPS 是常用窗口动画的目标，实际帧率、零拷贝和插件兼容性以实验为准。

[同类项目与平台接口](rendering.md)
