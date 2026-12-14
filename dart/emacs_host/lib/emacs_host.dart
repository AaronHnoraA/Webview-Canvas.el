import 'dart:async';
import 'dart:convert';

import 'package:flutter/services.dart';

typedef EmacsMethod = FutureOr<Object?> Function(Object? params);

/// Typography from the Emacs frame and the session's associated text buffer.
class EmacsAppearance {
  const EmacsAppearance({
    required this.fontFamily,
    this.fontFamilyFallback = const [],
    required this.fontSize,
    required this.lineHeight,
    required this.textScale,
  });

  final String fontFamily;
  final List<String> fontFamilyFallback;
  final double fontSize;
  final double lineHeight;
  final double textScale;

  static EmacsAppearance? fromMessage(Object? value) {
    if (value is! Map) return null;
    final family = value['fontFamily'];
    final fallback = value['fontFamilyFallback'];
    final size = value['fontSize'];
    final height = value['lineHeight'];
    final scale = value['textScale'];
    if (family is! String || size is! num || height is! num || scale is! num) {
      return null;
    }
    return EmacsAppearance(
      fontFamily: family,
      fontFamilyFallback: fallback is List
          ? List.unmodifiable(fallback.whereType<String>())
          : const [],
      fontSize: size.toDouble(),
      lineHeight: height.toDouble(),
      textScale: scale.toDouble(),
    );
  }
}

class EmacsHostError implements Exception {
  const EmacsHostError(this.code, this.message);

  final String code;
  final String message;

  @override
  String toString() => 'EmacsHostError($code, $message)';
}

class EmacsRequest {
  const EmacsRequest(this.result, this.cancel);

  final Future<Object?> result;
  final void Function() cancel;
}

class _Pending {
  _Pending(this.completer, this.timeout);

  final Completer<Object?> completer;
  final Timer timeout;
}

/// An app's bridge to an Emacs Flutter session.
///
/// Expose only the app methods you want Emacs to invoke. The app can also run
/// with an ordinary Flutter runner and handle a missing host independently.
class EmacsHost {
  EmacsHost({
    Map<String, EmacsMethod> methods = const {},
    void Function(EmacsAppearance)? onAppearance,
  })
      : _methods = Map.of(methods) {
    if (_active != null) {
      throw const EmacsHostError('already_open', 'The isolate has an active Emacs bridge');
    }
    _channel.setMessageHandler(_receive);
    _active = this;
    if (onAppearance != null) {
      void update(Object? value) {
        final appearance = EmacsAppearance.fromMessage(value);
        if (!_closed && appearance != null) onAppearance(appearance);
      }
      _methods['host/appearance-changed'] = (value) {
        update(value);
        return null;
      };
      unawaited(call('host/appearance').then(update, onError: (Object _) {}));
    }
  }

  static EmacsHost? _active;

  static const _channel = BasicMessageChannel<String>(
    'emacs-flutter/host.v1',
    StringCodec(),
  );

  final Map<String, EmacsMethod> _methods;
  final _pending = <int, _Pending>{};
  final _running = <int>{};
  int _nextId = 0;
  bool _closed = false;

  Future<Set<String>> capabilities() async {
    final result = await call('host/hello');
    if (result is! Map || result['version'] != 1) {
      throw const EmacsHostError('protocol', 'Unsupported Emacs protocol');
    }
    final methods = result['capabilities'];
    return methods is List ? methods.whereType<String>().toSet() : {};
  }

  Future<Object?> call(
    String method, [
    Object? params,
    Duration timeout = const Duration(seconds: 5),
  ]) =>
      request(method, params, timeout).result;

  EmacsRequest request(
    String method, [
    Object? params,
    Duration timeout = const Duration(seconds: 5),
  ]) {
    if (_closed) {
      throw const EmacsHostError('closed', 'The bridge is closed');
    }
    final id = ++_nextId;
    final completer = Completer<Object?>();
    final timer = Timer(timeout, () => _cancel(id, 'timeout'));
    _pending[id] = _Pending(completer, timer);
    unawaited(_send({
      'type': 'request',
      'id': id,
      'method': method,
      'params': params,
    }).catchError((Object error) {
      _finish(id, error: error);
    }));
    return EmacsRequest(completer.future, () => _cancel(id, 'cancelled'));
  }

  Future<void> _send(Map<String, Object?> fields) async {
    final encoded = jsonEncode({'v': 1, ...fields});
    if (utf8.encode(encoded).length > 262139) {
      throw const EmacsHostError('too_large', 'RPC message exceeds the limit');
    }
    await _channel.send(encoded);
  }

  void _finish(int id, {Object? value, Object? error}) {
    final pending = _pending.remove(id);
    if (pending == null) return;
    pending.timeout.cancel();
    if (error == null) {
      pending.completer.complete(value);
    } else {
      pending.completer.completeError(error);
    }
  }

  void _cancel(int id, String code) {
    if (!_pending.containsKey(id)) return;
    _finish(id, error: EmacsHostError(code, 'RPC request ended'));
    unawaited(_send({'type': 'cancel', 'id': id}).catchError((Object _) {}));
  }

  Future<String> _receive(String? encoded) async {
    if (encoded == null || _closed) return '';
    final Object? message;
    try {
      message = jsonDecode(encoded);
    } on FormatException {
      return '';
    }
    if (message is! Map || message['v'] != 1) return '';
    final id = message['id'];
    if (id is! int || id <= 0) return '';
    switch (message['type']) {
      case 'request':
        final method = message['method'];
        if (method is String && _running.add(id)) {
          unawaited(_answer(id, method, message['params']));
        }
      case 'cancel':
        _running.remove(id);
      case 'result':
        _finish(id, value: message['value']);
      case 'error':
        final code = message['code'];
        final description = message['message'];
        _finish(id, error: EmacsHostError(
          code is String ? code : 'remote_error',
          description is String ? description : 'Remote request failed',
        ));
    }
    return '';
  }

  Future<void> _answer(int id, String method, Object? params) async {
    final handler = _methods[method];
    Map<String, Object?> response;
    if (handler == null) {
      response = {'type': 'error', 'code': 'method_not_found', 'message': 'Unknown Flutter method'};
    } else {
      try {
        response = {'type': 'result', 'value': await handler(params)};
        jsonEncode(response);
      } catch (error) {
        response = {'type': 'error', 'code': 'handler_error', 'message': error.toString()};
      }
    }
    if (_running.remove(id) && !_closed) {
      try {
        await _send({'id': id, ...response});
      } on EmacsHostError {
        await _send({'id': id, 'type': 'error', 'code': 'too_large', 'message': 'RPC response exceeds the limit'});
      }
    }
  }

  void close() {
    if (_closed) return;
    _closed = true;
    _channel.setMessageHandler(null);
    _active = null;
    _running.clear();
    for (final id in _pending.keys.toList()) {
      _finish(id, error: const EmacsHostError('closed', 'The bridge is closed'));
    }
  }
}
