#include "app_hud.hpp"

#include "highlight_overlay.hpp"
#include "win/overlay_hud.hpp"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

#ifndef WDA_EXCLUDEFROMCAPTURE
#  define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace media::assistant::app_hud {
namespace {

constexpr wchar_t kMouseClass[] = L"PmAppUseMouseHud";
constexpr UINT kTickMsg = WM_APP + 0x71;
constexpr UINT_PTR kTickTimer = 1;
constexpr int kMouseSize = 28;
constexpr DWORD kReadyTimeoutMs = 2000;
constexpr int kMaxDrain = 32;

enum class Life { Stopped, Starting, Running, Stopping };

std::mutex g_life;
std::condition_variable g_cv;
Life g_state = Life::Stopped;
int g_sessions = 0;

std::mutex g_mu;
bool g_enabled = false;
std::string g_default_label = "controlled by Tanit";
std::string g_label = "controlled by Tanit";
std::string g_status;
RECT g_target{};
bool g_has_target = false;
POINT g_pointer{};
bool g_has_pointer = false;
bool g_started_ok = false;

HWND g_thread_hwnd = nullptr;
std::thread g_thread;
HANDLE g_ready = nullptr;
HANDLE g_stop = nullptr;
media::win::HighlightOverlay g_border;
HWND g_mouse = nullptr;
media::win::OverlayJob* g_pill = nullptr;
POINT g_last_mouse{};
bool g_mouse_placed = false;
RECT g_last_target{};
bool g_target_shown = false;

void exclude_from_capture(HWND hwnd) {
    if (hwnd)
        ::SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
}

LRESULT CALLBACK mouse_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = ::BeginPaint(hwnd, &ps);
        RECT rc{};
        ::GetClientRect(hwnd, &rc);
        HBRUSH clear = ::CreateSolidBrush(RGB(1, 2, 3));
        ::FillRect(hdc, &rc, clear);
        ::DeleteObject(clear);
        HPEN pen = ::CreatePen(PS_SOLID, 2, RGB(0x33, 0xC8, 0xFF));
        HGDIOBJ old_pen = ::SelectObject(hdc, pen);
        HGDIOBJ old_br = ::SelectObject(hdc, ::GetStockObject(NULL_BRUSH));
        ::Ellipse(hdc, 3, 3, rc.right - 3, rc.bottom - 3);
        ::MoveToEx(hdc, rc.right / 2, 1, nullptr);
        ::LineTo(hdc, rc.right / 2, rc.bottom - 1);
        ::MoveToEx(hdc, 1, rc.bottom / 2, nullptr);
        ::LineTo(hdc, rc.right - 1, rc.bottom / 2);
        ::SelectObject(hdc, old_br);
        ::SelectObject(hdc, old_pen);
        ::DeleteObject(pen);
        ::EndPaint(hwnd, &ps);
        return 0;
    }
    default:
        break;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

void ensure_mouse_class() {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = mouse_proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = kMouseClass;
    wc.hCursor = ::LoadCursor(nullptr, IDC_ARROW);
    ::RegisterClassExW(&wc);
    registered = true;
}

void hide_mouse() {
    if (g_mouse)
        ::ShowWindow(g_mouse, SW_HIDE);
    g_mouse_placed = false;
}

void place_mouse(POINT pt) {
    if (!g_mouse) return;
    if (g_mouse_placed && g_last_mouse.x == pt.x && g_last_mouse.y == pt.y)
        return;
    ::SetWindowPos(g_mouse, HWND_TOPMOST,
                   pt.x - kMouseSize / 2, pt.y - kMouseSize / 2,
                   kMouseSize, kMouseSize,
                   SWP_NOACTIVATE | SWP_SHOWWINDOW);
    g_last_mouse = pt;
    g_mouse_placed = true;
}

void apply_target() {
    if (!g_border.valid()) return;
    RECT target{};
    bool has_target = false;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        has_target = g_has_target;
        target = g_target;
    }
    if (!has_target) {
        if (g_target_shown)
            g_border.hide();
        g_target_shown = false;
        return;
    }
    if (g_target_shown &&
        g_last_target.left == target.left && g_last_target.top == target.top &&
        g_last_target.right == target.right && g_last_target.bottom == target.bottom)
        return;
    g_border.move_to(target);
    g_last_target = target;
    g_target_shown = true;
}

void apply_status() {
    std::string label;
    std::string status;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        label = g_label;
        status = g_status;
    }
    if (!g_pill) return;
    if (!status.empty())
        g_pill->busy(status);
    else
        g_pill->busy();
    (void)label;
}

void tick() {
    POINT pt{};
    bool has_pointer = false;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        has_pointer = g_has_pointer;
        if (has_pointer) pt = g_pointer;
    }
    if (!has_pointer && !::GetCursorPos(&pt)) {
        hide_mouse();
    } else {
        place_mouse(pt);
    }
    apply_target();
    apply_status();
}

LRESULT CALLBACK thread_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == kTickTimer) {
        tick();
        return 0;
    }
    if (msg == kTickMsg) {
        tick();
        return 0;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

void destroy_painters() {
    if (g_mouse) {
        ::DestroyWindow(g_mouse);
        g_mouse = nullptr;
    }
    g_border.destroy();
    delete g_pill;
    g_pill = nullptr;
    g_mouse_placed = false;
    g_target_shown = false;
}

void thread_main(HANDLE ready, HANDLE stop) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = thread_proc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = L"PmAppUseHudThread";
    ::RegisterClassExW(&wc);

    HWND hwnd = ::CreateWindowExW(0, L"PmAppUseHudThread", L"", 0,
                                  0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                  ::GetModuleHandleW(nullptr), nullptr);
    g_thread_hwnd = hwnd;

    bool ok = hwnd != nullptr;
    if (ok) {
        media::win::HighlightOverlay::Options border;
        border.color = RGB(0x33, 0xC8, 0xFF);
        border.alpha = 200;
        border.thickness = 3;
        ok = g_border.create(border);
        if (ok)
            exclude_from_capture(g_border.hwnd());
    }
    if (ok) {
        ensure_mouse_class();
        g_mouse = ::CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            kMouseClass, L"", WS_POPUP,
            0, 0, kMouseSize, kMouseSize, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        if (g_mouse) {
            ::SetLayeredWindowAttributes(g_mouse, RGB(1, 2, 3), 230, LWA_COLORKEY | LWA_ALPHA);
            exclude_from_capture(g_mouse);
        } else {
            ok = false;
        }
    }
    if (ok) {
        std::string label;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            label = g_label;
        }
        g_pill = new media::win::OverlayJob(label);
        g_pill->busy();
        tick();
        ::SetTimer(hwnd, kTickTimer, 33, nullptr);
    }

    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_started_ok = ok;
    }
    if (ready)
        ::SetEvent(ready);

    if (!ok) {
        destroy_painters();
        if (hwnd)
            ::DestroyWindow(hwnd);
        g_thread_hwnd = nullptr;
        return;
    }

    for (;;) {
        const DWORD wait = ::MsgWaitForMultipleObjectsEx(
            1, &stop, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (wait == WAIT_OBJECT_0)
            break;
        MSG msg{};
        int drained = 0;
        while (drained < kMaxDrain && ::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT)
                goto done;
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
            ++drained;
        }
        tick();
    }

done:
    if (hwnd) {
        ::KillTimer(hwnd, kTickTimer);
        ::DestroyWindow(hwnd);
    }
    destroy_painters();
    g_thread_hwnd = nullptr;
}

void post_tick() {
    HWND hwnd = g_thread_hwnd;
    if (hwnd)
        ::PostMessageW(hwnd, kTickMsg, 0, 0);
}

void close_handles() {
    if (g_ready) {
        ::CloseHandle(g_ready);
        g_ready = nullptr;
    }
    if (g_stop) {
        ::CloseHandle(g_stop);
        g_stop = nullptr;
    }
}

void reset_session_state_locked() {
    g_enabled = false;
    g_label = g_default_label;
    g_status.clear();
    g_has_target = false;
    g_has_pointer = false;
    g_started_ok = false;
}

bool start_worker_locked(std::unique_lock<std::mutex>& life) {
    g_ready = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_stop = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_ready || !g_stop) {
        close_handles();
        return false;
    }
    g_state = Life::Starting;
    HANDLE ready = g_ready;
    HANDLE stop = g_stop;
    try {
        g_thread = std::thread(thread_main, ready, stop);
    } catch (...) {
        close_handles();
        g_state = Life::Stopped;
        return false;
    }
    life.unlock();
    const DWORD waited = ::WaitForSingleObject(ready, kReadyTimeoutMs);
    life.lock();
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        ok = g_started_ok;
    }
    if (waited != WAIT_OBJECT_0 || !ok) {
        if (g_stop)
            ::SetEvent(g_stop);
        life.unlock();
        if (g_thread.joinable())
            g_thread.join();
        life.lock();
        close_handles();
        g_state = Life::Stopped;
        g_cv.notify_all();
        return false;
    }
    g_state = Life::Running;
    return true;
}

void stop_worker_locked(std::unique_lock<std::mutex>& life) {
    g_state = Life::Stopping;
    if (g_stop)
        ::SetEvent(g_stop);
    life.unlock();
    if (g_thread.joinable())
        g_thread.join();
    life.lock();
    close_handles();
    {
        std::lock_guard<std::mutex> lock(g_mu);
        reset_session_state_locked();
    }
    g_state = Life::Stopped;
    g_cv.notify_all();
}

} // namespace

void configure(bool enabled, std::string label_utf8) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_enabled = enabled;
    if (!label_utf8.empty())
        g_label = std::move(label_utf8);
    else if (enabled)
        g_label = g_default_label;
}

bool enabled() noexcept {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_enabled;
}

void begin() {
    if (!enabled()) return;
    std::unique_lock<std::mutex> life(g_life);
    g_cv.wait(life, [] { return g_state != Life::Starting && g_state != Life::Stopping; });
    if (g_state == Life::Running) {
        ++g_sessions;
        return;
    }
    if (!start_worker_locked(life))
        return;
    g_sessions = 1;
}

void end() {
    std::unique_lock<std::mutex> life(g_life);
    g_cv.wait(life, [] { return g_state != Life::Starting; });
    if (g_sessions <= 0 || g_state != Life::Running)
        return;
    --g_sessions;
    if (g_sessions > 0)
        return;
    stop_worker_locked(life);
}

void set_status(std::string detail_utf8) {
    if (!enabled()) return;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_status = std::move(detail_utf8);
    }
    post_tick();
}

void set_target(const RECT& screen_rect) {
    if (!enabled()) return;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_target = screen_rect;
        g_has_target = screen_rect.right > screen_rect.left && screen_rect.bottom > screen_rect.top;
    }
    post_tick();
}

void clear_target() {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_has_target = false;
    }
    post_tick();
}

void note_pointer(int x, int y) {
    if (!enabled()) return;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_pointer = POINT{x, y};
        g_has_pointer = true;
    }
    post_tick();
}

Session::Session(bool want, std::string label_utf8) {
    if (!want) return;
    configure(true, std::move(label_utf8));
    begin();
    active_ = enabled();
}

Session::~Session() {
    if (active_)
        end();
}

} // namespace media::assistant::app_hud
