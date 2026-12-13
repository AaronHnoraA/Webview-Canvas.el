import 'package:emacs_host/emacs_host.dart';
import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';

void main() => runApp(const Counter());

class Counter extends StatefulWidget {
  const Counter({super.key});
  @override
  State<Counter> createState() => CounterState();
}

class CounterState extends State<Counter> {
  int count = 0;
  late final EmacsHost host;

  @override
  void initState() {
    super.initState();
    HardwareKeyboard.instance.addHandler(handleKey);
    host = EmacsHost(methods: {'counter/get': (_) => count});
    host.call('demo/echo', 'Flutter 你好').then((value) {
      debugPrint('HOST_ECHO=$value');
    }, onError: (Object error) {});
  }

  @override
  void dispose() {
    HardwareKeyboard.instance.removeHandler(handleKey);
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
    if (event is! KeyDownEvent || event.logicalKey != LogicalKeyboardKey.arrowUp) {
      return false;
    }
    increment();
    return true;
  }

  @override
  Widget build(BuildContext context) {
    return Directionality(
      textDirection: TextDirection.ltr,
      child: ColoredBox(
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
              ],
            ),
          ),
        ),
      ),
    );
  }
}
