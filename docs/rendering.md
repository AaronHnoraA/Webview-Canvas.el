# Flutter → Emacs Canvas

目标是在真实的 Emacs 窗口里使用 Flutter 的组件、布局、文字排版和滚动。Emacs
负责窗格、焦点和命令，仍能在同一界面放原生文本输入区。第一目标是 macOS arm64
上的 Emacs 32，使用能提供 Canvas 动态模块接口的构建。

## 参考项目

| 项目 | 可以借鉴的做法 |
| --- | --- |
| [canvas-diagram](https://github.com/Daskeladden/canvas-diagram) | C 模块通过 `canvas_data` 取得画布像素，Cairo 直接在该内存上绘制。每次绘制重取指针，尺寸变化时重建绘图状态。适合作为 Canvas 接入、尺寸检查和关闭清理的参考。 |
| [canvas-browser](https://github.com/Daskeladden/canvas-browser#while-it-moves-and-once-it-stops) | Chromium 画页面，Emacs 负责打开页面 buffer、转发事件和显示帧。会丢弃被新输入淘汰的旧截图。它的 JPEG/PNG 截图开销说明了为什么本地 Flutter 可以从原始像素入手。 |
| [ivi-homescreen](https://github.com/toyota-connected/ivi-homescreen/blob/v3.0/docs/specs/ARCHITECTURE.md) | 自定义 Flutter embedder 把 Engine、输出后端、宿主输入和平台通道接起来。参考其职责与生命周期，macOS 侧实现按本平台 API 验证。 |
| [flt](https://github.com/jiahaog/flt) 与 [emacs-module-rs](https://ubolonton.github.io/emacs-module-rs/latest/canvas.html) | 参考预编译 Flutter Engine 的获取、绑定生成和 Rust 的 Canvas 借用约束。终端渲染的实测帧率只适用于 flt 的路径。 |
| [Flutter macOS Embedder](https://api.flutter.dev/macos-embedder/_flutter_surface_8mm_source.html) | 官方宿主可以用 IOSurface 支撑 Metal 纹理。原生 compositor 有 backing store 创建与 present 回调，可参考其缓冲区和 GPU 同步设计。 |
| [emacs-egui](https://github.com/nohzafk/emacs-egui#how-it-works) · [emacs-plinth](https://github.com/nohzafk/emacs-plinth#local-patches) | macOS 上由 Emacs redisplay 放置、裁剪和隐藏模块提供的 NSView。可比较 `FlutterViewController.view` 的挂载和焦点管理。它的 `native` xwidget 依赖 emacs-plinth 补丁，GPU 路径也可以独立使用预编译的 plinth 做对照。 |
| [Emacs GFX 原生 provider 指南](https://emacs-gfx.github.io/native-providers/) | 比较无需修改 Emacs C 核心的原生视图容器。其 `native-container` 模式把窗口句柄交给拥有自己 swapchain 的运行时。先验证能否挂载 Flutter 的 AppKit 视图、正确裁剪以及反复释放。 |
| [fluttmacs 架构](https://github.com/modeverv/fluttmacs/blob/master/ARCHITECTURE.md) | Flutter 在外层承载 GNU Emacs 的终端。借鉴可替换后端、能力报告、FakeEmacsBackend 和拟真的输入、resize、关闭测试。 |
| [ob-flutterui](https://github.com/jwill/ob-flutterui) · [实现说明](https://jwill.dev/blog/2026/08/24/Display-Flutter-UI-in-emacs.html) | 用 Flutter golden test 从 Org 代码块生成静态图像。可复用测试手法，对照 Dart 测试渲染和 Canvas 输出的颜色、排版与裁剪。 |

## 已核对的接口

- Emacs 模块接口 `canvas_data` 返回连续的 ARGB32 像素；指针依赖画布存活与当前尺寸。
  原生模块写完后调用 `canvas-refresh`，无需重读 Lisp 图像数据。Cocoa 路径当前仍重建并逐像素填充
  pixmap，直接写入 Canvas 像素只去掉了上游的转换和 Lisp 对象分配。
  [Canvas 提交](https://github.com/emacs-mirror/emacs/commit/d5f515e4a3350079330c2e80f3681d140d649c88) · [Cocoa 显示实现](https://github.com/emacs-mirror/emacs/blob/master/src/image.c)
- Flutter 的 C Embedder API 支持软件输出回调、Metal 输出、窗口指标、键盘和指针事件。
  软件回调的缓冲区归 Engine 所有，需要在回调返回前复制要保留的数据。接入时用
  测试色块检查字节序、stride、透明度和裁剪。自定义宿主还要验证当前 Engine
  构建的导出、软件渲染能力和 Dart 产物能否配套运行。
  [Flutter Embedder C API](https://github.com/flutter/flutter/blob/master/engine/src/flutter/shell/platform/embedder/embedder.h)

## 建议的实现边界

1. **Flutter 宿主**加载一个正常的 Flutter widget 树，从 Engine 获取成品帧，
   接收尺寸、缩放和交互事件，通过消息把页面动作发回 Emacs。原型先做一块可见画布。
2. **Emacs 动态模块**接收原始帧，把像素写到该窗格当前的 Canvas。第一条链路用
   软件回调和有界 mailbox。发布方写入空闲槽，主线程只处理最新且尺寸仍匹配的帧，
   复制完成后释放槽。宿主拆成独立进程时可对照共享内存的帧交换。
3. **Elisp 包**管理普通 buffer 中的 Canvas、原生键位、焦点和资源生命周期。
   Canvas 实例跟随窗格，业务数据可以共享。隐藏时暂停发帧，关闭或宿主退出时释放资源，
   旧尺寸和已关闭实例的回调失效。应用上传结构化状态和主题值，Flutter 返回带参数的动作，
   Elisp 通过该应用登记的命令处理。

列表、文档和聊天用稳定的项目 ID 保留选中项、滚动锚点与组件状态。首次打开或重连
发送状态快照，平时合并并发送变化的记录，避免在流式回包时反复序列化整个会话。

软件输出先用于测完整链路。若 Flutter 光栅化占主要开销，再测试 Metal 生成
IOSurface-backed 纹理。若 Cocoa 的 Canvas 刷新占主要开销，则单独评估原生呈现接口，
包括让 Cocoa 层消费共享 surface。IOSurface 本身无法省去现有 `canvas-refresh` 的
最后一次 pixmap 填充。比如 1200 × 800 逻辑像素的 2× 窗格，一份完整的像素帧
就是 14.65 MiB，每秒 60 帧时单次全帧复制的负载约 879 MiB/s，尚未计入其它复制和渲染。

另一条独立原型直接嵌入 `FlutterViewController` 的原生视图来保留 AppKit 输入
与呈现链路。它需要管理原生视图和 Emacs 窗格的定位、叠放与焦点。
本地 Portal 的 `NativeHost` 可参考这些行为，对外 `portal_view_attach` 接收
的是 Portal 管理的视图对象。Flutter controller 需要自己的挂接与释放逻辑。

## 演示与验证

用同一个 Counter 验证两条后端的启动、点击、动画、resize 与释放。长列表、可选中
中英文文本和原生输入区作为后续交互和负载测试。完整阶段见 [技术路线](roadmap.md)。

- 用亮色方向标和透明边缘检查坐标、格式、缩放与裁剪。在 Retina 窗格拖动改变大小，
  确认新尺寸只接收对应的帧，窗口切换后鼠标命中依然准确。
- 分开测 Flutter 出帧、模块写入像素、Cocoa 重绘的 p50/p95、掉帧、CPU 和 RSS。
  分别记录 1× 与 2×，测试连续滚动、可见列表持续更新与静止页面。用同一尺寸的
  纯 Canvas 更新作为显示基线。Canvas 刷新调用返回和实际屏幕呈现分开计时。
- 验证隐藏、重开、关闭、宿主退出，以及图形能力缺失时应用的文本入口。
  第一版的这些结果作为选取下一个迁移对象的依据。

## 开发工具

现有 Flutter 应用可以用 `flutter-run-or-hot-reload` 在普通 Flutter 目标上开发。
设备选择器读取 `flutter devices --machine`，热重载由 `flutter run` 处理。
[amake/flutter.el 源码](https://github.com/amake/flutter.el/blob/master/flutter.el)

Canvas 接入这套工作流需要注册 Flutter 自定义设备，并在开发模式下启用 Dart VM
服务。日常使用继续分发可独立启动的 Canvas bundle。
