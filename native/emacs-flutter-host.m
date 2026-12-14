#include "FlutterEmbedder.h"
#import <Metal/Metal.h>
#include <CoreFoundation/CoreFoundation.h>
#include <pthread.h>
#include <stdatomic.h>
#include <errno.h>
#ifdef EMACS_FLUTTER_AOT
#include <dlfcn.h>
#endif
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static FlutterEngineProcTable engine_api = {.struct_size = sizeof(FlutterEngineProcTable)};

#ifdef EMACS_FLUTTER_AOT
// The pinned macOS framework exposes its C embedder table to its Objective-C
// shell. Keep that owner alive until the C engine and AOT data are released.
@interface NSObject (EmacsFlutterMacOSBootstrap)
- (instancetype)initWithName:(NSString *)name project:(id)project
       allowHeadlessExecution:(BOOL)allowHeadless;
- (const FlutterEngineProcTable *)embedderAPI;
@end

static id release_bootstrap;

static bool load_aot_engine(const char *assets, FlutterEngineAOTData *aot) {
  void *release_framework = dlopen("@rpath/FlutterMacOS.framework/Versions/A/FlutterMacOS",
                                  RTLD_NOW | RTLD_LOCAL);
  if (!release_framework) {
    fprintf(stderr, "Open FlutterMacOS: %s\n", dlerror());
    return false;
  }
  release_bootstrap = [[NSClassFromString(@"FlutterEngine") alloc]
      initWithName:@"Emacs Flutter" project:nil allowHeadlessExecution:YES];
  if (![release_bootstrap respondsToSelector:@selector(embedderAPI)]) return false;
  const FlutterEngineProcTable *api = [release_bootstrap embedderAPI];
  if (!api || api->struct_size != sizeof(engine_api) || !api->RunsAOTCompiledDartCode())
    return false;
  engine_api = *api;

  char path[PATH_MAX];
  if (snprintf(path, sizeof(path), "%s/app_elf_snapshot.so", assets) >= (int)sizeof(path))
    return false;
  const FlutterEngineAOTDataSource source = {
    .type = kFlutterEngineAOTDataSourceTypeElfPath,
    .elf_path = path,
  };
  return engine_api.CreateAOTData(&source, aot) == kSuccess;
}
#endif

static pthread_mutex_t guard = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *frame, *snapshot;
static size_t width, height;
static char frame_slot, snapshot_slot;
static double pixel_ratio;
static unsigned int generation, frames;
static bool ready, visible, snapshot_valid;
static id<MTLDevice> metal_device;
static id<MTLCommandQueue> metal_queue;
static id<MTLTexture> metal_texture;
static id<MTLTexture> metal_pending_texture;
static id<MTLBuffer> metal_slots[2];
static const char rpc_channel[] = "emacs-flutter/host.v1";
static const char text_channel[] = "flutter/textinput";

struct host {
  FlutterEngine engine;
  CFRunLoopRef loop;
  CFRunLoopSourceRef redraw;
  const char *directory;
  unsigned int seen;
  atomic_uint awaiting;
  atomic_intptr_t vsync_baton;
  uint64_t next_frame_ns;
  char line[262144];
  size_t used;
  bool frame_credit;
  bool mapped_frames;
  bool metal;
  bool metal_blit_failed;
  bool metal_blit_reported;
  bool metal_dirty;
  bool rgba_frames;
  bool pointer_down;
  int pointer_button;
  int pointer_x;
  int pointer_y;
  bool discard_line;
  bool success;
};

static void finish_frame(struct host *host, bool updated) {
  pthread_mutex_unlock(&guard);
  if (updated) {
    CFRunLoopSourceSignal(host->redraw);
    CFRunLoopWakeUp(host->loop);
  }
}

// Called under guard. The published buffer is immutable until the next swap.
static bool mark_frame(struct host *host) {
  ready = !(snapshot_valid && (host->metal || host->rgba_frames) &&
            memcmp(frame, snapshot, width * height * 4) == 0);
  if (ready) ++frames;
  return ready;
}

static bool present(void *data, const void *pixels, size_t stride, size_t rows) {
  struct host *host = data;
  pthread_mutex_lock(&guard);
  bool updated = visible && frame && rows == height && stride == width * 4;
  if (updated) {
    memcpy(frame, pixels, stride * rows);
    updated = mark_frame(host);
  }
  finish_frame(host, updated);
  return true;
}

static void release_drawable(void *texture) {
  CFRelease(texture);
}

static FlutterMetalTexture metal_drawable(void *data, const FlutterFrameInfo *info) {
  (void)data;
  @autoreleasepool {
    const size_t w = info->size.width, h = info->size.height;
    if (!metal_texture || metal_texture.width != w || metal_texture.height != h) {
      MTLTextureDescriptor *desc =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                         width:w height:h mipmapped:NO];
      desc.storageMode = MTLStorageModeShared;
      desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
      metal_texture = [metal_device newTextureWithDescriptor:desc];
    }
    id<MTLTexture> texture = metal_texture;
    return (FlutterMetalTexture){
      .struct_size = sizeof(FlutterMetalTexture),
      .texture_id = 1,
      .texture = (__bridge const void *)texture,
      .user_data = texture ? (void *)CFBridgingRetain(texture) : NULL,
      .destruction_callback = texture ? release_drawable : NULL,
    };
  }
}

static id<MTLBuffer> metal_slot(struct host *host, char slot, size_t bytes) {
  const int index = slot == 'a' ? 0 : 1;
  if (metal_slots[index]) return metal_slots[index];
  char filename[PATH_MAX];
  if (snprintf(filename, sizeof(filename), "%s/frame-%u-%c.argb",
               host->directory, generation, slot) >= (int)sizeof(filename))
    return nil;
  const int fd = open(filename, O_RDWR);
  if (fd < 0) return nil;
  const size_t page = (size_t)getpagesize();
  const size_t length = (bytes + page - 1) / page * page;
  // This mapping is owned by the Metal buffer. It remains valid even if a
  // viewport resize releases the transport's separate mapping mid-command.
  void *mapping = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);
  if (mapping == MAP_FAILED) return nil;
  id<MTLBuffer> buffer = [metal_device newBufferWithBytesNoCopy:mapping length:length
                              options:MTLResourceStorageModeShared
                          deallocator:^(void *pointer, NSUInteger length) {
                            munmap(pointer, length);
                          }];
  if (!buffer) munmap(mapping, length);
  metal_slots[index] = buffer;
  return buffer;
}

static void transfer_metal_frame(void *data) {
  struct host *host = data;
  @autoreleasepool {
    pthread_mutex_lock(&guard);
    id<MTLTexture> texture = metal_pending_texture;
    const size_t w = width, h = height;
    const unsigned int gen = generation;
    if (!host->metal_dirty || !visible || !frame || ready || host->awaiting ||
        texture.width != w || texture.height != h) {
      pthread_mutex_unlock(&guard);
      return;
    }
    host->metal_dirty = false;
    id<MTLBuffer> buffer = frame_slot && !host->metal_blit_failed
                         ? metal_slot(host, frame_slot, w * h * 4) : nil;
    pthread_mutex_unlock(&guard);

    // Flutter's draw and this copy use the same queue so the copy sees the
    // completed texture. Keep any wait off the Emacs and host platform threads.
    id<MTLCommandBuffer> fence = [metal_queue commandBuffer];
    if (buffer) {
      id<MTLBlitCommandEncoder> blit = [fence blitCommandEncoder];
      [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0
               sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, 1)
                   toBuffer:buffer destinationOffset:0
      destinationBytesPerRow:w * 4 destinationBytesPerImage:w * h * 4];
      [blit endEncoding];
    }
    [fence commit];
    [fence waitUntilCompleted];

    const bool blit_done = buffer && fence.status == MTLCommandBufferStatusCompleted;
    if (buffer && !blit_done) host->metal_blit_failed = true;
    if (blit_done && !host->metal_blit_reported) {
      host->metal_blit_reported = true;
      flockfile(stdout);
      puts("TRANSFER METAL-BLIT");
      fflush(stdout);
      funlockfile(stdout);
    }
    pthread_mutex_lock(&guard);
    bool updated = visible && frame && generation == gen;
    if (updated) {
      if (!blit_done)
        [texture getBytes:frame bytesPerRow:w * 4
               fromRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0];
      updated = mark_frame(host);
    }
    finish_frame(host, updated);
  }
}

static bool metal_present(void *data, const FlutterMetalTexture *drawable) {
  struct host *host = data;
  @autoreleasepool {
    pthread_mutex_lock(&guard);
    if (visible && frame) {
      metal_pending_texture = (__bridge id<MTLTexture>)drawable->texture;
      host->metal_dirty = true;
    } else if (!width) {
      metal_texture = nil;
    }
    pthread_mutex_unlock(&guard);
    transfer_metal_frame(host);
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

// The caller holds guard; every published frame belongs to one viewport.
static void release_viewport_pixels(void) {
  const size_t bytes = width * height * 4;
  release_pixels(frame, frame_slot, bytes);
  release_pixels(snapshot, snapshot_slot, bytes);
  frame = snapshot = NULL;
  frame_slot = snapshot_slot = 0;
  metal_slots[0] = metal_slots[1] = nil;
  metal_pending_texture = nil;
  snapshot_valid = false;
  ready = false;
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
  const bool needs_frame = generation && (!frame || (w == width && h == height && ratio == pixel_ratio));
  release_viewport_pixels();
  frame = next_frame;
  frame_slot = next_slot;
  snapshot = next_snapshot;
  snapshot_slot = next_slot ? 'b' : 0;
  width = w;
  height = h;
  pixel_ratio = ratio;
  generation = next;
  host->metal_dirty = false;
  pthread_mutex_unlock(&guard);

  const FlutterWindowMetricsEvent metrics = {
    .struct_size = sizeof(FlutterWindowMetricsEvent),
    .width = w, .height = h, .pixel_ratio = ratio,
  };
  if (engine_api.SendWindowMetricsEvent(host->engine, &metrics) != kSuccess)
    return false;
  return !needs_frame || engine_api.ScheduleFrame(host->engine) == kSuccess;
}

static bool click(FlutterEngine engine, double x, double y) {
  const FlutterPointerPhase phases[] = {kAdd, kDown, kUp, kRemove};
  FlutterPointerEvent events[sizeof(phases) / sizeof(phases[0])];
  const size_t timestamp = engine_api.GetCurrentTime() / 1000;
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
  return engine_api.SendPointerEvent(engine, events, sizeof(events) / sizeof(events[0])) == kSuccess;
}

static bool publish(struct host *host) {
  const char *directory = host->directory;
  const bool needs_swizzle = !host->rgba_frames && !host->metal;
  pthread_mutex_lock(&guard);
  const unsigned int serial = frames;
  const bool changed = visible && ready && serial != host->seen;
  const size_t bytes = width * height * 4;
  if (changed) {
    uint8_t *swap = snapshot;
    snapshot = frame;
    frame = swap;
    const char swap_slot = snapshot_slot;
    snapshot_slot = frame_slot;
    frame_slot = swap_slot;
    ready = false;
    snapshot_valid = true;
    if (host->frame_credit) host->awaiting = serial;
  }
  pthread_mutex_unlock(&guard);
  if (!changed) return true;
  uint8_t *pixels = snapshot;

  /* The software present callback supplies RGBA8888. Emacs expects
     native-endian ARGB32, which is BGRA in memory on the arm64 target. */
  if (needs_swizzle) {
    for (size_t i = 0; i < bytes; i += 4) {
      const uint8_t red = pixels[i];
      pixels[i] = pixels[i + 2];
      pixels[i + 2] = red;
    }
  }
  if (snapshot_slot) {
    host->seen = serial;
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
  host->seen = serial;
  printf("FRAME %u %u %zu %zu\n", serial, generation, width, height);
  fflush(stdout);
  return true;
}

static void stop(struct host *host, bool success) {
  host->success = success;
  CFRunLoopStop(host->loop);
}

static void request_vsync(void *data, intptr_t baton) {
  struct host *host = data;
  // Flutter's waiter coalesces frame requests behind one outstanding baton.
  atomic_store(&host->vsync_baton, baton);
  CFRunLoopSourceSignal(host->redraw);
  CFRunLoopWakeUp(host->loop);
}

static void deliver_vsync(struct host *host, bool stopping) {
  const intptr_t baton = atomic_exchange(&host->vsync_baton, 0);
  if (!baton) return;
  // The offscreen renderer has no display link. Begin the first frame of a
  // burst immediately and cap sustained rendering at 60 frames per second.
  const uint64_t interval_ns = UINT64_C(1000000000) / 60;
  uint64_t start = engine_api.GetCurrentTime();
  if (!stopping && start < host->next_frame_ns) start = host->next_frame_ns;
  host->next_frame_ns = start + interval_ns;
  if (engine_api.OnVsync(host->engine, baton, start, host->next_frame_ns) != kSuccess)
    stop(host, false);
}

static void render_ready(void *data) {
  struct host *host = data;
  deliver_vsync(host, false);
  if (host->awaiting) return;
  if (!publish(host)) stop(host, false);
  if (host->metal && !host->awaiting) {
    pthread_mutex_lock(&guard);
    const bool resume = host->metal_dirty && visible;
    pthread_mutex_unlock(&guard);
    if (resume)
      engine_api.PostRenderThreadTask(host->engine, transfer_metal_frame, host);
  }
}

static bool send_message(FlutterEngine engine, const char *channel, const char *body) {
  const FlutterPlatformMessage message = {
    .struct_size = sizeof(FlutterPlatformMessage),
    .channel = channel,
    .message = (const uint8_t *)body,
    .message_size = strlen(body),
  };
  return engine_api.SendPlatformMessage(engine, &message) == kSuccess;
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
    engine_api.SendPlatformMessageResponse(host->engine, message->response_handle,
                                             (const uint8_t *)response,
                                             response ? strlen(response) : 0);
  }
}

static bool set_visible(struct host *host, bool show) {
  pthread_mutex_lock(&guard);
  bool changed = visible != show;
  visible = show;
  if (changed) {
    ready = false;
    host->metal_dirty = false;
    snapshot_valid = false;
  }
  pthread_mutex_unlock(&guard);
  if (!changed) return true;
  return send_message(host->engine, "flutter/lifecycle",
                      show ? "AppLifecycleState.resumed" : "AppLifecycleState.hidden");
}

static void release_metal_target(void *data) {
  (void)data;
  @autoreleasepool {
    pthread_mutex_lock(&guard);
    if (!width) metal_texture = nil;
    pthread_mutex_unlock(&guard);
  }
}

static bool suspend_viewport(struct host *host) {
  pthread_mutex_lock(&guard);
  const bool allocated = width != 0;
  release_viewport_pixels();
  width = height = 0;
  pthread_mutex_unlock(&guard);
  if (!allocated) return true;

  // The consumer has stopped presenting this generation. Any in-flight
  // Metal copy owns a separate mapping until the GPU finishes using it.
  const char *suffixes[] = {"", "-a", "-b"};
  char path[PATH_MAX];
  for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); ++i) {
    if (snprintf(path, sizeof(path), "%s/frame-%u%s.argb", host->directory,
                 generation, suffixes[i]) < (int)sizeof(path))
      unlink(path);
  }
  if (host->metal)
    engine_api.PostRenderThreadTask(host->engine, release_metal_target, host);
  return true;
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
  const size_t now = engine_api.GetCurrentTime() / 1000;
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
  return engine_api.SendPointerEvent(host->engine, events, count) == kSuccess;
}

static bool scroll(FlutterEngine engine, int x, int y, double dx, double dy) {
  const size_t timestamp = engine_api.GetCurrentTime() / 1000;
  FlutterPointerEvent events[] = {
    {.struct_size = sizeof(FlutterPointerEvent), .phase = kAdd, .timestamp = timestamp,
     .device_kind = kFlutterPointerDeviceKindMouse, .device = 1, .x = x, .y = y},
    {.struct_size = sizeof(FlutterPointerEvent), .phase = kHover, .timestamp = timestamp + 1,
     .device_kind = kFlutterPointerDeviceKindMouse, .device = 1, .x = x, .y = y,
     .signal_kind = kFlutterPointerSignalKindScroll, .scroll_delta_x = dx, .scroll_delta_y = dy},
    {.struct_size = sizeof(FlutterPointerEvent), .phase = kRemove, .timestamp = timestamp + 2,
     .device_kind = kFlutterPointerDeviceKindMouse, .device = 1, .x = x, .y = y},
  };
  return engine_api.SendPointerEvent(engine, events, sizeof(events) / sizeof(events[0])) == kSuccess;
}

static bool key_event(FlutterEngine engine, FlutterKeyEventType type, uint64_t physical,
                      uint64_t logical, const char *character, double timestamp) {
  const FlutterKeyEvent event = {
    .struct_size = sizeof(FlutterKeyEvent), .timestamp = timestamp, .type = type,
    .physical = physical, .logical = logical,
    .device_type = kFlutterKeyEventDeviceTypeKeyboard, .synthesized = true,
    .character = character,
  };
  return engine_api.SendKeyEvent(engine, &event, NULL, NULL) == kSuccess;
}

static bool key(FlutterEngine engine, uint64_t physical, uint64_t logical,
                const char *character, unsigned modifiers) {
  double time = engine_api.GetCurrentTime() / 1000.0;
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
  if (strcmp(host->line, "PIXEL-FORMAT RGBA8") == 0 && !generation && !host->metal) {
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
    return set_visible(host, show != 0) &&
           (strcmp(host->line, "VISIBLE 0 RELEASE") != 0 || suspend_viewport(host));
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
    return engine_api.SendViewFocusEvent(host->engine, &focus) == kSuccess;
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
  FlutterEngineAOTData aot = NULL;
#ifdef EMACS_FLUTTER_AOT
  if (!load_aot_engine(argv[1], &aot)) {
    fputs("Could not initialize the pinned Flutter release engine\n", stderr);
    return 1;
  }
#else
  if (FlutterEngineGetProcAddresses(&engine_api) != kSuccess) return 1;
#endif
  const FlutterRendererConfig software = {
    .type = kSoftware,
    .software = {
      .struct_size = sizeof(FlutterSoftwareRendererConfig),
      .surface_present_callback = present,
    },
  };
  if (!getenv("EMACS_FLUTTER_SOFTWARE")) {
    metal_device = MTLCreateSystemDefaultDevice();
    metal_queue = [metal_device newCommandQueue];
  }
  const char *engine_args[] = {
    "emacs-flutter-host", metal_queue ? "--enable-impeller" : "--disable-impeller",
    "--disable-vm-service"
  };
  const FlutterRendererConfig metal = {
    .type = kMetal,
    .metal = {
      .struct_size = sizeof(FlutterMetalRendererConfig),
      .device = (__bridge const void *)metal_device,
      .present_command_queue = (__bridge const void *)metal_queue,
      .get_next_drawable_callback = metal_drawable,
      .present_drawable_callback = metal_present,
    },
  };
  const FlutterProjectArgs project = {
    .struct_size = sizeof(FlutterProjectArgs),
    .assets_path = argv[1],
    .aot_data = aot,
    .icu_data_path = argv[2],
    .platform_message_callback = receive_message,
    .command_line_argc = sizeof(engine_args) / sizeof(engine_args[0]),
    .command_line_argv = engine_args,
    .shutdown_dart_vm_when_done = true,
    .vsync_callback = metal_queue ? request_vsync : NULL,
  };
  const int initial_flags = fcntl(STDIN_FILENO, F_GETFL);
  if (initial_flags < 0 || fcntl(STDIN_FILENO, F_SETFL, initial_flags | O_NONBLOCK) < 0)
    return 1;

  struct host host = {.loop = CFRunLoopGetCurrent(), .directory = argv[3], .success = true,
                      .metal = metal_queue != nil};
  CFRunLoopSourceContext render_context = {.info = &host, .perform = render_ready};
  host.redraw = CFRunLoopSourceCreate(NULL, 0, &render_context);
  CFFileDescriptorContext input_context = {.info = &host};
  CFFileDescriptorRef input = CFFileDescriptorCreate(NULL, STDIN_FILENO, false, input_ready, &input_context);
  CFRunLoopSourceRef input_source = input ? CFFileDescriptorCreateRunLoopSource(NULL, input, 0) : NULL;
  if (!host.redraw || !input_source) return 1;

  FlutterEngineResult result = engine_api.Initialize(FLUTTER_ENGINE_VERSION,
                               host.metal ? &metal : &software, &project, &host, &host.engine);
  if (result == kSuccess) {
    result = engine_api.RunInitialized(host.engine);
    if (result != kSuccess) engine_api.Shutdown(host.engine);
  }
  if (result != kSuccess) {
    fprintf(stderr, "FlutterEngineRun returned %d\n", result);
  } else {
    CFRunLoopAddSource(host.loop, host.redraw, kCFRunLoopDefaultMode);
    CFRunLoopAddSource(host.loop, input_source, kCFRunLoopDefaultMode);
    CFFileDescriptorEnableCallBacks(input, kCFFileDescriptorReadCallBack);
    puts(host.metal ? "CAPABILITIES METAL POINTER TEXTINPUT KEY-MOD FRAME-MMAP FRAME-RELEASE"
                    : "CAPABILITIES RGBA8 POINTER TEXTINPUT KEY-MOD FRAME-MMAP FRAME-RELEASE");
    puts("READY 1");
    fflush(stdout);
    CFRunLoopRun();
    deliver_vsync(&host, true);
    result = engine_api.Shutdown(host.engine);
  }

  CFFileDescriptorInvalidate(input);
  CFRunLoopSourceInvalidate(host.redraw);
  CFRelease(input_source);
  CFRelease(input);
  CFRelease(host.redraw);
  release_pixels(frame, frame_slot, width * height * 4);
  release_pixels(snapshot, snapshot_slot, width * height * 4);
  metal_texture = nil;
  metal_pending_texture = nil;
  metal_slots[0] = metal_slots[1] = nil;
  metal_queue = nil;
  metal_device = nil;
#ifdef EMACS_FLUTTER_AOT
  engine_api.CollectAOTData(aot);
  release_bootstrap = nil;
#endif
  return result == kSuccess && host.success ? 0 : 1;
}
