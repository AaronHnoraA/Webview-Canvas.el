#include "FlutterEmbedder.h"
#include <CoreFoundation/CoreFoundation.h>
#include <pthread.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static pthread_mutex_t guard = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *frame, *snapshot;
static size_t width, height;
static char frame_slot, snapshot_slot;
static double pixel_ratio;
static unsigned int generation, frames;
static bool ready, visible;
static const char rpc_channel[] = "emacs-flutter/host.v1";
static const char text_channel[] = "flutter/textinput";

struct host {
  FlutterEngine engine;
  CFRunLoopRef loop;
  CFRunLoopSourceRef redraw;
  const char *directory;
  unsigned int seen;
  unsigned int awaiting;
  char line[262144];
  size_t used;
  bool frame_credit;
  bool mapped_frames;
  bool rgba_frames;
  bool pointer_down;
  int pointer_button;
  int pointer_x;
  int pointer_y;
  bool discard_line;
  bool success;
};

static bool present(void *data, const void *pixels, size_t stride, size_t rows) {
  struct host *host = data;
  pthread_mutex_lock(&guard);
  const bool updated = visible && frame && rows == height && stride == width * 4;
  if (updated) {
    memcpy(frame, pixels, stride * rows);
    ++frames;
    ready = true;
  }
  pthread_mutex_unlock(&guard);
  if (updated) {
    CFRunLoopSourceSignal(host->redraw);
    CFRunLoopWakeUp(host->loop);
  }
  return true;
}

static uint8_t *map_slot(const char *directory, unsigned int gen, char slot, size_t bytes) {
  char filename[PATH_MAX];
  if (snprintf(filename, sizeof(filename), "%s/frame-%u-%c.argb", directory, gen, slot) >= (int)sizeof(filename))
    return NULL;
  const int fd = open(filename, O_RDWR | O_CREAT | O_EXCL, 0600);
  if (fd < 0)
    return NULL;
  void *mapping = ftruncate(fd, (off_t)bytes) == 0
               ? mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
  close(fd);
  if (mapping == MAP_FAILED) {
    unlink(filename);
    return NULL;
  }
  return mapping;
}

static void release_pixels(uint8_t *pixels, char slot, size_t bytes) {
  if (slot)
    munmap(pixels, bytes);
  else
    free(pixels);
}

static bool resize(struct host *host, unsigned int next, size_t w, size_t h, double ratio) {
  if (next <= generation || !w || !h || w > 16384 || h > 16384 || w * h > 64 * 1024 * 1024 || !(ratio >= 1.0 && ratio <= 8.0))
    return true;
  const size_t bytes = w * h * 4;
  char next_slot = 0;
  uint8_t *next_frame = NULL;
  uint8_t *next_snapshot = NULL;
  if (host->mapped_frames && host->frame_credit) {
    next_frame = map_slot(host->directory, next, 'a', bytes);
    next_snapshot = map_slot(host->directory, next, 'b', bytes);
    if (next_frame && next_snapshot) {
      next_slot = 'a';
    } else {
      if (next_frame) munmap(next_frame, bytes);
      if (next_snapshot) munmap(next_snapshot, bytes);
      next_frame = next_snapshot = NULL;
    }
  }
  if (!next_slot) {
    next_frame = malloc(bytes);
    next_snapshot = malloc(bytes);
  }
  if (!next_frame || !next_snapshot) {
    free(next_frame);
    free(next_snapshot);
    return false;
  }

  pthread_mutex_lock(&guard);
  const bool same_viewport = w == width && h == height && ratio == pixel_ratio;
  const size_t previous_bytes = width * height * 4;
  release_pixels(frame, frame_slot, previous_bytes);
  frame = next_frame;
  frame_slot = next_slot;
  width = w;
  height = h;
  pixel_ratio = ratio;
  generation = next;
  ready = false;
  pthread_mutex_unlock(&guard);
  release_pixels(snapshot, snapshot_slot, previous_bytes);
  snapshot = next_snapshot;
  snapshot_slot = next_slot ? 'b' : 0;

  const FlutterWindowMetricsEvent metrics = {
    .struct_size = sizeof(FlutterWindowMetricsEvent),
    .width = w, .height = h, .pixel_ratio = ratio,
  };
  if (FlutterEngineSendWindowMetricsEvent(host->engine, &metrics) != kSuccess)
    return false;
  return !same_viewport || FlutterEngineScheduleFrame(host->engine) == kSuccess;
}

static bool click(FlutterEngine engine, double x, double y) {
  const FlutterPointerPhase phases[] = {kAdd, kDown, kUp, kRemove};
  FlutterPointerEvent events[sizeof(phases) / sizeof(phases[0])];
  const size_t timestamp = FlutterEngineGetCurrentTime() / 1000;
  for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); ++i) {
    events[i] = (FlutterPointerEvent){
      .struct_size = sizeof(FlutterPointerEvent),
      .phase = phases[i],
      .timestamp = timestamp + i,
      .x = x, .y = y,
      .device_kind = kFlutterPointerDeviceKindMouse,
      .buttons = phases[i] == kDown ? kFlutterPointerButtonMousePrimary : 0,
    };
  }
  return FlutterEngineSendPointerEvent(engine, events, sizeof(events) / sizeof(events[0])) == kSuccess;
}

static bool publish(const char *directory, unsigned int *seen, bool rgba_frames) {
  pthread_mutex_lock(&guard);
  const unsigned int serial = frames;
  const bool changed = visible && ready && serial != *seen;
  const size_t bytes = width * height * 4;
  if (changed) {
    uint8_t *swap = snapshot;
    snapshot = frame;
    frame = swap;
    const char swap_slot = snapshot_slot;
    snapshot_slot = frame_slot;
    frame_slot = swap_slot;
    ready = false;
  }
  pthread_mutex_unlock(&guard);
  if (!changed) return true;
  uint8_t *pixels = snapshot;

  /* The software present callback supplies RGBA8888. Emacs expects
     native-endian ARGB32, which is BGRA in memory on the arm64 target. */
  if (!rgba_frames) {
    for (size_t i = 0; i < bytes; i += 4) {
      const uint8_t red = pixels[i];
      pixels[i] = pixels[i + 2];
      pixels[i + 2] = red;
    }
  }
  if (snapshot_slot) {
    *seen = serial;
    printf("FRAME %u %u %zu %zu %c\n", serial, generation, width, height, snapshot_slot);
    fflush(stdout);
    return true;
  }

  char staging[PATH_MAX], destination[PATH_MAX];
  if (snprintf(staging, sizeof(staging), "%s/frame.tmp", directory) >= (int)sizeof(staging) ||
      snprintf(destination, sizeof(destination), "%s/frame-%u.argb", directory, generation) >= (int)sizeof(destination))
    return false;
  FILE *file = fopen(staging, "wb");
  if (!file) return false;
  const bool wrote = fwrite(pixels, 1, bytes, file) == bytes;
  if (fclose(file) != 0 || !wrote || rename(staging, destination) != 0) return false;
  *seen = serial;
  printf("FRAME %u %u %zu %zu\n", serial, generation, width, height);
  fflush(stdout);
  return true;
}

static void stop(struct host *host, bool success) {
  host->success = success;
  CFRunLoopStop(host->loop);
}

static void render_ready(void *data) {
  struct host *host = data;
  if (host->awaiting) return;
  const unsigned int previous = host->seen;
  if (!publish(host->directory, &host->seen, host->rgba_frames)) {
    stop(host, false);
  } else if (host->frame_credit && host->seen != previous) {
    host->awaiting = host->seen;
  }
}

static bool send_message(FlutterEngine engine, const char *channel, const char *body) {
  const FlutterPlatformMessage message = {
    .struct_size = sizeof(FlutterPlatformMessage),
    .channel = channel,
    .message = (const uint8_t *)body,
    .message_size = strlen(body),
  };
  return FlutterEngineSendPlatformMessage(engine, &message) == kSuccess;
}

static void receive_message(const FlutterPlatformMessage *message, void *data) {
  struct host *host = data;
  const bool text_input = strcmp(message->channel, text_channel) == 0;
  const char *prefix = text_input ? "TEXTINPUT " :
                       strcmp(message->channel, rpc_channel) == 0 ? "RPC " : NULL;
  if (prefix && message->message_size &&
      message->message_size < sizeof(host->line) - strlen(prefix) &&
      !memchr(message->message, '\n', message->message_size) &&
      !memchr(message->message, '\0', message->message_size)) {
    flockfile(stdout);
    fputs(prefix, stdout);
    fwrite(message->message, 1, message->message_size, stdout);
    fputc('\n', stdout);
    fflush(stdout);
    funlockfile(stdout);
  }
  if (message->response_handle) {
    const char *response = text_input ? "[null]" : NULL;
    FlutterEngineSendPlatformMessageResponse(host->engine, message->response_handle,
                                             (const uint8_t *)response,
                                             response ? strlen(response) : 0);
  }
}

static bool set_visible(FlutterEngine engine, bool show) {
  pthread_mutex_lock(&guard);
  bool changed = visible != show;
  visible = show;
  ready = false;
  pthread_mutex_unlock(&guard);
  if (!changed) return true;
  return send_message(engine, "flutter/lifecycle",
                      show ? "AppLifecycleState.resumed" : "AppLifecycleState.hidden");
}

static bool pointer(struct host *host, const char *action, int button, int x, int y) {
  FlutterPointerPhase phase;
  const bool down = strcmp(action, "down") == 0;
  const bool move = strcmp(action, "move") == 0;
  if (down) {
    if (button != kFlutterPointerButtonMousePrimary &&
        button != kFlutterPointerButtonMouseSecondary && button != kFlutterPointerButtonMouseMiddle)
      return true;
    if (host->pointer_down && !pointer(host, "cancel", host->pointer_button, host->pointer_x, host->pointer_y))
      return false;
    phase = kDown;
    host->pointer_button = button;
  } else if (!host->pointer_down || button != host->pointer_button) {
    return true;
  } else if (move) {
    phase = kMove;
  } else {
    phase = strcmp(action, "up") == 0 ? kUp : kCancel;
  }
  const size_t now = FlutterEngineGetCurrentTime() / 1000;
  FlutterPointerEvent event = {
    .struct_size = sizeof(FlutterPointerEvent), .timestamp = now,
    .x = x, .y = y, .device_kind = kFlutterPointerDeviceKindMouse,
  };
  FlutterPointerEvent events[2];
  size_t count = 0;
  if (down) {
    event.phase = kAdd;
    events[count++] = event;
  }
  event.phase = phase;
  event.timestamp += count;
  event.buttons = down || move ? host->pointer_button : 0;
  events[count++] = event;
  if (!down && !move) {
    event.phase = kRemove;
    event.timestamp += 1;
    events[count++] = event;
  }
  host->pointer_down = down || move;
  host->pointer_x = x;
  host->pointer_y = y;
  return FlutterEngineSendPointerEvent(host->engine, events, count) == kSuccess;
}

static bool scroll(FlutterEngine engine, int x, int y, double dx, double dy) {
  const size_t timestamp = FlutterEngineGetCurrentTime() / 1000;
  FlutterPointerEvent events[] = {
    {.struct_size = sizeof(FlutterPointerEvent), .phase = kAdd, .timestamp = timestamp,
     .device_kind = kFlutterPointerDeviceKindMouse, .device = 1, .x = x, .y = y},
    {.struct_size = sizeof(FlutterPointerEvent), .phase = kHover, .timestamp = timestamp + 1,
     .device_kind = kFlutterPointerDeviceKindMouse, .device = 1, .x = x, .y = y,
     .signal_kind = kFlutterPointerSignalKindScroll, .scroll_delta_x = dx, .scroll_delta_y = dy},
    {.struct_size = sizeof(FlutterPointerEvent), .phase = kRemove, .timestamp = timestamp + 2,
     .device_kind = kFlutterPointerDeviceKindMouse, .device = 1, .x = x, .y = y},
  };
  return FlutterEngineSendPointerEvent(engine, events, sizeof(events) / sizeof(events[0])) == kSuccess;
}

static bool key_event(FlutterEngine engine, FlutterKeyEventType type, uint64_t physical,
                      uint64_t logical, const char *character, double timestamp) {
  const FlutterKeyEvent event = {
    .struct_size = sizeof(FlutterKeyEvent), .timestamp = timestamp, .type = type,
    .physical = physical, .logical = logical,
    .device_type = kFlutterKeyEventDeviceTypeKeyboard, .synthesized = true,
    .character = character,
  };
  return FlutterEngineSendKeyEvent(engine, &event, NULL, NULL) == kSuccess;
}

static bool key(FlutterEngine engine, uint64_t physical, uint64_t logical,
                const char *character, unsigned modifiers) {
  double time = FlutterEngineGetCurrentTime() / 1000.0;
  const uint64_t keys[][2] = {
    {0x700e0, 0x00200000100}, {0x700e1, 0x00200000102},
    {0x700e2, 0x00200000104}, {0x700e3, 0x00200000106},
  };
  const size_t size = sizeof(keys) / sizeof(keys[0]);
  // Emacs supplies whole keystrokes, so release each synthesized modifier.
  for (size_t i = 0; i < size; ++i)
    if ((modifiers & (1u << i)) &&
        !key_event(engine, kFlutterKeyEventTypeDown, keys[i][0], keys[i][1], NULL, time++))
      return false;
  if (!key_event(engine, kFlutterKeyEventTypeDown, physical, logical,
                 *character ? character : NULL, time++) ||
      !key_event(engine, kFlutterKeyEventTypeUp, physical, logical, NULL, time++))
    return false;
  for (size_t i = size; i-- > 0;)
    if ((modifiers & (1u << i)) &&
        !key_event(engine, kFlutterKeyEventTypeUp, keys[i][0], keys[i][1], NULL, time++))
      return false;
  return true;
}

static bool command(struct host *host) {
  host->line[host->used] = 0;
  host->used = 0;
  int x, y, show, button, offset = 0;
  unsigned int next, modifiers;
  size_t w, h;
  double a, b;
  unsigned long long physical, logical;
  char phase[9];
  if (strncmp(host->line, "RPC ", 4) == 0)
    return send_message(host->engine, rpc_channel, host->line + 4);
  if (strncmp(host->line, "TEXTINPUT ", 10) == 0)
    return send_message(host->engine, text_channel, host->line + 10);
  if (strcmp(host->line, "PIXEL-FORMAT RGBA8") == 0 && !generation) {
    host->rgba_frames = true;
    return true;
  }
  if (sscanf(host->line, "FRAME-CREDIT %d", &show) == 1) {
    if (!show && host->mapped_frames) return true;
    host->frame_credit = show != 0;
    if (!host->frame_credit) {
      host->awaiting = 0;
      CFRunLoopSourceSignal(host->redraw);
    }
    return true;
  }
  if (strcmp(host->line, "FRAME-MMAP 1") == 0 && !generation) {
    host->mapped_frames = host->frame_credit;
    return true;
  }
  if (sscanf(host->line, "FRAME-ACK %u", &next) == 1) {
    if (next == host->awaiting) {
      host->awaiting = 0;
      CFRunLoopSourceSignal(host->redraw);
    }
    return true;
  }
  if (sscanf(host->line, "VISIBLE %d", &show) == 1) {
    if (!show && host->pointer_down &&
        !pointer(host, "cancel", host->pointer_button, host->pointer_x, host->pointer_y))
      return false;
    if (visible != (show != 0)) host->awaiting = 0;
    return set_visible(host->engine, show != 0);
  }
  if (sscanf(host->line, "SIZE %u %zu %zu %lf", &next, &w, &h, &a) == 4) {
    if (next > generation && host->pointer_down &&
        !pointer(host, "cancel", host->pointer_button, host->pointer_x, host->pointer_y))
      return false;
    if (next > generation) host->awaiting = 0;
    return resize(host, next, w, h, a);
  }
  if (sscanf(host->line, "FOCUS %d", &show) == 1) {
    if (!show && host->pointer_down &&
        !pointer(host, "cancel", host->pointer_button, host->pointer_x, host->pointer_y))
      return false;
    const FlutterViewFocusEvent focus = {
      .struct_size = sizeof(FlutterViewFocusEvent), .view_id = 0,
      .state = show ? kFocused : kUnfocused, .direction = kUndefined,
    };
    return FlutterEngineSendViewFocusEvent(host->engine, &focus) == kSuccess;
  }
  if (!visible) return true;
  if (sscanf(host->line, "POINTER %8s %d %d %d", phase, &button, &x, &y) == 4)
    return pointer(host, phase, button, x, y);
  if (sscanf(host->line, "CLICK %d %d", &x, &y) == 2 &&
      x >= 0 && (size_t)x < width && y >= 0 && (size_t)y < height)
    return click(host->engine, x, y);
  if (sscanf(host->line, "SCROLL %d %d %lf %lf", &x, &y, &a, &b) == 4)
    return scroll(host->engine, x, y, a, b);
  if (sscanf(host->line, "KEY-MOD %u %llu %llu%n", &modifiers, &physical, &logical, &offset) == 3)
    return key(host->engine, physical, logical, "", modifiers);
  if (sscanf(host->line, "KEY %llu %llu%n", &physical, &logical, &offset) == 2)
    return key(host->engine, physical, logical, host->line + offset + (host->line[offset] == ' '), 0);
  return true;
}

static void input_ready(CFFileDescriptorRef input, CFOptionFlags flags, void *data) {
  (void)flags;
  struct host *host = data;
  char buffer[256];
  const ssize_t count = read(STDIN_FILENO, buffer, sizeof(buffer));
  if (count == 0 || (count < 0 && errno != EINTR && errno != EAGAIN)) {
    stop(host, count == 0);
    return;
  }
  for (ssize_t i = 0; i < count; ++i) {
    if (buffer[i] == '\n') {
      if (!host->discard_line && !command(host)) {
        stop(host, false);
        return;
      }
      host->used = 0;
      host->discard_line = false;
    } else if (!host->discard_line && host->used < sizeof(host->line) - 1 && buffer[i] != 0) {
      host->line[host->used++] = buffer[i];
    } else {
      host->discard_line = true;
    }
  }
  CFFileDescriptorEnableCallBacks(input, kCFFileDescriptorReadCallBack);
}

int main(int argc, char **argv) {
  if (argc != 4) return 2;
  const char *engine_args[] = {
    "emacs-flutter-host", "--disable-impeller", "--disable-vm-service"
  };
  const FlutterRendererConfig config = {
    .type = kSoftware,
    .software = {
      .struct_size = sizeof(FlutterSoftwareRendererConfig),
      .surface_present_callback = present,
    },
  };
  const FlutterProjectArgs project = {
    .struct_size = sizeof(FlutterProjectArgs),
    .assets_path = argv[1],
    .icu_data_path = argv[2],
    .platform_message_callback = receive_message,
    .command_line_argc = sizeof(engine_args) / sizeof(engine_args[0]),
    .command_line_argv = engine_args,
    .shutdown_dart_vm_when_done = true,
  };
  const int initial_flags = fcntl(STDIN_FILENO, F_GETFL);
  if (initial_flags < 0 || fcntl(STDIN_FILENO, F_SETFL, initial_flags | O_NONBLOCK) < 0)
    return 1;

  struct host host = {.loop = CFRunLoopGetCurrent(), .directory = argv[3], .success = true};
  CFRunLoopSourceContext render_context = {.info = &host, .perform = render_ready};
  host.redraw = CFRunLoopSourceCreate(NULL, 0, &render_context);
  CFFileDescriptorContext input_context = {.info = &host};
  CFFileDescriptorRef input = CFFileDescriptorCreate(NULL, STDIN_FILENO, false, input_ready, &input_context);
  CFRunLoopSourceRef input_source = input ? CFFileDescriptorCreateRunLoopSource(NULL, input, 0) : NULL;
  if (!host.redraw || !input_source) return 1;

  FlutterEngineResult result = FlutterEngineInitialize(FLUTTER_ENGINE_VERSION, &config, &project, &host, &host.engine);
  if (result == kSuccess) {
    result = FlutterEngineRunInitialized(host.engine);
    if (result != kSuccess) FlutterEngineShutdown(host.engine);
  }
  if (result != kSuccess) {
    fprintf(stderr, "FlutterEngineRun returned %d\n", result);
  } else {
    CFRunLoopAddSource(host.loop, host.redraw, kCFRunLoopDefaultMode);
    CFRunLoopAddSource(host.loop, input_source, kCFRunLoopDefaultMode);
    CFFileDescriptorEnableCallBacks(input, kCFFileDescriptorReadCallBack);
    puts("CAPABILITIES RGBA8 POINTER TEXTINPUT KEY-MOD FRAME-MMAP");
    puts("READY 1");
    fflush(stdout);
    CFRunLoopRun();
    result = FlutterEngineShutdown(host.engine);
  }

  CFFileDescriptorInvalidate(input);
  CFRunLoopSourceInvalidate(host.redraw);
  CFRelease(input_source);
  CFRelease(input);
  CFRelease(host.redraw);
  release_pixels(frame, frame_slot, width * height * 4);
  release_pixels(snapshot, snapshot_slot, width * height * 4);
  return result == kSuccess && host.success ? 0 : 1;
}
