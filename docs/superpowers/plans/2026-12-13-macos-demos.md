# macOS Flutter demo 实施计划

> 实施时使用 executing-plans，按下列步骤提交与验证。

**目标**是在 Apple Silicon macOS 上得到可独立运行的 Canvas 和原生 View 演示，并让日常试用从预编译包启动。

**架构**由一个 Dart Counter 提供同一套界面。软件路径用 C Embedder API 把帧交给 Canvas，原生路径从官方 Flutter macOS 宿主取得原生视图。两个原型分别运行，后续再抽取 SDK 和通用会话接口。

**技术栈** Flutter/Dart、Emacs 32、Rust/C ABI、macOS AppKit、arm64 macOS CI。

**依据** [技术路线](../../roadmap.md) · [M0 环境核验](../../m0-environment.md)

## 通用约束

- 第一阶段只支持已经核对的 arm64 Emacs、Flutter SDK、Engine 与 bundle 组合。默认使用上游二进制和 CI 构建的项目产物。
- Emacs 主线程短时取得 Canvas 指针，复制后再调用 `canvas-refresh`。后台线程只拥有与 Emacs 分离的内存。
- 原型只做 Counter、点击、动画、resize、显示与清理。通用 SDK、IME、插件和 Agent Shell 各自按路线图后续推进。

## M0 核验与打包入口

文件为 `toolchain/versions.env`、`tools/check-artifacts.sh`、`tests/canvas-probe.c`、`tests/canvas-probe.el` 和 `.github/workflows/macos-demos.yml`。

- [ ] 在 macOS arm64 CI 检查候选归档可取，经 `lipo -verify_arch arm64`、头文件和导出符号检查后写入其 SHA-256 及 SDK、Engine、Emacs revision。缺少文件或 slice 时脚本以非零状态退出。
- [ ] 把本次 Canvas 探针写成可重复测试。验证两个 64×48 测试色块帧能写入和读回，在 Cocoa 驱动中验证同一 image spec 经 `canvas-refresh` 和 redisplay 后挂在可见 buffer 上。
- [ ] CI 打包探针并保存构建日志及版本清单。在本机直接加载 CI 产物，确认无需编译即可运行。

## 共享 Counter

文件为 `examples/counter/pubspec.yaml`、`examples/counter/lib/main.dart` 和 `examples/counter/test/counter_test.dart`。

- [ ] Widget test 断言初值为 0、一次点击后为 1，动画结束后状态仍为 1。窗口变窄后按钮仍可见，Widget 没有布局溢出。
- [ ] 用 Flutter 官方组件实现 `CounterApp` 与 `main()`，静止时无持续动画。运行测试并由 CI 产出同一 Flutter SDK 构建的 bundle。

## Canvas 演示

文件为 `native/src/engine.rs`、`native/src/frame.rs`、`native/src/lib.rs`、
`lisp/emacs-flutter-canvas.el`、`tests/canvas-demo-tests.el`。

- [ ] 给 mailbox 写入测试，提交第 1、2 帧后只读到第 2 帧。切换 generation 后旧帧不能读取。用带 padding 的测试帧检查正确跳过每行尾部，没有越界或颜色通道互换。
- [ ] 用 `FlutterSoftwareRendererConfig`、`FlutterCustomTaskRunners` 和匹配的 debug bundle 启动 Engine。帧回调在返回前把像素复制进 mailbox，保留 `width`、`height`、`row_bytes`、序号与 generation。
- [ ] Elisp 通过会话句柄打开、调整尺寸、提交指针事件并关闭。模块只在主线程短时借用 Canvas 并写入。仅在读取到新帧时调度刷新。
- [ ] 使用真实 Cocoa 窗格点击 Counter。重复隐藏、显示、resize 和 kill buffer，延迟到达的回调不能更新过时画布。检查空闲时停止刷新和同一时间可用的原生 Emacs 命令。

## 原生 View 演示

文件为 `examples/counter/macos/`、`native/macos/flutter-view.mm` 和 `lisp/emacs-flutter-native.el`。

- [ ] 在 CI 用官方 macOS runner 构建同一 Counter，先运行独立窗口，确认显示、点击和 resize。
- [ ] 独立验证 `FlutterViewController` 在 Cocoa 主线程创建、挂接到 Emacs 窗格区域、在窗口调整时同步尺寸，关闭后移除视图并释放控制器。焦点切出回到 Emacs，关闭后旧回调不再挂接。
- [ ] 两个 demo 产物都记录 SDK、Engine ABI、Emacs 版本和构建模式，附可复用的运行命令。原生 View 验证复用 Portal 的几何与焦点思路，框架本身可独立安装。

## 对照验证

- [ ] 使用相同 Counter、物理尺寸、DPR 与构建模式。记录空闲 CPU、动画帧间隔、输入到实际显示的延迟，以及 Canvas 侧的裸像素填充和刷新开销。
- [ ] 核对能力缺失、迟到帧、非紧密 stride、频繁 resize、关闭与重开各自的测试记录。没有完成的实验以未验证标记。
