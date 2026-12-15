#define _POSIX_C_SOURCE 200809L

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define TEST_SCREEN_WIDTH 1280
#define TEST_SCREEN_HEIGHT 800

static int x_error_code;

static int record_x_error(Display *display, XErrorEvent *event) {
  char description[256];
  XGetErrorText(display, event->error_code, description, sizeof(description));
  fprintf(stderr, "x11_icccm_test: X error: %s (request=%u, resource=0x%lx)\n",
          description, event->request_code, event->resourceid);
  x_error_code = event->error_code;
  return 0;
}

static void set_wm_state(Display *display, Window window, long state, Atom wm_state) {
  long values[2] = {state, None};
  XChangeProperty(display, window, wm_state, wm_state, 32, PropModeReplace,
                  (unsigned char *)values, 2);
}

static int run_window_manager(void) {
  Display *display = XOpenDisplay(NULL);
  if (display == NULL) {
    fprintf(stderr, "x11_icccm_test: WM could not connect to the private X display\n");
    return 1;
  }

  const Window root = DefaultRootWindow(display);
  const Atom wm_state = XInternAtom(display, "WM_STATE", False);
  const Atom wm_change_state = XInternAtom(display, "WM_CHANGE_STATE", False);
  const Atom ready_atom = XInternAtom(display, "_WYRM_X11_TEST_WM_READY", False);

  x_error_code = 0;
  XSetErrorHandler(record_x_error);
  XSelectInput(display, root, SubstructureRedirectMask | SubstructureNotifyMask);
  XSync(display, False);
  if (x_error_code != 0) {
    fprintf(stderr, "x11_icccm_test: could not own root SubstructureRedirectMask; another WM is active\n");
    XCloseDisplay(display);
    return 1;
  }

  const unsigned long ready = 1;
  XChangeProperty(display, root, ready_atom, XA_CARDINAL, 32, PropModeReplace,
                  (const unsigned char *)&ready, 1);
  XFlush(display);

  for (;;) {
    XEvent event;
    XNextEvent(display, &event);
    switch (event.type) {
      case MapRequest:
        set_wm_state(display, event.xmaprequest.window, NormalState, wm_state);
        XMapWindow(display, event.xmaprequest.window);
        XFlush(display);
        break;
      case ConfigureRequest: {
        XConfigureRequestEvent *request = &event.xconfigurerequest;
        XWindowChanges changes = {
            .x = request->x,
            .y = request->y,
            .width = request->width,
            .height = request->height,
            .border_width = request->border_width,
            .sibling = request->above,
            .stack_mode = request->detail,
        };
        XConfigureWindow(display, request->window, request->value_mask, &changes);
        break;
      }
      case ClientMessage:
        if (event.xclient.message_type == wm_change_state && event.xclient.format == 32 &&
            event.xclient.data.l[0] == IconicState) {
          XWindowAttributes attributes;
          const Window window = event.xclient.window;
          if (XGetWindowAttributes(display, window, &attributes) &&
              attributes.map_state != IsUnmapped) {
            set_wm_state(display, window, IconicState, wm_state);
            XUnmapWindow(display, window);
            XFlush(display);
          }
        }
        break;
      default:
        break;
    }
  }

  /* XNextEvent is intentionally the WM's lifetime; the process is stopped by its owner. */
  XCloseDisplay(display);
  return 0;
}

static int fail(const char *message) {
  fprintf(stderr, "x11_icccm_test: %s\n", message);
  return 1;
}

static int require_env(const char *name, const char *expected) {
  const char *value = getenv(name);
  if (value == NULL || strcmp(value, expected) != 0) {
    fprintf(stderr, "x11_icccm_test: expected %s=%s, got %s\n", name, expected,
            value == NULL ? "<unset>" : value);
    return 0;
  }
  return 1;
}

static int require_unset(const char *name) {
  if (getenv(name) != NULL) {
    fprintf(stderr, "x11_icccm_test: inherited forbidden environment variable %s\n", name);
    return 0;
  }
  return 1;
}

static int has_wm_state(Display *display, Window window, Atom wm_state, long expected) {
  Atom actual_type = None;
  int actual_format = 0;
  unsigned long count = 0;
  unsigned long remaining = 0;
  unsigned char *data = NULL;
  const int status = XGetWindowProperty(display, window, wm_state, 0, 2, False, wm_state,
                                        &actual_type, &actual_format, &count, &remaining, &data);
  const int matches = status == Success && actual_type == wm_state && actual_format == 32 &&
                      count >= 1 && data != NULL && ((long *)data)[0] == expected;
  if (data != NULL) XFree(data);
  return matches;
}

static int wait_for_window(Display *display, Window window, int expected_map_state,
                           Atom wm_state, long expected_wm_state) {
  const struct timespec pause = {.tv_sec = 0, .tv_nsec = 10000000};
  for (int attempt = 0; attempt < 300; ++attempt) {
    XWindowAttributes attributes;
    XSync(display, False);
    if (XGetWindowAttributes(display, window, &attributes) &&
        attributes.map_state == expected_map_state &&
        has_wm_state(display, window, wm_state, expected_wm_state)) {
      return 1;
    }
    nanosleep(&pause, NULL);
  }
  return 0;
}

static int verify_isolated_environment(const char *icd, const char *private_home,
                                       const char *private_root) {
  static const char *const forbidden[] = {
      "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "WAYLAND_SERVER_DISPLAY",
      "XDG_RUNTIME_DIR", "XDG_SESSION_TYPE", "XDG_SESSION_DESKTOP", "XDG_CURRENT_DESKTOP",
      "DBUS_SESSION_BUS_ADDRESS", "DBUS_STARTER_ADDRESS", "VK_ICD_FILENAMES",
      "VK_ADD_DRIVER_FILES", "VK_LAYER_PATH", "LD_PRELOAD",
  };
  if (!require_env("WYRM_TEST_GLFW_X11", "1") || !require_env("VK_DRIVER_FILES", icd) ||
      !require_env("HOME", private_home)) {
    return 0;
  }

  char expected[4096];
  const char *xdg_names[] = {"XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME"};
  const char *xdg_suffixes[] = {"/.config", "/.cache", "/.local/share", "/.local/state"};
  for (size_t index = 0; index < sizeof(xdg_names) / sizeof(xdg_names[0]); ++index) {
    const int length = snprintf(expected, sizeof(expected), "%s%s", private_home, xdg_suffixes[index]);
    if (length < 0 || (size_t)length >= sizeof(expected) || !require_env(xdg_names[index], expected)) {
      return 0;
    }
  }
  if (!require_env("TMPDIR", private_root)) return 0;
  for (size_t index = 0; index < sizeof(forbidden) / sizeof(forbidden[0]); ++index) {
    if (!require_unset(forbidden[index])) return 0;
  }

  const char *display_name = getenv("DISPLAY");
  const char *authority = getenv("XAUTHORITY");
  struct stat authority_stat;
  const size_t private_root_length = strlen(private_root);
  if (display_name == NULL || display_name[0] != ':' || authority == NULL ||
      strlen(authority) <= private_root_length ||
      strncmp(authority, private_root, private_root_length) != 0 ||
      authority[private_root_length] != '/' || stat(authority, &authority_stat) != 0 ||
      !S_ISREG(authority_stat.st_mode)) {
    fail("xvfb-run did not supply private DISPLAY and Xauthority beneath TMPDIR");
  }
  return 1;
}
static int test_wm_is_ready(Display *display, Window root, Atom ready_atom) {
  XWindowAttributes attributes;
  if (!XGetWindowAttributes(display, root, &attributes) ||
      attributes.width != TEST_SCREEN_WIDTH || attributes.height != TEST_SCREEN_HEIGHT ||
      (attributes.all_event_masks & SubstructureRedirectMask) == 0) {
    return 0;
  }
  Atom type = None;
  int format = 0;
  unsigned long count = 0;
  unsigned long remaining = 0;
  unsigned char *data = NULL;
  const int status = XGetWindowProperty(display, root, ready_atom, 0, 1, False, XA_CARDINAL,
                                        &type, &format, &count, &remaining, &data);
  const int ready = status == Success && type == XA_CARDINAL && format == 32 && count == 1 &&
                    data != NULL && *(unsigned long *)data == 1;
  if (data != NULL) XFree(data);
  return ready;
}


static int run_probe(int argc, char **argv) {
  if (argc != 4) return fail("usage: --probe /path/to/lvp_icd.json /private/home /private/tmp");
  if (!verify_isolated_environment(argv[1], argv[2], argv[3])) return 1;

  Display *display = XOpenDisplay(NULL);
  if (display == NULL) return fail("probe could not connect to Xvfb");
  const Window root = DefaultRootWindow(display);
  const Atom ready_atom = XInternAtom(display, "_WYRM_X11_TEST_WM_READY", False);
  const Atom wm_state = XInternAtom(display, "WM_STATE", False);
  const struct timespec startup_pause = {.tv_sec = 0, .tv_nsec = 10000000};
  int wm_ready = 0;
  for (int attempt = 0; attempt < 300; ++attempt) {
    XSync(display, False);
    if (test_wm_is_ready(display, root, ready_atom)) {
      wm_ready = 1;
      break;
    }
    nanosleep(&startup_pause, NULL);
  }
  if (!wm_ready) {
    XCloseDisplay(display);
    return fail("private Xvfb screen or ICCCM test WM readiness marker is missing");
  }

  const Window window = XCreateSimpleWindow(display, root, 16, 24, 320, 200, 0,
                                             BlackPixel(display, DefaultScreen(display)),
                                             WhitePixel(display, DefaultScreen(display)));
  XMapWindow(display, window);
  XFlush(display);
  if (!wait_for_window(display, window, IsViewable, wm_state, NormalState)) {
    XDestroyWindow(display, window);
    XCloseDisplay(display);
    return fail("WM did not map the probe client with WM_STATE=NormalState");
  }

  if (!XIconifyWindow(display, window, DefaultScreen(display))) {
    XDestroyWindow(display, window);
    XCloseDisplay(display);
    return fail("XIconifyWindow did not find a WM to handle WM_CHANGE_STATE");
  }
  XFlush(display);
  if (!wait_for_window(display, window, IsUnmapped, wm_state, IconicState)) {
    XDestroyWindow(display, window);
    XCloseDisplay(display);
    return fail("WM_CHANGE_STATE did not produce an actual unmap and WM_STATE=IconicState");
  }

  XMapWindow(display, window);
  XFlush(display);
  if (!wait_for_window(display, window, IsViewable, wm_state, NormalState)) {
    XDestroyWindow(display, window);
    XCloseDisplay(display);
    return fail("XMapWindow did not restore the client to mapped NormalState");
  }

  XDestroyWindow(display, window);
  XSync(display, False);
  XCloseDisplay(display);
  printf("x11_icccm_test: isolated Xvfb %dx%d; WM_CHANGE_STATE caused a real unmap/IconicState and XMapWindow restored NormalState\n",
         TEST_SCREEN_WIDTH, TEST_SCREEN_HEIGHT);
  return 0;
}

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "--wm") == 0) return run_window_manager();
  if (argc >= 2 && strcmp(argv[1], "--probe") == 0) return run_probe(argc - 1, argv + 1);
  return fail("expected --wm or --probe");
}
