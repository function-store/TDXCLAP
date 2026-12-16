// The window a plugin's interface sits in. Ours is an ordinary Windows one; the plugin puts a child inside it
// (CLAP's "embedded" way). Made, used and closed on the main thread.
#pragma once

#include <windows.h>

#include <clap/clap.h>

#include <memory>
#include <string>

class PluginWindow
{
public:
    // owner: the program's window, which ours stays above; may be null. at: where it was last time, or null
    static std::unique_ptr<PluginWindow> open (const clap_plugin_t* plugin, HWND owner, const POINT* at, std::string& error);
    ~PluginWindow(); // the interface goes first, then the window

    bool requestResize (uint32_t width, uint32_t height); // from the plugin
    void toFront();

    bool wantsToClose() const { return closing; }
    HWND handle() const { return window; }
    POINT place() const;

private:
    PluginWindow (const clap_plugin_t* p, const clap_plugin_gui_t* g) : plugin (p), gui (g) {}
    bool start (HWND owner, const POINT* at, std::string& error);
    void setInnerSize (uint32_t width, uint32_t height);
    void limitDrag (WPARAM edge, RECT& frame) const;
    LRESULT handle (UINT message, WPARAM w, LPARAM l);
    static LRESULT CALLBACK procedure (HWND, UINT, WPARAM, LPARAM);

    const clap_plugin_t* plugin;
    const clap_plugin_gui_t* gui;
    HWND window = nullptr;
    bool created = false, attached = false, resizing = false, closing = false;
};
