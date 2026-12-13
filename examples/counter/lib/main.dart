import 'package:emacs_host/emacs_host.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

void main() => runApp(const Counter());

class Counter extends StatefulWidget {
  const Counter({super.key});
  @override
  State<Counter> createState() => CounterState();
}

class CounterState extends State<Counter> with SingleTickerProviderStateMixin {
  int count = 0;
  final input = TextEditingController();
  final inputFocus = FocusNode();
  late final EmacsHost host;
  late final AnimationController motion;

  @override
  void initState() {
    super.initState();
    motion = AnimationController(vsync: this, duration: const Duration(seconds: 1));
    HardwareKeyboard.instance.addHandler(handleKey);
    host = EmacsHost(methods: {
      'counter/get': (_) => count,
      'counter/input': (_) => input.text,
      'counter/animate': (value) {
        if (value == true) {
          motion.repeat(reverse: true);
        } else {
          motion.stop();
        }
        return motion.isAnimating;
      },
    });
    host.call('demo/echo', 'Flutter 你好').then((value) {
      debugPrint('HOST_ECHO=$value');
    }, onError: (Object error) {});
  }

  @override
  void dispose() {
    HardwareKeyboard.instance.removeHandler(handleKey);
    inputFocus.dispose();
    input.dispose();
    motion.dispose();
    host.close();
    super.dispose();
  }

  void increment() {
    setState(() {
      count++;
      debugPrint('COUNTER=$count');
    });
  }

  bool handleKey(KeyEvent event) {
    if (event is KeyDownEvent && event.logicalKey == LogicalKeyboardKey.arrowLeft) {
      debugPrint('LEFT_SHIFT=${HardwareKeyboard.instance.isShiftPressed}');
    }
    if (event is! KeyDownEvent || event.logicalKey != LogicalKeyboardKey.arrowUp ||
        inputFocus.hasFocus) {
      return false;
    }
    increment();
    return true;
  }

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      debugShowCheckedModeBanner: false,
      theme: ThemeData.dark(),
      home: Listener(
        onPointerMove: (event) => debugPrint('MOVE=${event.localPosition.dx},${event.localPosition.dy}'),
        onPointerSignal: (event) {
          if (event is PointerScrollEvent) {
            debugPrint('SCROLL=${event.scrollDelta.dx},${event.scrollDelta.dy}');
          }
        },
        child: Material(
        color: const Color(0xFF141827),
        child: Align(
          alignment: Alignment.topCenter,
          child: Padding(
            padding: const EdgeInsets.only(top: 34),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                const Text('emacs-flutter', style: TextStyle(color: Color(0xFFDCE5F3), fontSize: 23, fontWeight: FontWeight.w600)),
                const SizedBox(height: 21),
                Text('$count', style: const TextStyle(color: Color(0xFFC3F5E4), fontSize: 62, fontWeight: FontWeight.w600)),
                const SizedBox(height: 22),
                Semantics(
                  button: true,
                  child: GestureDetector(
                    behavior: HitTestBehavior.opaque,
                    onTap: increment,
                    child: Container(
                      width: 168,
                      height: 48,
                      alignment: Alignment.center,
                      decoration: BoxDecoration(color: const Color(0xFF8CE5C9), borderRadius: BorderRadius.circular(12)),
                      child: const Text('Increment', style: TextStyle(color: Color(0xFF142521), fontSize: 17, fontWeight: FontWeight.w600)),
                    ),
                  ),
                ),
                const SizedBox(height: 12),
                SizedBox(
                  width: 220,
                  child: TextField(
                    controller: input,
                    focusNode: inputFocus,
                    decoration: const InputDecoration(hintText: 'Type here', isDense: true),
                  ),
                ),
                AnimatedBuilder(
                  animation: motion,
                  child: const ColoredBox(color: Color(0xFF8CE5C9), child: SizedBox(width: 16, height: 3)),
                  builder: (_, child) => Transform.translate(
                    offset: Offset(120 * motion.value - 60, 10),
                    child: child,
                  ),
                ),
              ],
            ),
          ),
        ),
      )),
    );
  }
}
