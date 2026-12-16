#include "PluginWindow.h"

namespace
{
    constexpr auto kClass = L"ClapCHOPPluginWindow";

    // The DLL this code is in, and not the program that loaded it
    HINSTANCE thisModule()
    {
        HMODULE m = nullptr;
        GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR> (&thisModule), &m);
        return m;
    }

    int windowsOpen = 0; // the window class is there while any is: it must not outlive this DLL
}

std::unique_ptr<PluginWindow> PluginWindow::open (const clap_plugin_t* plugin, HWND owner, const POINT* at, std::string& error)
{
    const auto* gui = static_cast<const clap_plugin_gui_t*> (plugin->get_extension (plugin, CLAP_EXT_GUI));

    if (gui == nullptr || ! gui->is_api_supported (plugin, CLAP_WINDOW_API_WIN32, false))
    {
        error = "The plugin has no window to show";
        return {};
    }

    std::unique_ptr<PluginWindow> w (new PluginWindow (plugin, gui));
    return w->start (owner, at, error) ? std::move (w) : nullptr;
}

bool PluginWindow::start (HWND owner, const POINT* at, std::string& error)
{
    error = "The plugin's window would not open";

    if (windowsOpen++ == 0)
    {
        WNDCLASSEXW c { sizeof (c) };
        c.style = CS_DBLCLKS;
        c.lpfnWndProc = procedure;
        c.hInstance = thisModule();
        c.hCursor = LoadCursorW (nullptr, IDC_ARROW);
        c.lpszClassName = kClass;
        RegisterClassExW (&c);
    }

    wchar_t title[CLAP_NAME_SIZE] {};
    MultiByteToWideChar (CP_UTF8, 0, plugin->desc->name, -1, title, CLAP_NAME_SIZE - 1);

    window = CreateWindowExW (0, kClass, title, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
                              at != nullptr ? at->x : CW_USEDEFAULT, at != nullptr ? at->y : CW_USEDEFAULT, 800, 600,
                              owner, nullptr, thisModule(), this);

    if (window == nullptr || ! gui->create (plugin, CLAP_WINDOW_API_WIN32, false))
        return false;

    created = true;
    gui->set_scale (plugin, GetDpiForWindow (window) / 96.0);

    if (gui->can_resize (plugin))
        SetWindowLongPtrW (window, GWL_STYLE, GetWindowLongPtrW (window, GWL_STYLE) | WS_THICKFRAME);

    uint32_t width = 0, height = 0;

    if (gui->get_size (plugin, &width, &height))
        setInnerSize (width, height);

    clap_window_t parent {};
    parent.api = CLAP_WINDOW_API_WIN32;
    parent.win32 = window;

    if (! gui->set_parent (plugin, &parent))
        return false;

    attached = true;

    // The child may have taken another size from its monitor
    if (gui->get_size (plugin, &width, &height))
        setInnerSize (width, height);

    ShowWindow (window, SW_SHOW);
    gui->show (plugin);
    error.clear();
    return true;
}

PluginWindow::~PluginWindow()
{
    attached = false;

    if (created)
    {
        gui->hide (plugin);
        gui->destroy (plugin);
    }

    if (window != nullptr)
        DestroyWindow (window);

    if (--windowsOpen == 0)
        UnregisterClassW (kClass, thisModule());
}

POINT PluginWindow::place() const
{
    RECT r {};
    GetWindowRect (window, &r);
    return { r.left, r.top };
}

void PluginWindow::toFront()
{
    if (IsIconic (window))
        ShowWindow (window, SW_RESTORE);

    SetForegroundWindow (window);
}

void PluginWindow::setInnerSize (uint32_t width, uint32_t height)
{
    RECT r { 0, 0, (LONG) width, (LONG) height };
    AdjustWindowRectExForDpi (&r, (DWORD) GetWindowLongPtrW (window, GWL_STYLE), FALSE, 0, GetDpiForWindow (window));

    resizing = true; // ours: not to be given back to the plugin
    SetWindowPos (window, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    resizing = false;
}

bool PluginWindow::requestResize (uint32_t width, uint32_t height)
{
    if (window == nullptr || GetCurrentThreadId() != GetWindowThreadProcessId (window, nullptr))
        return false;

    setInnerSize (width, height);
    return true;
}

// While a border is dragged: what the plugin would make of that size
void PluginWindow::limitDrag (WPARAM edge, RECT& frame) const
{
    RECT border {};
    AdjustWindowRectExForDpi (&border, (DWORD) GetWindowLongPtrW (window, GWL_STYLE), FALSE, 0, GetDpiForWindow (window));
    const LONG extraW = border.right - border.left, extraH = border.bottom - border.top;

    auto width = (uint32_t) (frame.right - frame.left - extraW), height = (uint32_t) (frame.bottom - frame.top - extraH);
    clap_gui_resize_hints_t hints {};

    // Plugins tend to take the width from the height, so a side border has to speak through the height
    if ((edge == WMSZ_LEFT || edge == WMSZ_RIGHT) && gui->get_size != nullptr)
    {
        uint32_t w = 0, h = 0;

        if (gui->get_resize_hints (plugin, &hints) && hints.preserve_aspect_ratio && hints.aspect_ratio_width > 0)
            height = (uint32_t) ((uint64_t) width * hints.aspect_ratio_height / hints.aspect_ratio_width);
        else if (gui->get_size (plugin, &w, &h) && w > 0)
        {
            uint32_t tryW = width + 64, tryH = h; // does the width stay as it is asked for?
            if (gui->adjust_size (plugin, &tryW, &tryH) && tryW != width + 64)
                height = (uint32_t) ((uint64_t) width * h / w);
        }
    }

    if (! gui->adjust_size (plugin, &width, &height))
        return;

    const LONG w = (LONG) width + extraW, h = (LONG) height + extraH;

    if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT) frame.left = frame.right - w;
    else                                                                      frame.right = frame.left + w;

    if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT)    frame.top = frame.bottom - h;
    else                                                                      frame.bottom = frame.top + h;
}

LRESULT PluginWindow::handle (UINT message, WPARAM w, LPARAM l)
{
    switch (message)
    {
        case WM_CLOSE:
            closing = true; // the host closes it at its next turn: the plugin may be in the middle of something
            ShowWindow (window, SW_HIDE);
            return 0;

        case WM_SIZING:
            if (attached && gui->can_resize (plugin))
                limitDrag (w, *reinterpret_cast<RECT*> (l));
            return TRUE;

        case WM_SIZE:
            if (attached && ! resizing && w != SIZE_MINIMIZED)
                gui->set_size (plugin, LOWORD (l), HIWORD (l));
            return 0;

        case WM_DPICHANGED: // on to another monitor
        {
            const auto& r = *reinterpret_cast<const RECT*> (l);
            resizing = true;
            SetWindowPos (window, nullptr, r.left, r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            resizing = false;

            if (attached)
                gui->set_scale (plugin, LOWORD (w) / 96.0); // the plugin asks for its new size

            return 0;
        }

        case WM_SETFOCUS:
            if (const auto child = GetWindow (window, GW_CHILD))
                SetFocus (child);
            return 0;

        case WM_ERASEBKGND:
            return 1; // the plugin fills it
    }

    return DefWindowProcW (window, message, w, l);
}

LRESULT CALLBACK PluginWindow::procedure (HWND h, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCCREATE)
    {
        auto* self = static_cast<PluginWindow*> (reinterpret_cast<CREATESTRUCTW*> (l)->lpCreateParams);
        self->window = h;
        SetWindowLongPtrW (h, GWLP_USERDATA, reinterpret_cast<LONG_PTR> (self));
    }

    if (message == WM_NCDESTROY)
        SetWindowLongPtrW (h, GWLP_USERDATA, 0);

    auto* self = reinterpret_cast<PluginWindow*> (GetWindowLongPtrW (h, GWLP_USERDATA));
    return self != nullptr ? self->handle (message, w, l) : DefWindowProcW (h, message, w, l);
}
