// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Backend.hpp"
#include <Zahlen/Input/Input.hpp>
#include <Core/EngineLog.hpp>
#include <Window/Window.hpp>
#include <Window/Log.hpp>
#include <algorithm>
#include <cstdint>
#include <expected>
#include <string_view>

#ifdef __linux__
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <span>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <termios.h>
#include <unistd.h>

#endif

namespace ZHLN::TTYBackend {

#ifdef __linux__
namespace {
struct libevdev;
struct libseat;

struct TakenDevice {
    uint32_t  maj;
    uint32_t  min;
    int       fd;
    libevdev* dev;
    int       device_id;
};

struct TTYState {
    int            tty_fd      = -1;
    int            old_kb_mode = 0;
    struct termios old_termios {};
    uint32_t       width            = 0;
    uint32_t       height           = 0;
    float          mouseX           = 0.0f;
    float          mouseY           = 0.0f;
    bool           mouseInitialized = false;
    bool           mouseCaptured    = false;
    bool           ctrlDown         = false;
    bool           altDown          = false;
    bool           running          = true;

    int                      epoll_fd = -1;
    std::vector<TakenDevice> taken_devices;

    struct libseat* seat   = nullptr;
    bool            active = false;
};

TTYState* g_CrashState = nullptr;

constexpr unsigned kEvdevReadSync        = 1;
constexpr unsigned kEvdevReadNormal      = 2;
constexpr int      kEvdevReadStatusSync  = 1;
constexpr int      kEvdevGrab            = 3;
constexpr int      kEvdevUngrab          = 4;
constexpr int      kSeatLogInfo          = 2;

struct libseat_seat_listener {
    void (*enable_seat)(libseat* seat, void* userdata);
    void (*disable_seat)(libseat* seat, void* userdata);
};

struct EvdevApi {
    int (*new_from_fd)(int fd, libevdev** dev)                             = nullptr;
    void (*free)(libevdev* dev)                                            = nullptr;
    int (*has_event_type)(const libevdev* dev, unsigned int type)          = nullptr;
    int (*grab)(libevdev* dev, int grab)                                   = nullptr;
    const char* (*get_name)(const libevdev* dev)                           = nullptr;
    int (*next_event)(libevdev* dev, unsigned int flags, input_event* ev)  = nullptr;
};

struct SeatApi {
    void (*set_log_level)(int level)                                              = nullptr;
    libseat* (*open_seat)(const libseat_seat_listener* listener, void* userdata)  = nullptr;
    int (*disable_seat)(libseat* seat)                                            = nullptr;
    int (*close_seat)(libseat* seat)                                              = nullptr;
    int (*get_fd)(libseat* seat)                                                  = nullptr;
    int (*dispatch)(libseat* seat, int timeout)                                   = nullptr;
    int (*open_device)(libseat* seat, const char* path, int* fd)                  = nullptr;
    int (*close_device)(libseat* seat, int device_id)                             = nullptr;
};

struct DynLib {
    void* handle = nullptr;

    ~DynLib() noexcept {
        Close();
    }

    [[nodiscard]] auto IsOpen() const noexcept -> bool {
        return handle != nullptr;
    }

    auto OpenAny(std::span<const char* const> candidates) noexcept -> bool {
        Close();
        for (const char* name: candidates) {
            handle = ::dlopen(name, RTLD_NOW | RTLD_LOCAL);
            if (handle != nullptr) {
                return true;
            }
        }
        return false;
    }

    void Close() noexcept {
        if (handle != nullptr) {
            ::dlclose(handle);
            handle = nullptr;
        }
    }

    template <typename Fn>
    [[nodiscard]] auto Symbol(const char* name) const noexcept -> Fn {
        if (handle == nullptr || name == nullptr || name[0] == '\0') {
            return nullptr;
        }
        ::dlerror();
        return reinterpret_cast<Fn>(::dlsym(handle, name));
    }
};

DynLib   g_evdevLib;
DynLib   g_seatLib;
EvdevApi g_evdev;
SeatApi  g_seat;

template <typename Fn>
[[nodiscard]] auto BindSymbol(const DynLib& lib, const char* name, Fn& out) -> bool {
    out = lib.Symbol<Fn>(name);
    return out != nullptr;
}

// Binds every entry point the backend needs and returns the first one that did
// not resolve, or nullptr when the bundle is complete. One missing symbol makes
// the backend unusable, so the rest of the list is not worth carrying.
[[nodiscard]] auto BindSeatAndEvdev() -> const char* {
    const char* missing = nullptr;
    const auto  bind    = [&missing](const DynLib& lib, const char* name, auto& out) {
        if (missing == nullptr && !BindSymbol(lib, name, out)) {
            missing = name;
        }
    };

    bind(g_seatLib, "libseat_set_log_level", g_seat.set_log_level);
    bind(g_seatLib, "libseat_open_seat", g_seat.open_seat);
    bind(g_seatLib, "libseat_disable_seat", g_seat.disable_seat);
    bind(g_seatLib, "libseat_close_seat", g_seat.close_seat);
    bind(g_seatLib, "libseat_get_fd", g_seat.get_fd);
    bind(g_seatLib, "libseat_dispatch", g_seat.dispatch);
    bind(g_seatLib, "libseat_open_device", g_seat.open_device);
    bind(g_seatLib, "libseat_close_device", g_seat.close_device);
    bind(g_evdevLib, "libevdev_new_from_fd", g_evdev.new_from_fd);
    bind(g_evdevLib, "libevdev_free", g_evdev.free);
    bind(g_evdevLib, "libevdev_has_event_type", g_evdev.has_event_type);
    bind(g_evdevLib, "libevdev_grab", g_evdev.grab);
    bind(g_evdevLib, "libevdev_get_name", g_evdev.get_name);
    bind(g_evdevLib, "libevdev_next_event", g_evdev.next_event);

    return missing;
}

// Loads both libraries and binds them. The handles are their own state, so a
// second call is a no-op that reports the same answer: no latch, nothing to go
// stale, and a window backend that probes support twice pays two syscalls.
[[nodiscard]] auto LoadSeatAndEvdev() -> std::expected<void, std::string_view> {
    static constexpr const char* const kSeatNames[]  = {"libseat.so.1", "libseat.so"};
    static constexpr const char* const kEvdevNames[] = {"libevdev.so.2", "libevdev.so"};

    if (!g_seatLib.IsOpen() && !g_seatLib.OpenAny(kSeatNames)) {
        return std::unexpected(std::string_view {"libseat"});
    }
    if (!g_evdevLib.IsOpen() && !g_evdevLib.OpenAny(kEvdevNames)) {
        g_seatLib.Close();
        return std::unexpected(std::string_view {"libevdev"});
    }

    if (const char* missing = BindSeatAndEvdev(); missing != nullptr) {
        g_seatLib.Close();
        g_evdevLib.Close();
        g_seat  = {};
        g_evdev = {};
        return std::unexpected(std::string_view {missing});
    }

    return {};
}

[[maybe_unused]] consteval auto KeyCodeToEvdev(KeyCode key) noexcept -> uint16_t {
    using enum KeyCode;
    switch (key) {
        case Num0:
            return KEY_0;
        case Num1:
            return KEY_1;
        case Num2:
            return KEY_2;
        case Num3:
            return KEY_3;
        case Num4:
            return KEY_4;
        case Num5:
            return KEY_5;
        case Num6:
            return KEY_6;
        case Num7:
            return KEY_7;
        case Num8:
            return KEY_8;
        case Num9:
            return KEY_9;

        case A:
            return KEY_A;
        case B:
            return KEY_B;
        case C:
            return KEY_C;
        case D:
            return KEY_D;
        case E:
            return KEY_E;
        case F:
            return KEY_F;
        case G:
            return KEY_G;
        case H:
            return KEY_H;
        case I:
            return KEY_I;
        case J:
            return KEY_J;
        case K:
            return KEY_K;
        case L:
            return KEY_L;
        case M:
            return KEY_M;
        case N:
            return KEY_N;
        case O:
            return KEY_O;
        case P:
            return KEY_P;
        case Q:
            return KEY_Q;
        case R:
            return KEY_R;
        case S:
            return KEY_S;
        case T:
            return KEY_T;
        case U:
            return KEY_U;
        case V:
            return KEY_V;
        case W:
            return KEY_W;
        case X:
            return KEY_X;
        case Y:
            return KEY_Y;
        case Z:
            return KEY_Z;

        case F1:
            return KEY_F1;
        case F2:
            return KEY_F2;
        case F3:
            return KEY_F3;
        case F4:
            return KEY_F4;
        case F5:
            return KEY_F5;
        case F6:
            return KEY_F6;
        case F7:
            return KEY_F7;
        case F8:
            return KEY_F8;
        case F9:
            return KEY_F9;
        case F10:
            return KEY_F10;
        case F11:
            return KEY_F11;
        case F12:
            return KEY_F12;

        case LShift:
            return KEY_LEFTSHIFT;
        case RShift:
            return KEY_RIGHTSHIFT;
        case LControl:
            return KEY_LEFTCTRL;
        case RControl:
            return KEY_RIGHTCTRL;
        case LAlt:
            return KEY_LEFTALT;
        case RAlt:
            return KEY_RIGHTALT;

        case Space:
            return KEY_SPACE;
        case Escape:
            return KEY_ESC;
        case Enter:
            return KEY_ENTER;
        case Backspace:
            return KEY_BACKSPACE;
        case Tab:
            return KEY_TAB;
        case Delete:
            return KEY_DELETE;

        case Up:
            return KEY_UP;
        case Down:
            return KEY_DOWN;
        case Left:
            return KEY_LEFT;
        case Right:
            return KEY_RIGHT;

        case Home:
            return KEY_HOME;
        case End:
            return KEY_END;
        case PageUp:
            return KEY_PAGEUP;
        case PageDown:
            return KEY_PAGEDOWN;
        case Insert:
            return KEY_INSERT;
        case CapsLock:
            return KEY_CAPSLOCK;
        case Pause:
            return KEY_PAUSE;
        case PrintScreen:
            return KEY_SYSRQ;
        case Minus:
            return KEY_MINUS;
        case Equal:
            return KEY_EQUAL;
        case LeftBracket:
            return KEY_LEFTBRACE;
        case RightBracket:
            return KEY_RIGHTBRACE;
        case Backslash:
            return KEY_BACKSLASH;
        case Semicolon:
            return KEY_SEMICOLON;
        case Apostrophe:
            return KEY_APOSTROPHE;
        case GraveAccent:
            return KEY_GRAVE;
        case Comma:
            return KEY_COMMA;
        case Period:
            return KEY_DOT;
        case Slash:
            return KEY_SLASH;

        case LButton:
            return BTN_LEFT;
        case RButton:
            return BTN_RIGHT;
        case MButton:
            return BTN_MIDDLE;
        case XButton1:
            return BTN_SIDE;
        case XButton2:
            return BTN_EXTRA;

        default:
            return 0;
    }
}

consteval auto BuildEvdevToKeyCodeTable() noexcept {
    std::array<KeyCode, KEY_MAX + 1> table {};
    table.fill(KeyCode::Unknown);

    ZHLN::Reflect::ForEachEnumerator<KeyCode>([&]<KeyCode Key>() -> auto {
        constexpr uint16_t evdevCode = KeyCodeToEvdev(Key);
        if constexpr (evdevCode > 0 && evdevCode <= KEY_MAX) {
            table[evdevCode] = Key;
        }
    });

    return table;
}

auto MapEvdevKey(uint16_t code) noexcept -> KeyCode {
    static constexpr auto Table = BuildEvdevToKeyCodeTable();
    if (code <= KEY_MAX) [[likely]] {
        return Table[code];
    }
    return KeyCode::Unknown;
}

void handle_enable_seat(struct libseat* , void* data) {
    auto* state   = static_cast<TTYState*>(data);
    state->active = true;
    kWindowLog.Info("Seat session enabled (stage=libseat-enable-seat)");
}

void handle_disable_seat(struct libseat* seat, void* data) {
    auto* state   = static_cast<TTYState*>(data);
    state->active = false;
    kWindowLog.Warn("Seat session disabled (stage=libseat-disable-seat, reason=vt-switch)");
    g_seat.disable_seat(seat);
}

struct libseat_seat_listener seat_listener = {
    .enable_seat  = handle_enable_seat,
    .disable_seat = handle_disable_seat,
};
}

auto IsSupported() -> bool {
    // A capability probe answers yes or no; it does not narrate.
    return access("/dev/tty", R_OK | W_OK) == 0 && LoadSeatAndEvdev().has_value();
}

auto Init(uint32_t width, uint32_t height) -> void* {
    if (const auto loaded = LoadSeatAndEvdev(); !loaded) {
        kWindowLog.Error("Seat backend unavailable (missing={})", loaded.error());
        return nullptr;
    }
    auto* state   = new TTYState();
    state->width  = width;
    state->height = height;

    state->tty_fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (state->tty_fd >= 0) {
        if (ioctl(state->tty_fd, KDGKBMODE, &state->old_kb_mode) >= 0) {
            struct termios t {};
            tcgetattr(state->tty_fd, &t);
            state->old_termios = t;

            t.c_lflag &= ~(ICANON | ECHO);
            t.c_cc[VMIN]  = 0;
            t.c_cc[VTIME] = 0;

            tcsetattr(state->tty_fd, TCSANOW, &t);
            ioctl(state->tty_fd, KDSETMODE, KD_GRAPHICS);
            ioctl(state->tty_fd, KDSKBMODE, K_MEDIUMRAW);
            kWindowLog.Info("Virtual console initialized (mode=graphics)");
        } else {
            close(state->tty_fd);
            state->tty_fd = -1;
        }
    }

    g_seat.set_log_level(kSeatLogInfo);
    state->seat = g_seat.open_seat(&seat_listener, state);
    if (state->seat == nullptr) {
        kWindowLog.Error("Seat session open failed (stage=libseat-open-seat)");
        Shutdown(state);
        return nullptr;
    }

    while (!state->active) {
        if (g_seat.dispatch(state->seat, -1) == -1) {
            kWindowLog.Warn("Seat dispatch failed (stage=startup)");
            Shutdown(state);
            return nullptr;
        }
    }

    state->epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (state->epoll_fd < 0) {
        Shutdown(state);
        return nullptr;
    }

    int seat_fd = g_seat.get_fd(state->seat);
    if (seat_fd >= 0) {
        epoll_event ev {};
        ev.events   = EPOLLIN;
        ev.data.ptr = state->seat;
        epoll_ctl(state->epoll_fd, EPOLL_CTL_ADD, seat_fd, &ev);
    }

    DIR* dir = opendir("/dev/input");
    if (dir != nullptr) {
        struct dirent* ent = nullptr;
        while ((ent = readdir(dir)) != nullptr) {
            if (strncmp(ent->d_name, "event", 5) == 0) {
                std::string path = std::string("/dev/input/") + ent->d_name;

                int fd        = -1;
                int device_id = g_seat.open_device(state->seat, path.c_str(), &fd);

                if (device_id >= 0 && fd >= 0) {
                    libevdev* dev = nullptr;
                    if (g_evdev.new_from_fd(fd, &dev) == 0) {
                        if (g_evdev.has_event_type(dev, EV_KEY) || g_evdev.has_event_type(dev, EV_REL)) {
                            g_evdev.grab(dev, kEvdevGrab);

                            struct stat dev_st {};
                            stat(path.c_str(), &dev_st);

                            state->taken_devices.push_back(
                                {.maj = major(dev_st.st_rdev), .min = minor(dev_st.st_rdev), .fd = fd, .dev = dev, .device_id = device_id}
                            );

                            epoll_event ep_ev {};
                            ep_ev.events   = EPOLLIN;
                            ep_ev.data.ptr = dev;
                            epoll_ctl(state->epoll_fd, EPOLL_CTL_ADD, fd, &ep_ev);

                            kWindowLog.Info("Input device opened (name={}, id={})", g_evdev.get_name(dev), device_id);
                        } else {
                            g_evdev.free(dev);
                            g_seat.close_device(state->seat, device_id);
                        }
                    } else {
                        g_seat.close_device(state->seat, device_id);
                    }
                }
            }
        }
        closedir(dir);
    }

    if (state->taken_devices.empty()) {
        kWindowLog.Warn("No input devices opened (action=shutdown)");
        Shutdown(state);
        return nullptr;
    }

    g_CrashState = state;
    return state;
}

void Shutdown(void* context) {
    auto* state = static_cast<TTYState*>(context);
    if (state != nullptr) {
        if (state->tty_fd >= 0) {
            ioctl(state->tty_fd, KDSETMODE, KD_TEXT);
            ioctl(state->tty_fd, KDSKBMODE, state->old_kb_mode);
            tcsetattr(state->tty_fd, TCSANOW, &state->old_termios);
            tcflush(state->tty_fd, TCIFLUSH);
            close(state->tty_fd);
        }

        for (const auto& td: state->taken_devices) {
            if (td.dev != nullptr) {
                g_evdev.grab(td.dev, kEvdevUngrab);
                g_evdev.free(td.dev);
            }
            if (state->seat != nullptr && td.device_id >= 0) {
                g_seat.close_device(state->seat, td.device_id);
            }
        }

        if (state->seat != nullptr) {
            g_seat.close_seat(state->seat);
        }

        if (state->epoll_fd >= 0) {
            close(state->epoll_fd);
        }

        g_CrashState = nullptr;
        delete state;
    }
}

auto IsRunning(void* context) -> bool {
    auto* state = static_cast<TTYState*>(context);
    return (state != nullptr) ? state->running : false;
}

void EmergencyRestore() {
    if ((g_CrashState != nullptr) && g_CrashState->tty_fd >= 0) {
        ioctl(g_CrashState->tty_fd, KDSETMODE, KD_TEXT);
        ioctl(g_CrashState->tty_fd, KDSKBMODE, g_CrashState->old_kb_mode);
        tcsetattr(g_CrashState->tty_fd, TCSANOW, &g_CrashState->old_termios);
        tcflush(g_CrashState->tty_fd, TCIFLUSH);

        for (const auto& td: g_CrashState->taken_devices) {
            if (td.dev != nullptr) {
                g_evdev.grab(td.dev, kEvdevUngrab);
            }
            if (g_CrashState->seat != nullptr && td.device_id >= 0) {
                g_seat.close_device(g_CrashState->seat, td.device_id);
            }
        }

        if (g_CrashState->seat != nullptr) {
            g_seat.close_seat(g_CrashState->seat);
        }
    }
}

void SetScreenSize(void* context, uint32_t width, uint32_t height) noexcept {
    auto* state = static_cast<TTYState*>(context);
    if (state == nullptr || width == 0 || height == 0) {
        return;
    }
    state->width  = width;
    state->height = height;
    if (state->mouseInitialized && !state->mouseCaptured) {
        state->mouseX = std::clamp(state->mouseX, 0.0f, static_cast<float>(width - 1));
        state->mouseY = std::clamp(state->mouseY, 0.0f, static_cast<float>(height - 1));
    }
}

void SetMouseCaptured(void* context, bool captured) noexcept {
    auto* state = static_cast<TTYState*>(context);
    if (state == nullptr) {
        return;
    }
    state->mouseCaptured = captured;
    if (!captured && state->mouseInitialized && state->width > 0 && state->height > 0) {
        state->mouseX = std::clamp(state->mouseX, 0.0f, static_cast<float>(state->width - 1));
        state->mouseY = std::clamp(state->mouseY, 0.0f, static_cast<float>(state->height - 1));
    }
}

auto IsMouseCaptured(const void* context) noexcept -> bool {
    const auto* state = static_cast<const TTYState*>(context);
    return state != nullptr && state->mouseCaptured;
}

void ProcessEvents(void* context, const WindowInputReceiver& receiver) {
    auto* state = static_cast<TTYState*>(context);
    if ((state == nullptr) || state->epoll_fd < 0) {
        return;
    }

    if (!state->mouseInitialized && state->width > 0 && state->height > 0) {
        state->mouseX           = static_cast<float>(state->width) * 0.5f;
        state->mouseY           = static_cast<float>(state->height) * 0.5f;
        state->mouseInitialized = true;
        if (receiver.onMouseRelative != nullptr) {
            receiver.onMouseRelative(receiver.userdata, state->mouseX, state->mouseY, 0.0f, 0.0f);
        } else if (receiver.onMouseMove != nullptr) {
            receiver.onMouseMove(receiver.userdata, state->mouseX, state->mouseY);
        }
    }

    std::array<epoll_event, 16> events {};
    int                         n = epoll_wait(state->epoll_fd, events.data(), 16, 0);

    float mouseAccumX = 0.0f;
    float mouseAccumY = 0.0f;
    bool  mouseMoved  = false;

    for (int i = 0; i < n; i++) {
        if (events[i].data.ptr == state->seat) {
            g_seat.dispatch(state->seat, 0);
            continue;
        }

        auto*       dev = static_cast<libevdev*>(events[i].data.ptr);
        input_event ev {};
        int         rc = 0;

        while (true) {
            rc = g_evdev.next_event(dev, kEvdevReadNormal, &ev);

            if (rc == -EAGAIN) {
                break;
            }

            if (rc == kEvdevReadStatusSync) {
                while (g_evdev.next_event(dev, kEvdevReadSync, &ev) == kEvdevReadStatusSync) {
                    // Drain the sync backlog so the next read reports real device
                    // state instead of replaying it; nothing to forward downstream.
                }
                break;
            }

            if (rc < 0) {
                break;
            }

            if (ev.type == EV_KEY) {
                if (ev.code == KEY_LEFTCTRL || ev.code == KEY_RIGHTCTRL) {
                    state->ctrlDown = (ev.value != 0);
                }
                if (ev.code == KEY_LEFTALT || ev.code == KEY_RIGHTALT) {
                    state->altDown = (ev.value != 0);
                }

                if (state->ctrlDown && state->altDown && ev.code == KEY_BACKSPACE && ev.value == 1) {
                    kWindowLog.Warn("Escape hatch forced (action=restore-terminal)");
                    EmergencyRestore();
                    _exit(0);
                }

                KeyCode key = MapEvdevKey(ev.code);
                if (key != KeyCode::Unknown && (receiver.onKey != nullptr)) {
                    if (ev.value == 1 || ev.value == 2) {
                        receiver.onKey(receiver.userdata, key, true);
                    } else if (ev.value == 0) {
                        receiver.onKey(receiver.userdata, key, false);
                    }
                }

                if (ev.code == KEY_ESC && ev.value == 1) {
                    state->running = false;
                }
            }

            if (ev.type == EV_REL) {
                if (ev.code == REL_X) {
                    mouseAccumX += static_cast<float>(ev.value);
                    mouseMoved = true;
                } else if (ev.code == REL_Y) {
                    mouseAccumY += static_cast<float>(ev.value);
                    mouseMoved = true;
                }

                if (ev.code == REL_WHEEL && (receiver.onMouseScroll != nullptr)) {
                    receiver.onMouseScroll(receiver.userdata, static_cast<float>(ev.value));
                }
            }
        }
    }

    if (mouseMoved) {
        if (!state->mouseInitialized) {
            state->mouseX           = state->width > 0 ? static_cast<float>(state->width) * 0.5f : 960.0f;
            state->mouseY           = state->height > 0 ? static_cast<float>(state->height) * 0.5f : 540.0f;
            state->mouseInitialized = true;
        }

        state->mouseX += mouseAccumX;
        state->mouseY += mouseAccumY;

        if (!state->mouseCaptured && state->width > 0 && state->height > 0) {
            state->mouseX = std::clamp(state->mouseX, 0.0f, static_cast<float>(state->width - 1));
            state->mouseY = std::clamp(state->mouseY, 0.0f, static_cast<float>(state->height - 1));
        }

        if (receiver.onMouseRelative != nullptr) {
            receiver.onMouseRelative(receiver.userdata, state->mouseX, state->mouseY, mouseAccumX, mouseAccumY);
        } else if (receiver.onMouseMove != nullptr) {
            receiver.onMouseMove(receiver.userdata, state->mouseX, state->mouseY);
        }
    }
}

auto GetRequiredInstanceExtensions() -> std::vector<std::string_view> {
    return {
        "VK_KHR_surface", "VK_KHR_display", "VK_KHR_get_surface_capabilities2",
        "VK_KHR_surface_maintenance1"
    };
}

#else

bool IsSupported() {
    return false;
}
void* Init(uint32_t, uint32_t) {
    return nullptr;
}
void Shutdown(void*) {
}
void EmergencyRestore() {
}
void ProcessEvents(void*, const WindowInputReceiver&) {
}
void SetScreenSize(void*, uint32_t, uint32_t) noexcept {
}
void SetMouseCaptured(void*, bool) noexcept {
}
bool IsMouseCaptured(const void*) noexcept {
    return false;
}
std::vector<std::string_view> GetRequiredInstanceExtensions() {
    return {};
}

bool IsRunning(void*) {
    return false;
}

#endif

}
