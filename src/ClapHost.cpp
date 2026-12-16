#include "ClapHost.h"
#include "PluginWindow.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <utility>

namespace fs = std::filesystem;

namespace
{
    std::string utf8 (const std::wstring& w)
    {
        const int n = WideCharToMultiByte (CP_UTF8, 0, w.data(), (int) w.size(), nullptr, 0, nullptr, nullptr);
        std::string s ((size_t) n, '\0');
        WideCharToMultiByte (CP_UTF8, 0, w.data(), (int) w.size(), s.data(), n, nullptr, nullptr);
        return s;
    }

    std::string orEmpty (const char* s) { return s != nullptr ? s : ""; }

    // CLAP's form of it, `later` seconds on
    clap_event_transport_t placeAt (const ClapHost::Transport& t, double later)
    {
        if (! t.playing)
            later = 0.0;

        const double beats = t.beats + later * t.tempo / 60.0, bar = 4.0 * t.numerator / t.denominator; // in quarter notes
        const double number = std::floor (beats / bar);
        clap_event_transport_t e {};
        e.header = { sizeof (e), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
        e.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_SECONDS_TIMELINE
                | CLAP_TRANSPORT_HAS_TIME_SIGNATURE | (t.playing ? CLAP_TRANSPORT_IS_PLAYING : 0);
        e.song_pos_beats = std::llround (beats * (double) CLAP_BEATTIME_FACTOR);
        e.song_pos_seconds = std::llround ((t.seconds + later) * (double) CLAP_SECTIME_FACTOR);
        e.tempo = t.tempo;
        e.bar_start = std::llround (number * bar * (double) CLAP_BEATTIME_FACTOR);
        e.bar_number = (int32_t) number;
        e.tsig_num = (uint16_t) t.numerator;
        e.tsig_denom = (uint16_t) t.denominator;
        return e;
    }
}

//==============================================================================
// One .clap file in memory. Instances of the same file share it; the last one to go unloads it.
class ClapModule
{
public:
    static std::shared_ptr<ClapModule> open (fs::path file, bool shadow, std::string& error)
    {
        file.make_preferred(); // LoadLibrary wants backslashes
        std::error_code ec;
        const auto written = fs::last_write_time (file, ec);

        if (ec)
        {
            error = "No such file: " + utf8 (file.wstring());
            return {};
        }

        // A copy is of one build of the file: a newer build is another module, and gets a copy of its own
        static std::map<std::wstring, std::weak_ptr<ClapModule>> open;
        const auto key = file.wstring() + (shadow ? L"|" + std::to_wstring (written.time_since_epoch().count()) : L"");

        if (auto there = open[key].lock())
            return there;

        std::shared_ptr<ClapModule> m (new ClapModule);

        if (! m->start (file, shadow, error))
            return {};

        open[key] = m;
        return m;
    }

    ~ClapModule()
    {
        if (entry != nullptr)
            entry->deinit();

        if (dll != nullptr)
            FreeLibrary (dll);

        if (! copy.empty())
        {
            std::error_code ec;
            fs::remove (copy, ec);
        }
    }

    const clap_plugin_factory_t* factory = nullptr;

private:
    ClapModule() = default;

    bool start (const fs::path& file, bool shadow, std::string& error)
    {
        auto toLoad = file;

        if (shadow)
        {
            static std::atomic<int> count { 0 };
            std::error_code ec;
            const auto folder = fs::temp_directory_path (ec) / L"ClapCHOP";
            fs::create_directories (folder, ec);
            copy = folder / (file.stem().wstring() + L"-" + std::to_wstring (GetCurrentProcessId()) + L"-"
                             + std::to_wstring (++count) + L".clap");

            if (! fs::copy_file (file, copy, fs::copy_options::overwrite_existing, ec))
            {
                error = "Could not copy the plugin to " + utf8 (folder.wstring());
                copy.clear();
                return false;
            }

            toLoad = copy;
        }

        dll = LoadLibraryExW (toLoad.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);

        if (dll == nullptr)
        {
            error = "Windows could not load the file (error " + std::to_string (GetLastError()) + ")";
            return false;
        }

        const auto* e = reinterpret_cast<const clap_plugin_entry_t*> (GetProcAddress (dll, "clap_entry"));

        if (e == nullptr || ! clap_version_is_compatible (e->clap_version))
        {
            error = "Not a CLAP plugin this host can read";
            return false;
        }

        if (! e->init (utf8 (file.wstring()).c_str()))
        {
            error = "The plugin file would not start (clap_entry.init)";
            return false;
        }

        entry = e;
        factory = static_cast<const clap_plugin_factory_t*> (entry->get_factory (CLAP_PLUGIN_FACTORY_ID));

        if (factory == nullptr)
            error = "The file holds no plugins";

        return factory != nullptr;
    }

    HMODULE dll = nullptr;
    const clap_plugin_entry_t* entry = nullptr;
    fs::path copy;
};

//==============================================================================
ClapHost::ClapHost()
{
    host.clap_version = CLAP_VERSION;
    host.host_data = this;
    host.name = "TDXCLAP";
    host.vendor = "Function Store";
    host.url = "";
    host.version = "0.2.0";
    host.get_extension = getExtension;
    host.request_restart  = [] (const clap_host_t* h) { self (h).wantsRestart = true; };
    host.request_process  = [] (const clap_host_t*) {}; // it is processed all the time
    host.request_callback = [] (const clap_host_t* h) { self (h).wantsCallback = true; };
}

ClapHost::~ClapHost() { unload(); }

const void* CLAP_ABI ClapHost::getExtension (const clap_host_t*, const char* id)
{
    static const clap_host_thread_check_t threadCheck {
        [] (const clap_host_t* h) { return GetCurrentThreadId() == self (h).mainThread; },
        [] (const clap_host_t* h) { return self (h).inProcess && GetCurrentThreadId() == self (h).mainThread; } };

    static const clap_host_params_t hostParams {
        [] (const clap_host_t* h, clap_param_rescan_flags) { self (h).paramsKnown = false; self (h).paramsOther = true; },
        [] (const clap_host_t*, clap_id, clap_param_clear_flags) {},
        [] (const clap_host_t*) {} };                        // process() comes every cook

    static const clap_host_state_t hostState { [] (const clap_host_t*) {} };
    static const clap_host_latency_t hostLatency { [] (const clap_host_t*) {} };
    static const clap_host_tail_t hostTail { [] (const clap_host_t*) {} };

    static const clap_host_log_t hostLog {
        [] (const clap_host_t*, clap_log_severity, const char* text) { OutputDebugStringA ((orEmpty (text) + "\n").c_str()); } };

    static const clap_host_gui_t hostGui {
        [] (const clap_host_t*) {},
        [] (const clap_host_t* h, uint32_t width, uint32_t height)
        {
            // While the window is being opened it has no size to keep yet, and takes the plugin's when it is done
            return self (h).window == nullptr || self (h).window->requestResize (width, height);
        },
        [] (const clap_host_t*) { return false; },
        [] (const clap_host_t*) { return false; },
        [] (const clap_host_t*, bool) {} }; // for windows that float, which are not used

    static const clap_host_event_registry_t eventRegistry {
        [] (const clap_host_t* h, const char* name, uint16_t* number)
        {
            auto& all = self (h).spaces;
            *number = UINT16_MAX;

            if (name == nullptr || *name == 0 || all.size() >= UINT16_MAX - 1)
                return false;

            auto at = std::find (all.begin(), all.end(), name);
            if (at == all.end()) at = all.insert (at, name);
            *number = (uint16_t) (at - all.begin() + 1);
            return true;
        } };

    if (std::strcmp (id, CLAP_EXT_EVENT_REGISTRY) == 0) return &eventRegistry;
    if (std::strcmp (id, CLAP_EXT_GUI) == 0)          return &hostGui;
    if (std::strcmp (id, CLAP_EXT_THREAD_CHECK) == 0) return &threadCheck;
    if (std::strcmp (id, CLAP_EXT_PARAMS) == 0)       return &hostParams;
    if (std::strcmp (id, CLAP_EXT_STATE) == 0)        return &hostState;
    if (std::strcmp (id, CLAP_EXT_LATENCY) == 0)      return &hostLatency;
    if (std::strcmp (id, CLAP_EXT_TAIL) == 0)         return &hostTail;
    if (std::strcmp (id, CLAP_EXT_LOG) == 0)          return &hostLog;
    return nullptr;
}

bool ClapHost::load (const std::wstring& path, uint32_t index, bool shadow, double sampleRate, std::string& error)
{
    unload();
    mainThread = GetCurrentThreadId();
    rate = sampleRate;
    module = ClapModule::open (path, shadow, error);

    if (module == nullptr)
        return false;

    const auto* descriptor = index < module->factory->get_plugin_count (module->factory)
                               ? module->factory->get_plugin_descriptor (module->factory, index) : nullptr;

    if (descriptor == nullptr)
    {
        error = "The file has no plugin number " + std::to_string (index);
        unload();
        return false;
    }

    plugin = module->factory->create_plugin (module->factory, &host, descriptor->id);

    if (plugin == nullptr || ! plugin->init (plugin))
    {
        error = "The plugin would not start";
        unload();
        return false;
    }

    paramsExt = static_cast<const clap_plugin_params_t*> (plugin->get_extension (plugin, CLAP_EXT_PARAMS));
    stateExt = static_cast<const clap_plugin_state_t*> (plugin->get_extension (plugin, CLAP_EXT_STATE));
    makePorts (true, inPorts, inBuffers);
    makePorts (false, outPorts, outBuffers);

    if (! activate (error))
    {
        unload();
        return false;
    }

    return true;
}

void ClapHost::unload()
{
    closeWindow();
    deactivate();

    if (plugin != nullptr)
        plugin->destroy (plugin);

    plugin = nullptr;
    paramsExt = nullptr;
    stateExt = nullptr;
    module.reset(); // after the plugin: this may unload its code
    queue.clear();
    spaces.clear();
    custom.clear();
    moved.clear();
    known.clear();
    readOnly.clear();
    paramsKnown = paramsOther = false;
    inPorts.clear();
    outPorts.clear();
    inBuffers.clear();
    outBuffers.clear();
    wantsCallback = wantsRestart = false;
    position = 0;
    counted = {};
}

bool ClapHost::activate (std::string& error)
{
    active = plugin->activate (plugin, rate, 1, kMaxBlock);

    ++starts;

    if (! active)
        error = "The plugin would not run at " + std::to_string ((int) rate) + " Hz";

    return active;
}

void ClapHost::deactivate()
{
    if (processing)
    {
        inProcess = true; // stop_processing belongs to the audio thread
        plugin->stop_processing (plugin);
        inProcess = false;
    }

    if (active)
        plugin->deactivate (plugin);

    active = processing = false;

    // Their sound is gone, and the plugin will say no more about them
    dropQueuedNotes();

    for (auto& n : notes)
        ended.push_back ({ n.id, n.key, n.channel, 0, n.voice });

    notes.clear();
    noteOutOff ({ false, -1, -1, -1, 0.0, 0 });
}

void ClapHost::dropQueuedNotes()
{
    queue.erase (std::remove_if (queue.begin(), queue.end(), [] (auto& q)
    {
        if (! q.own.empty())
            return false;

        const auto type = q.event.header.type;
        return type == CLAP_EVENT_NOTE_ON || type == CLAP_EVENT_NOTE_OFF || type == CLAP_EVENT_NOTE_EXPRESSION
            || (type == CLAP_EVENT_PARAM_MOD && q.event.mod.note_id >= 0);
    }), queue.end());
}

bool ClapHost::setSampleRate (double sampleRate, std::string& error)
{
    if (plugin == nullptr || sampleRate == rate)
        return true;

    rate = sampleRate;
    deactivate();
    return activate (error);
}

void ClapHost::idle()
{
    if (plugin == nullptr)
        return;

    if (window != nullptr && window->wantsToClose())
        closeWindow();

    if (wantsCallback)
    {
        wantsCallback = false;
        plugin->on_main_thread (plugin);
    }

    if (wantsRestart)
    {
        wantsRestart = false;
        deactivate();
        std::string ignored;
        activate (ignored);
    }
}

bool ClapHost::openWindow (void* owner, std::string& error)
{
    if (plugin == nullptr)
        return false;

    if (window != nullptr && window->wantsToClose())
        closeWindow();

    if (window != nullptr)
    {
        window->toFront();
        return true;
    }

    const POINT at { windowPlace[0], windowPlace[1] };
    window = PluginWindow::open (plugin, static_cast<HWND> (owner), windowPlaced ? &at : nullptr, error);
    return window != nullptr;
}

void ClapHost::closeWindow()
{
    if (window == nullptr)
        return;

    const auto at = window->place();
    windowPlace[0] = at.x;
    windowPlace[1] = at.y;
    windowPlaced = true;
    window.reset();
}

void* ClapHost::windowHandle() const { return window != nullptr && ! window->wantsToClose() ? window->handle() : nullptr; }

std::string ClapHost::id() const      { return plugin != nullptr ? orEmpty (plugin->desc->id) : ""; }
std::string ClapHost::name() const    { return plugin != nullptr ? orEmpty (plugin->desc->name) : ""; }
std::string ClapHost::version() const { return plugin != nullptr ? orEmpty (plugin->desc->version) : ""; }

uint32_t ClapHost::numInputs() const
{
    uint32_t n = 0;
    for (auto& b : inBuffers) n += b.channel_count;
    return n;
}

uint32_t ClapHost::numOutputs() const
{
    uint32_t n = 0;
    for (auto& b : outBuffers) n += b.channel_count;
    return n;
}

uint32_t ClapHost::latency() const
{
    if (! active)
        return 0;

    const auto* ext = static_cast<const clap_plugin_latency_t*> (plugin->get_extension (plugin, CLAP_EXT_LATENCY));
    return ext != nullptr ? ext->get (plugin) : 0;
}

void ClapHost::makePorts (bool isInput, std::vector<Port>& ports, std::vector<clap_audio_buffer_t>& buffers)
{
    const auto* ext = static_cast<const clap_plugin_audio_ports_t*> (plugin->get_extension (plugin, CLAP_EXT_AUDIO_PORTS));
    const uint32_t count = ext != nullptr ? ext->count (plugin, isInput) : 0;
    ports.resize (count);
    buffers.resize (count);

    for (uint32_t i = 0; i < count; ++i)
    {
        clap_audio_port_info_t info {};
        ext->get (plugin, i, isInput, &info);
        ports[i].data.assign (info.channel_count, std::vector<float> (kMaxBlock, 0.0f));

        for (auto& channel : ports[i].data)
            ports[i].pointers.push_back (channel.data());

        buffers[i] = {};
        buffers[i].data32 = ports[i].pointers.data();
        buffers[i].channel_count = info.channel_count;
    }
}

//==============================================================================
void ClapHost::push (const AnyEvent& e, int64_t delay, std::vector<uint64_t> own)
{
    Queued q { position + std::max<int64_t> (0, delay), e, std::move (own) };
    const auto place = std::upper_bound (queue.begin(), queue.end(), q, [] (auto& a, auto& b) { return a.at < b.at; });
    queue.insert (place, std::move (q));
}

ClapHost::Note* ClapHost::findNote (int32_t noteId)
{
    const auto it = std::find_if (notes.begin(), notes.end(), [=] (auto& n) { return n.id == noteId; });
    return it != notes.end() ? &*it : nullptr;
}

void ClapHost::noteEnded (const clap_event_note_t& e, int64_t offset)
{
    // A plugin that keeps no ids says -1: then it is the oldest note of that key
    const auto it = std::find_if (notes.begin(), notes.end(), [&] (auto& n)
    {
        return e.note_id >= 0 ? n.id == e.note_id : (e.key < 0 || n.key == e.key) && (e.channel < 0 || n.channel == e.channel);
    });

    if (it == notes.end())
        return;

    ended.push_back ({ it->id, it->key, it->channel, offset, it->voice });
    notes.erase (it);
}

std::vector<ClapHost::NoteEnd> ClapHost::takeNoteEnds() { return std::exchange (ended, {}); }

int32_t ClapHost::noteOn (int key, double velocity, int channel, int64_t delay, std::optional<int> voice)
{
    const Note n { nextNoteId++, (int16_t) key, (int16_t) channel, false, voice };
    notes.push_back (n);

    AnyEvent e {};
    e.note = { { sizeof (clap_event_note_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_ON, CLAP_EVENT_IS_LIVE },
               n.id, 0, n.channel, n.key, velocity };
    push (e, delay);
    return n.id;
}

void ClapHost::noteOutOn (const NoteOut& n)
{
    constexpr size_t kMostHeld = 1024; // for plugins that never let go

    if (n.key < 0 || n.key > 127)
        return;

    if (heldOut.size() >= kMostHeld)
    {
        auto oldest = heldOut.front();
        heldOut.erase (heldOut.begin());
        oldest.on = false;
        oldest.velocity = 0.0;
        oldest.offset = n.offset;
        notesOut.push_back (oldest);
    }

    ++counted.notesOut;
    heldOut.push_back (n);
    notesOut.push_back (n);
}

void ClapHost::noteOutOff (const NoteOut& n)
{
    auto is = [] (int given, int its) { return given < 0 || given == its; };

    heldOut.erase (std::remove_if (heldOut.begin(), heldOut.end(), [&] (auto& h)
    {
        if (! is (n.id, h.id) || ! is (n.key, h.key) || ! is (n.channel, h.channel))
            return false;

        notesOut.push_back ({ false, h.id, h.key, h.channel, n.velocity, n.offset });
        return true;
    }), heldOut.end());
}

// Plugins made for other formats first often send their notes as MIDI
void ClapHost::midiOut (const clap_event_midi_t& e, int64_t offset)
{
    const int kind = e.data[0] & 0xf0;

    if (kind != 0x80 && kind != 0x90)
    {
        ++counted.otherOut;
        return;
    }

    const bool on = kind == 0x90 && e.data[2] > 0; // a note-on without velocity is a note-off
    const NoteOut n { on, -1, (int16_t) (e.data[1] & 0x7f), (int16_t) (e.data[0] & 0x0f), (e.data[2] & 0x7f) / 127.0, offset };
    on ? noteOutOn (n) : noteOutOff (n);
}

std::vector<ClapHost::NoteOut> ClapHost::takeNotesOut() { return std::exchange (notesOut, {}); }

bool ClapHost::sendEvent (const std::string& space, uint16_t type, const void* data, size_t size, int64_t delay)
{
    const auto at = std::find (spaces.begin(), spaces.end(), space);

    if (at == spaces.end())
        return false;

    AnyEvent e {};
    e.header = { (uint32_t) (sizeof (e.header) + size), 0, (uint16_t) (at - spaces.begin() + 1), type, CLAP_EVENT_IS_LIVE };
    std::vector<uint64_t> own ((e.header.size + 7) / 8);
    std::memcpy (own.data(), &e.header, sizeof (e.header));

    if (size > 0)
        std::memcpy (reinterpret_cast<char*> (own.data()) + sizeof (e.header), data, size);

    push (e, delay, std::move (own));
    return true;
}

std::vector<ClapHost::CustomEvent> ClapHost::takeCustomEvents() { return std::exchange (custom, {}); }

std::vector<ClapHost::ParamChange> ClapHost::takeParamChanges()
{
    auto all = std::exchange (moved, {});

    if (! all.empty())
        for (auto& p : readOnlyParams())
            all.erase (std::remove_if (all.begin(), all.end(), [&] (auto& m) { return m.id == p.id; }), all.end());

    return all;
}

void ClapHost::paramMoved (const clap_event_param_value_t& e, int64_t offset)
{
    if (e.note_id >= 0 || e.key >= 0 || e.channel >= 0)
        return; // for one note: the parameter itself is where it was

    for (auto& m : moved)
        if (m.id == e.param_id) { m.value = e.value; m.offset = offset; return; }

    moved.push_back ({ e.param_id, e.value, offset });
}

void ClapHost::customEvent (const clap_event_header_t& e, int64_t offset)
{
    if (e.space_id > spaces.size() || e.size < sizeof (e))
        return; // in a space nobody asked for

    const auto* data = reinterpret_cast<const char*> (&e);
    custom.push_back ({ spaces[e.space_id - 1u], e.type, { data + sizeof (e), data + e.size }, offset });
}

bool ClapHost::noteOff (int32_t noteId, int64_t delay)
{
    auto* n = findNote (noteId);

    if (n == nullptr || n->released)
        return false;

    AnyEvent e {};
    e.note = { { sizeof (clap_event_note_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_OFF, CLAP_EVENT_IS_LIVE },
               n->id, 0, n->channel, n->key, 0.0 };
    push (e, delay);
    n->released = true;

    // Not every plugin says when a note ends: the oldest of those let go are given up
    constexpr int kMostReleased = 1024;

    if (std::count_if (notes.begin(), notes.end(), [] (auto& x) { return x.released; }) > kMostReleased)
        notes.erase (std::find_if (notes.begin(), notes.end(), [] (auto& x) { return x.released; }));

    return true;
}

bool ClapHost::noteExpression (int32_t noteId, int32_t expression, double value, int64_t delay)
{
    const auto* n = findNote (noteId);

    if (n == nullptr)
        return false;

    AnyEvent e {};
    e.expression = { { sizeof (clap_event_note_expression_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_EXPRESSION, CLAP_EVENT_IS_LIVE },
                     expression, n->id, 0, n->channel, n->key, value };
    push (e, delay);
    return true;
}

void ClapHost::panic()
{
    dropQueuedNotes();

    for (auto& n : notes)
    {
        AnyEvent e {};
        e.note = { { sizeof (clap_event_note_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_CHOKE, CLAP_EVENT_IS_LIVE },
                   n.id, 0, n.channel, n.key, 0.0 };
        push (e, 0);
        ended.push_back ({ n.id, n.key, n.channel, 0, n.voice });
    }

    notes.clear();
}

void ClapHost::setParam (clap_id paramId, double value, int64_t delay)
{
    AnyEvent e {};
    e.param = { { sizeof (clap_event_param_value_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, CLAP_EVENT_IS_LIVE },
                paramId, nullptr, -1, -1, -1, -1, value };
    push (e, delay);
}

bool ClapHost::paramMod (clap_id paramId, double amount, int32_t noteId, int64_t delay)
{
    Note all { -1, -1, -1, false, {} };
    const auto* n = noteId < 0 ? &all : findNote (noteId);

    if (n == nullptr)
        return false;

    AnyEvent e {};
    e.mod = { { sizeof (clap_event_param_mod_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_MOD, CLAP_EVENT_IS_LIVE },
              paramId, nullptr, n->id, (int16_t) (noteId < 0 ? -1 : 0), n->channel, n->key, amount };
    push (e, delay);
    return true;
}

void ClapHost::process (const float* const* in, uint32_t numIn, float* const* out, uint32_t numOut, uint32_t numSamples,
                        const Transport* transport)
{
    for (uint32_t c = 0; c < numOut; ++c)
        std::fill_n (out[c], numSamples, 0.0f);

    if (! active)
        return;

    inProcess = true;

    if (! processing)
        processing = plugin->start_processing (plugin);

    for (uint32_t start = 0; processing && start < numSamples;)
    {
        const uint32_t n = std::min (kMaxBlock, numSamples - start);
        uint32_t channel = 0;

        for (auto& port : inPorts)
            for (auto& data : port.data)
            {
                if (channel < numIn) std::copy_n (in[channel] + start, n, data.data());
                else                 std::fill_n (data.data(), n, 0.0f);
                ++channel;
            }

        block.clear();
        size_t taken = 0;

        for (; taken < queue.size() && queue[taken].at < position + n; ++taken)
        {
            block.push_back (std::move (queue[taken]));
            block.back().header().time = (uint32_t) std::max<int64_t> (0, block.back().at - position);
        }

        queue.erase (queue.begin(), queue.begin() + (std::ptrdiff_t) taken);

        const clap_input_events_t inEvents {
            &block,
            [] (const clap_input_events_t* l) { return (uint32_t) static_cast<std::vector<Queued>*> (l->ctx)->size(); },
            [] (const clap_input_events_t* l, uint32_t i) -> const clap_event_header_t* {
                return &(*static_cast<std::vector<Queued>*> (l->ctx))[i].header(); } };

        struct Out { ClapHost& host; uint32_t start; } to { *this, start };

        const clap_output_events_t outEvents {
            &to,
            [] (const clap_output_events_t* l, const clap_event_header_t* e)
            {
                auto& o = *static_cast<Out*> (l->ctx);
                auto& s = o.host.counted;
                const int64_t at = (int64_t) o.start + e->time;

                auto note = [&] (bool on)
                {
                    const auto& n = *reinterpret_cast<const clap_event_note_t*> (e);
                    return NoteOut { on, n.note_id, n.key, n.channel, n.velocity, at };
                };

                if (e->space_id != CLAP_CORE_EVENT_SPACE_ID)  { ++s.customOut; o.host.customEvent (*e, at); }
                else if (e->type == CLAP_EVENT_NOTE_END)      { ++s.noteEnds; o.host.noteEnded (*reinterpret_cast<const clap_event_note_t*> (e), at); }
                else if (e->type == CLAP_EVENT_NOTE_ON)       o.host.noteOutOn (note (true));
                else if (e->type == CLAP_EVENT_NOTE_OFF || e->type == CLAP_EVENT_NOTE_CHOKE) o.host.noteOutOff (note (false));
                else if (e->type == CLAP_EVENT_MIDI)          o.host.midiOut (*reinterpret_cast<const clap_event_midi_t*> (e), at);
                else if (e->type == CLAP_EVENT_PARAM_VALUE)   { ++s.paramsOut; o.host.paramMoved (*reinterpret_cast<const clap_event_param_value_t*> (e), at); }
                else                                          ++s.otherOut;

                return true;
            } };

        clap_process_t p {};
        p.steady_time = position;
        p.frames_count = n;
        const auto place = transport != nullptr ? placeAt (*transport, start / rate) : clap_event_transport_t {};
        p.transport = transport != nullptr ? &place : nullptr;
        p.audio_inputs = inBuffers.data();
        p.audio_inputs_count = (uint32_t) inBuffers.size();
        p.audio_outputs = outBuffers.data();
        p.audio_outputs_count = (uint32_t) outBuffers.size();
        p.in_events = &inEvents;
        p.out_events = &outEvents;

        const bool ok = plugin->process (plugin, &p) != CLAP_PROCESS_ERROR;
        channel = 0;

        for (auto& port : outPorts)
            for (auto& data : port.data)
            {
                if (ok && channel < numOut) std::copy_n (data.data(), n, out[channel] + start);
                ++channel;
            }

        position += n;
        start += n;
        ++counted.blocks;
        counted.samples += n;
    }

    inProcess = false;
}

//==============================================================================
std::vector<ClapHost::Param> ClapHost::params() const
{
    std::vector<Param> list;

    for (uint32_t i = 0; paramsExt != nullptr && i < paramsExt->count (plugin); ++i)
    {
        clap_param_info_t info {};

        if (! paramsExt->get_info (plugin, i, &info))
            continue;

        Param p { info.id, info.name, info.module, info.min_value, info.max_value, info.default_value, info.default_value, info.flags };
        paramsExt->get_value (plugin, info.id, &p.value);
        list.push_back (std::move (p));
    }

    return list;
}

double ClapHost::paramValue (clap_id id) const
{
    double v = 0.0;
    if (paramsExt != nullptr) paramsExt->get_value (plugin, id, &v);
    return v;
}

std::string ClapHost::paramText (clap_id id, double value) const
{
    char text[256] {};
    return paramsExt != nullptr && paramsExt->value_to_text (plugin, id, value, text, sizeof (text)) ? text : "";
}

const std::vector<ClapHost::Param>& ClapHost::knownParams()
{
    readOnlyParams();
    return known;
}

const std::vector<ClapHost::Param>& ClapHost::readOnlyParams()
{
    if (plugin != nullptr && ! std::exchange (paramsKnown, true))
    {
        readOnly = known = params();
        readOnly.erase (std::remove_if (readOnly.begin(), readOnly.end(), [] (const Param& p)
                        { return (p.flags & CLAP_PARAM_IS_READONLY) == 0 || (p.flags & CLAP_PARAM_IS_HIDDEN) != 0; }), readOnly.end());
    }

    return readOnly;
}

bool ClapHost::saveState (std::vector<char>& out) const
{
    out.clear();

    if (stateExt == nullptr)
        return false;

    const clap_ostream_t stream { &out, [] (const clap_ostream_t* s, const void* data, uint64_t size) -> int64_t
    {
        auto& o = *static_cast<std::vector<char>*> (s->ctx);
        o.insert (o.end(), static_cast<const char*> (data), static_cast<const char*> (data) + size);
        return (int64_t) size;
    } };

    return stateExt->save (plugin, &stream);
}

bool ClapHost::loadState (const std::vector<char>& in)
{
    if (stateExt == nullptr)
        return false;

    struct Reader { const std::vector<char>& data; size_t at; } reader { in, 0 };

    const clap_istream_t stream { &reader, [] (const clap_istream_t* s, void* buffer, uint64_t size) -> int64_t
    {
        auto& r = *static_cast<Reader*> (s->ctx);
        const auto n = std::min<size_t> ((size_t) size, r.data.size() - r.at);
        std::memcpy (buffer, r.data.data() + r.at, n);
        r.at += n;
        return (int64_t) n;
    } };

    return stateExt->load (plugin, &stream);
}
