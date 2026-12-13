# M0 环境核验

2026-12-13 · Apple Silicon macOS

| 项目 | 当前证据 |
| --- | --- |
| Emacs 候选版本 | Emacs+ 32.0.50，开发提交 `93fd5a4af1bcb103be767825f978e990106ed5fa`，arm64。安装包自带 `emacs-module.h`，其中有 `canvas_data`。 |
| Canvas 模块 ABI | 用安装包头文件编出 arm64 测试模块。批处理 Emacs 加载模块，在同一块 64×48 画布上写入并逐像素读回两帧 ARGB32 测试色块。 |
| Cocoa 验证 | 本次新 Cocoa 实例未运行到探针。命令行直启退出，Launch Services 启动返回 `kLSNoExecutableErr`。真实窗格的显示、坐标和性能仍待验证。 |
| Flutter 候选版本 | SDK 3.50.3，Dart 3.14.3，Engine revision `95122026668d749d712dbdb069255e7385e5029f`。已核对 Embedder framework 的 arm64 slice 和 C API 导出，并运行由匹配的 Dart compiler 与 Flutter framework 构建的 debug Counter。 |
| 本机工具链 | PATH 中无 Flutter CLI。通过单次下载的主机地址解析获取官方预编译归档及所需的 Dart 编译组件。用 Command Line Tools 编译小型 C 宿主和验证模块。 |

## 使用预编译产物

Flutter 3.50.3 的官方构建配置把 debug `FlutterEmbedder.framework.zip` 发布在
`darwin-x64` 路径。相同 tag 的打包脚本使用 `lipo` 合成 arm64 和 x64。
归档路径因此不能用来判断架构，应在取得文件后运行 `lipo -verify_arch arm64`
并检查 Flutter C API 的导出。本次下载的归档 SHA-256 为
`d215c5d1a6fc6c740d6e8a92d078b848f8621d022fd48f69235655cba455db9a`。
[3.50.3 Engine revision](https://github.com/flutter/flutter/blob/3.50.3/bin/internal/engine.version) · [上传配置](https://github.com/flutter/flutter/blob/3.50.3/engine/src/flutter/ci/builders/mac_host_engine.json) · [归档脚本](https://github.com/flutter/flutter/blob/3.50.3/engine/src/flutter/sky/tools/create_embedder_framework.py)

- Canvas demo 使用 [官方 Embedder framework 候选](https://storage.googleapis.com/flutter_infra_release/flutter/95122026668d749d712dbdb069255e7385e5029f/darwin-x64/FlutterEmbedder.framework.zip)。首个验证使用 debug
  Engine 和该 SDK 生成的 debug bundle，正式性能对照另用两端匹配的构建模式。
- 原生 View demo 使用 [官方 Apple Silicon Flutter SDK 候选](https://storage.googleapis.com/flutter_infra_release/releases/stable/macos/flutter_macos_arm64_3.50.3-stable.zip) 对应的
  `FlutterMacOS.framework`。Xcode 构建放在 arm64 macOS CI。应用和 dylib
  日常从预编译包运行。
- 将其他归档的 SHA-256、framework 头文件及架构、SDK 与 Engine revision
  和 app bundle 构建模式一并写入项目版本锁。项目原生模块和两个 demo 由 CI
  构建并打包；Emacs 与 Flutter Engine 使用兼容的上游预编译产物。

## Counter 实验

软件宿主在回调中复制帧，由单独进程写原始 ARGB32。Elisp 把同一个 Canvas spec
挂在 buffer 上，收到帧通知后调用 `canvas-refresh`。测试向 Flutter 的真实 Widget
发送点击，计数从 0 变为 1。批处理 Emacs 的测试逐字节比较了点击前后两帧和 Canvas
内存，并验证了退出清理。实验包可以在图形 Emacs 里用预编译宿主启动。

图形 Emacs 的现场截图已确认 Counter 可以填满窗格并接受点击。调整尺寸前后，软件
宿主和 Emacs Canvas 的测试验证了帧尺寸、同一个 Flutter 进程以及递增状态。独立
Canvas mode 的回归测试验证了启用全局 Evil 时光标仍保持关闭。原生宿主改用
Core Foundation 事件源接收输入和出帧，静止 Counter 无新增帧，关闭调试 VM 服务。

本机用同一个 960×540 Counter 各回放十次点击。逐事件等待和轮询的宿主从写入点击
到发布新帧的 p50 为 287.6 ms，事件驱动宿主为 17.9 ms。1500×900 静止测试中，
两者在 4 秒内都未发布新帧。计时端点是宿主帧通知，Cocoa 呈现时间需另测。

高 DPI 字体、实际屏幕呈现时延和原生 Flutter View 仍待验证。
