// A CLAP host as a TouchDesigner CHOP: audio out (and in), voices and modulation from CHOPs, all of it from Python too,
// note ends and the plugin's own events to a callbacks DAT.
// A prototype. See docs/design.md.
#include <Python.h>

#include "CHOP_CPlusPlusBase.h"
#include "ClapHost.h"
#include "Inputs.h"
#include "Playhead.h"

#include <windows.h>

#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>

using namespace TD;

namespace
{
    std::wstring wide (const char* s)
    {
        const int n = MultiByteToWideChar (CP_UTF8, 0, s, -1, nullptr, 0);
        std::wstring w ((size_t) n, L'\0');
        MultiByteToWideChar (CP_UTF8, 0, s, -1, w.data(), n);
        w.resize ((size_t) (n > 0 ? n - 1 : 0));
        return w;
    }

    // TouchDesigner's window, or null where this thread has none. mainWindowHandle stays 0 in an operator that was loaded
    // with its project, so it is looked up. Only among this thread's windows: while a project opens, TouchDesigner shows
    // one that belongs to another thread
    HWND appWindow (const OP_NodeInfo& node)
    {
        if (node.mainWindowHandle != nullptr && GetWindowThreadProcessId (node.mainWindowHandle, nullptr) == GetCurrentThreadId())
            return node.mainWindowHandle;

        HWND found = nullptr;

        EnumThreadWindows (GetCurrentThreadId(), [] (HWND w, LPARAM to) -> BOOL
        {
            if (! IsWindowVisible (w) || GetWindow (w, GW_OWNER) != nullptr)
                return TRUE;

            *reinterpret_cast<HWND*> (to) = w;
            return FALSE;
        }, reinterpret_cast<LPARAM> (&found));

        return found;
    }
}

class ClapCHOP : public CHOP_CPlusPlusBase
{
public:
    explicit ClapCHOP (const OP_NodeInfo* i) : node (i) {}

    ClapHost host;
    double rate = 48000.0;
    bool valuesOther = false; // loadState() has given the plugin other values

    //==========================================================================
    void getGeneralInfo (CHOP_GeneralInfo* g, const OP_Inputs*, void*) override
    {
        g->cookEveryFrameIfAsked = true;
        g->timeslice = true;
        g->inputMatchIndex = 0;
    }

    // Runs before execute() in a cook, and says how many channels there are: so the plugin is loaded here
    bool getOutputInfo (CHOP_OutputInfo* info, const OP_Inputs* inputs, void*) override
    {
        rate = std::max (8000.0, inputs->getParDouble ("Rate"));
        sync (inputs);

        if (std::exchange (wantsWindow, false) && host.isLoaded())
        {
            windowError.clear();
            host.openWindow (appWindow (*node), windowError);
        }

        info->numChannels = host.isLoaded() ? (int32_t) host.numOutputs() : 2;
        info->sampleRate = (float) rate;
        return true;
    }

    void getChannelName (int32_t index, OP_String* name, const OP_Inputs*, void*) override
    {
        name->setString (("chan" + std::to_string (index + 1)).c_str());
    }

    void execute (CHOP_Output* out, const OP_Inputs* inputs, void*) override
    {
        const auto before = std::chrono::steady_clock::now();
        host.idle();

        if (std::exchange (hasLoaded, false))
            tellLoad();

        voiceInput.apply (host, table (inputs->getInputCHOP (1)));
        modulationInput.apply (host, table (inputs->getInputCHOP (2)), out->numSamples);

        std::vector<const float*> in;

        if (const auto* chop = inputs->getInputCHOP (0); chop != nullptr && chop->numChannels > 0) // an In CHOP without a wire has none
        {
            fitsInput = chop->numSamples == out->numSamples;

            for (int c = 0; fitsInput && c < chop->numChannels; ++c)
                in.push_back (chop->getChannelData (c));
        }
        else
            fitsInput = true;

        transport = playhead.next (timeline (inputs), inputs->getParInt ("Customplayhead") == 0, out->numSamples, rate);
        host.process (in.data(), (uint32_t) in.size(), out->channels, (uint32_t) out->numChannels, (uint32_t) out->numSamples, &transport);

        peak = 0.0f;

        for (int c = 0; c < out->numChannels; ++c)
            for (int i = 0; i < out->numSamples; ++i)
                peak = std::max (peak, std::abs (out->channels[c][i]));

        sliceSamples = out->numSamples;
        milliseconds = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - before).count();
        tellNoteEnds();
        tellNotesOut();
        tellCustomEvents();
        tellParams();
    }

    void inputConnectorLabel (int index, OP_InputLabel* label, void*) override
    {
        static const char* names[] = { "Audio", "Voices", "Modulation" };

        if (index >= 0 && index < 3)
            label->label->setString (names[index]);
    }

    //==========================================================================
    void setupParameters (OP_ParameterManager* m, void*) override
    {
        const char* page = "CLAP";

        OP_StringParameter file ("File");
        file.label = "File";
        file.page = page;
        file.help = "The .clap file to load.";
        m->appendFile (file);

        OP_NumericParameter plugin ("Plugin");
        plugin.label = "Plugin";
        plugin.page = page;
        plugin.help = "Which plugin, where one file holds several. 0 is the first.";
        plugin.minValues[0] = 0;
        plugin.clampMins[0] = true;
        plugin.maxSliders[0] = 8;
        m->appendInt (plugin);

        OP_NumericParameter rateParam ("Rate");
        rateParam.label = "Sample Rate";
        rateParam.page = page;
        rateParam.help = "Samples per second the plugin runs at. Match the Audio Device Out CHOP.";
        rateParam.defaultValues[0] = 48000;
        rateParam.minSliders[0] = 44100;
        rateParam.maxSliders[0] = 96000;
        m->appendInt (rateParam);

        OP_NumericParameter shadow ("Shadowcopy");
        shadow.label = "Shadow Copy";
        shadow.page = page;
        shadow.help = "On: load a copy of the file, so a new build can replace it while it is in use. Off: load the file itself.";
        shadow.defaultValues[0] = 1;
        m->appendToggle (shadow);

        OP_NumericParameter reload ("Reload");
        reload.label = "Reload Plugin";
        reload.page = page;
        reload.help = "Load the file again and give the plugin its state back.";
        m->appendPulse (reload);

        OP_NumericParameter display ("Displaygui");
        display.label = "Display Plugin GUI";
        display.page = page;
        display.help = "Open the plugin's own window, or bring it to the front.";
        m->appendPulse (display);

        page = "Playhead";

        OP_NumericParameter custom ("Customplayhead");
        custom.label = "Custom Playhead";
        custom.page = page;
        custom.help = "Off: the plugin follows TouchDesigner's timeline, its tempo and its signature. On: it runs by itself, with the values below.";
        m->appendToggle (custom);

        OP_NumericParameter play ("Play");
        play.label = "Play";
        play.page = page;
        play.help = "On: the custom playhead moves. Off: it stands still. The plugin makes sound either way.";
        play.defaultValues[0] = 1;
        m->appendToggle (play);

        OP_NumericParameter tempo ("Tempo");
        tempo.label = "Tempo (bpm)";
        tempo.page = page;
        tempo.help = "Quarter notes per minute. A change leaves the playhead where it is.";
        tempo.defaultValues[0] = 120;
        tempo.minValues[0] = 1;
        tempo.maxValues[0] = 999;
        tempo.clampMins[0] = tempo.clampMaxes[0] = true;
        tempo.minSliders[0] = 40;
        tempo.maxSliders[0] = 240;
        m->appendFloat (tempo);

        OP_NumericParameter signature ("Signature");
        signature.label = "Signature";
        signature.page = page;
        signature.help = "Beats in a bar, and the note that is one beat: 3 and 4 for 3/4.";
        signature.size = 2;

        for (int i = 0; i < 2; ++i)
        {
            signature.defaultValues[i] = 4;
            signature.minValues[i] = 1;
            signature.maxValues[i] = 64;
            signature.clampMins[i] = signature.clampMaxes[i] = true;
            signature.minSliders[i] = 1;
            signature.maxSliders[i] = 16;
        }

        m->appendInt (signature);

        OP_NumericParameter restart ("Restart");
        restart.label = "Restart";
        restart.page = page;
        restart.help = "Put the custom playhead back to the start of the first bar.";
        m->appendPulse (restart);
    }

    void pulsePressed (const char* name, void*) override
    {
        if (std::strcmp (name, "Reload") == 0)
            wantsReload = true;
        else if (std::strcmp (name, "Displaygui") == 0)
            wantsWindow = true;
        else if (std::strcmp (name, "Restart") == 0)
            playhead.restart();
    }

    //==========================================================================
    void saveData (OP_NodeSaveState* saver, void*) override
    {
        keepState();

        if (! state.empty())
        {
            saver->saveEntry ("plugin", stateOf.data(), (int64_t) stateOf.size());
            saver->saveEntry ("state", state.data(), (int64_t) state.size());
        }
    }

    // 2025.33070 and 2025.33230 write what saveData() gives into the .toe and the .tox, but hand nothing back here
    // (getKeyCount() is 0). Until that works, saveState() and loadState() in Python are the way to keep a state.
    void loadData (const OP_NodeLoadState* loader, void*) override
    {
        int64_t size = 0;

        if (const auto* d = static_cast<const char*> (loader->loadEntry ("plugin", &size)))
            stateOf.assign (d, (size_t) size);

        size = 0;

        if (const auto* d = static_cast<const char*> (loader->loadEntry ("state", &size)))
            state.assign (d, d + size);

        stateEntries = loader->getKeyCount();
    }

    //==========================================================================
    void getErrorString (OP_String* e, void*) override
    {
        if (! error.empty())
            e->setString (error.c_str());
    }

    void getWarningString (OP_String* w, void*) override
    {
        if (! windowError.empty())
            w->setString (windowError.c_str());
        else if (! fitsInput)
            w->setString ("The audio input's sample rate has to match Sample Rate. It is not heard.");
        else if (! voiceInput.problem().empty())
            w->setString (("Voices: " + voiceInput.problem()).c_str());
        else if (! modulationInput.problem().empty())
            w->setString (("Modulation: " + modulationInput.problem()).c_str());
    }

    void getInfoPopupString (OP_String* s, void*) override
    {
        if (host.isLoaded())
            s->setString ((host.name() + " " + host.version()).c_str());
    }

    // The plugin's read-only parameters come after the operator's own channels
    static constexpr int kInfoChannels = 21;
    int32_t getNumInfoCHOPChans (void*) override { return kInfoChannels + (int32_t) host.readOnlyParams().size(); }

    // Filter LFO: param_filter_lfo
    static std::string channelName (const ClapHost::Param& p)
    {
        std::string s = "param_";
        for (unsigned char c : p.name) s += std::isalnum (c) != 0 ? (char) std::tolower (c) : '_';
        return s;
    }

    void getInfoCHOPChan (int32_t index, OP_InfoCHOPChan* chan, void*) override
    {
        if (index >= kInfoChannels)
        {
            const auto& p = host.readOnlyParams()[(size_t) (index - kInfoChannels)];
            chan->name->setString (channelName (p).c_str());
            chan->value = (float) host.paramValue (p.id);
            return;
        }

        const auto& s = host.stats();
        const std::pair<const char*, double> all[] = {
            { "loaded", host.isLoaded() }, { "on_main_thread", cookThread != 0 }, { "cooks_before_window", cooksBeforeWindow },
            { "blocks", (double) s.blocks }, { "samples", (double) s.samples }, { "slice_samples", sliceSamples },
            { "peak", peak }, { "milliseconds", milliseconds }, { "latency", host.latency() },
            { "note_ends", (double) s.noteEnds }, { "notes_out", (double) s.notesOut },
            { "notes_sounding", host.notesSounding() }, { "params_out", (double) s.paramsOut }, { "custom_events", (double) s.customOut }, { "state_restored", stateRestored },
            { "window_open", host.windowHandle() != nullptr }, { "state_entries", stateEntries }, { "window_handle_given", node->mainWindowHandle != nullptr },
            { "playing", transport.playing }, { "tempo", transport.tempo }, { "beats", transport.beats } };

        chan->name->setString (all[index].first);
        chan->value = (float) all[index].second;
    }

private:
    // CLAP wants a plugin made, and its window handled, on the thread the program's windows are served on
    bool onWindowThread()
    {
        if (cookThread != 0 && cookThread == GetCurrentThreadId())
            return true; // known already

        if (appWindow (*node) == nullptr)
        {
            ++cooksBeforeWindow;
            return false;
        }

        cookThread = GetCurrentThreadId();
        return true;
    }

    // TouchDesigner's timeline where this operator is, or the operator's own Playhead parameters
    Playhead::Timeline timeline (const OP_Inputs* inputs)
    {
        const bool custom = inputs->getParInt ("Customplayhead") != 0;

        for (const char* name : { "Play", "Tempo", "Signature", "Restart" })
            inputs->enablePar (name, custom);

        Playhead::Timeline t;

        if (custom)
        {
            t.playing = inputs->getParInt ("Play") != 0;
            t.tempo = inputs->getParDouble ("Tempo");
            t.numerator = inputs->getParInt ("Signature", 0);
            t.denominator = inputs->getParInt ("Signature", 1);
            return t;
        }

        const auto* now = inputs->getTimeInfo();

        if (now->rate > 0.0)
        {
            t.frame = 1.0 / now->rate;
            t.seconds = (now->frame - 1.0) / now->rate; // the first frame is number 1
        }

        // The rest of it is there in Python only
        auto* args = node->context->createArgumentsTuple (0, nullptr);
        auto* time = args != nullptr ? PyObject_GetAttrString (PyTuple_GET_ITEM (args, 0), "time") : nullptr;

        auto read = [&] (const char* name, double otherwise)
        {
            auto* given = time != nullptr ? PyObject_GetAttrString (time, name) : nullptr;
            const double v = given != nullptr ? PyFloat_AsDouble (given) : otherwise;
            Py_XDECREF (given);

            if (PyErr_Occurred() == nullptr)
                return v;

            PyErr_Clear();
            return otherwise;
        };

        t.playing = read ("play", 1.0) != 0.0;
        t.tempo = read ("tempo", 120.0);
        t.numerator = (int) read ("signature1", 4.0);
        t.denominator = (int) read ("signature2", 4.0);
        Py_XDECREF (time);
        Py_XDECREF (args);
        PyErr_Clear();
        return t;
    }

    static Table table (const OP_CHOPInput* chop)
    {
        Table t;

        if (chop != nullptr && chop->numChannels > 0)
        {
            t.samples = chop->numSamples;

            for (int c = 0; c < chop->numChannels; ++c)
            {
                t.names.push_back (chop->getChannelName (c));
                t.data.push_back (chop->getChannelData (c));
            }
        }

        return t;
    }

    void call (const char* name, PyObject* args)
    {
        auto* given = node->context->callPythonCallback (name, args, nullptr, nullptr);
        Py_DECREF (args);
        Py_XDECREF (given);

        if (given == nullptr && PyErr_Occurred() != nullptr)
            PyErr_Print(); // to the textport
    }

    // onLoad() in the Callbacks DAT, before the plugin makes its first sound
    void tellLoad()
    {
        auto* args = node->context->createArgumentsTuple (1, nullptr);
        PyTuple_SET_ITEM (args, 1, PyBool_FromLong (stateRestored));
        call ("onLoad", args);
    }

    // onNoteEnd() in the Callbacks DAT, once for each note. It may play new ones
    void tellNoteEnds()
    {
        for (const auto& n : host.takeNoteEnds())
        {
            auto* args = node->context->createArgumentsTuple (5, nullptr);
            PyTuple_SET_ITEM (args, 1, PyLong_FromLong (n.id));
            PyTuple_SET_ITEM (args, 2, PyLong_FromLong (n.key));
            PyTuple_SET_ITEM (args, 3, PyLong_FromLong (n.channel));
            PyTuple_SET_ITEM (args, 4, PyFloat_FromDouble ((double) n.offset / rate));
            PyTuple_SET_ITEM (args, 5, n.voice ? PyLong_FromLong (*n.voice) : Py_NewRef (Py_None));
            call ("onNoteEnd", args);
        }
    }

    // onNoteOut() in the Callbacks DAT, for each note the plugin plays itself: once when it goes on and once when it goes off
    void tellNotesOut()
    {
        for (const auto& n : host.takeNotesOut())
        {
            auto* args = node->context->createArgumentsTuple (6, nullptr);
            PyTuple_SET_ITEM (args, 1, PyBool_FromLong (n.on));
            PyTuple_SET_ITEM (args, 2, n.id >= 0 ? PyLong_FromLong (n.id) : Py_NewRef (Py_None));
            PyTuple_SET_ITEM (args, 3, PyLong_FromLong (n.key));
            PyTuple_SET_ITEM (args, 4, PyFloat_FromDouble (n.velocity));
            PyTuple_SET_ITEM (args, 5, PyLong_FromLong (n.channel));
            PyTuple_SET_ITEM (args, 6, PyFloat_FromDouble ((double) n.offset / rate));
            call ("onNoteOut", args);
        }
    }

    // onCustomEvent() in the Callbacks DAT, once for each event of the plugin's own
    void tellCustomEvents()
    {
        for (const auto& e : host.takeCustomEvents())
        {
            auto* args = node->context->createArgumentsTuple (4, nullptr);
            PyTuple_SET_ITEM (args, 1, PyUnicode_DecodeUTF8 (e.space.data(), (Py_ssize_t) e.space.size(), "replace"));
            PyTuple_SET_ITEM (args, 2, PyLong_FromLong (e.type));
            PyTuple_SET_ITEM (args, 3, PyBytes_FromStringAndSize (e.data.data(), (Py_ssize_t) e.data.size()));
            PyTuple_SET_ITEM (args, 4, PyFloat_FromDouble ((double) e.offset / rate));
            call ("onCustomEvent", args);
        }
    }

    // onParamValue() in the Callbacks DAT, once for each parameter the plugin has moved. onParamsChanged() when it does not say which
    void tellParams()
    {
        const bool others = host.takeParamsChanged();
        const auto changes = host.takeParamChanges();

        if (std::exchange (valuesOther, false) || others)
            call ("onParamsChanged", node->context->createArgumentsTuple (0, nullptr));

        for (const auto& m : changes)
            for (const auto& p : std::vector<ClapHost::Param> (host.knownParams())) // a copy: the callback may do anything
                if (p.id == m.id)
                {
                    auto* args = node->context->createArgumentsTuple (4, nullptr);
                    PyTuple_SET_ITEM (args, 1, PyLong_FromUnsignedLong (p.id));
                    PyTuple_SET_ITEM (args, 2, PyUnicode_DecodeUTF8 (p.name.data(), (Py_ssize_t) p.name.size(), "replace"));
                    PyTuple_SET_ITEM (args, 3, PyFloat_FromDouble (m.value));
                    PyTuple_SET_ITEM (args, 4, PyFloat_FromDouble ((double) m.offset / rate));
                    call ("onParamValue", args);
                }
    }

    void keepState()
    {
        std::vector<char> now;

        if (host.isLoaded() && host.saveState (now))
        {
            state = std::move (now);
            stateOf = host.id();
        }
    }

    void sync (const OP_Inputs* inputs)
    {
        if (! onWindowThread())
        {
            // TouchDesigner's window comes within some cooks of a project opening
            if (cooksBeforeWindow > 600)
                error = "TouchDesigner's window is not served on the thread CHOPs cook on, so no plugin is loaded (CLAP needs it)";

            return;
        }

        const char* path = inputs->getParFilePath ("File");
        const Source wanted { path != nullptr ? path : "", inputs->getParInt ("Plugin"), inputs->getParInt ("Shadowcopy") != 0 };

        if (wanted == source && ! wantsReload)
        {
            if (! host.setSampleRate (rate, error))
                host.unload();

            return;
        }

        wantsReload = false;
        wantsWindow |= host.windowHandle() != nullptr; // one that is open comes back with the new plugin
        source = wanted;
        error.clear();
        stateRestored = false;
        keepState();
        host.unload();

        if (wanted.path.empty() || ! host.load (wide (wanted.path.c_str()), (uint32_t) wanted.index, wanted.shadow, rate, error))
            return;

        if (! state.empty() && stateOf == host.id())
            stateRestored = host.loadState (state);

        hasLoaded = true;
    }

    struct Source
    {
        std::string path;
        int index = 0;
        bool shadow = true;
        bool operator== (const Source& o) const { return path == o.path && index == o.index && shadow == o.shadow; }
    };

    const OP_NodeInfo* node;
    Source source;
    VoiceInput voiceInput;
    ModulationInput modulationInput;
    Playhead playhead;
    ClapHost::Transport transport;
    bool wantsReload = false, wantsWindow = false, fitsInput = true, stateRestored = false, hasLoaded = false;
    std::string error, windowError, stateOf;
    std::vector<char> state;

    unsigned long cookThread = 0; // 0: not found to be the window's yet
    int stateEntries = -1; // what loadData() was given; -1: it was not called
    int cooksBeforeWindow = 0, sliceSamples = 0;
    float peak = 0.0f;
    double milliseconds = 0.0;
};

//==============================================================================
// Python: op('claphost1').noteOn(60, velocity=0.8)
namespace
{
    // The operator behind a Python object, with a plugin in it; nullptr with a Python error set otherwise
    ClapCHOP* loadedChop (PyObject* self)
    {
        PY_GetInfo info;
        info.autoCook = false;
        auto* c = static_cast<ClapCHOP*> (reinterpret_cast<PY_Struct*> (self)->context->getNodeInstance (info));

        if (c != nullptr && ! c->host.isLoaded())
        {
            PyErr_SetString (PyExc_RuntimeError, "No plugin is loaded");
            return nullptr;
        }

        return c;
    }

    int64_t samples (const ClapCHOP& c, double seconds) { return (int64_t) std::llround (seconds * c.rate); }

    // A parameter by its name, the first that has it, or by its id. nullptr with a Python error set if there is none
    const ClapHost::Param* findParam (ClapCHOP& c, PyObject* which)
    {
        const bool byId = PyLong_Check (which);
        const auto id = byId ? PyLong_AsUnsignedLong (which) : 0ul;
        const char* name = byId ? "" : PyUnicode_AsUTF8 (which);

        if (name == nullptr || PyErr_Occurred() != nullptr)
            return nullptr;

        for (auto& p : c.host.knownParams())
            if (byId ? p.id == id : p.name == name)
                return &p;

        PyErr_Format (PyExc_KeyError, "The plugin has no parameter %R", which);
        return nullptr;
    }

    PyObject* noteOn (PyObject* self, PyObject* args, PyObject* kw)
    {
        static const char* names[] = { "key", "velocity", "channel", "delay", nullptr };
        int key = 60, channel = 0;
        double velocity = 1.0, delay = 0.0;

        if (! PyArg_ParseTupleAndKeywords (args, kw, "i|did", const_cast<char**> (names), &key, &velocity, &channel, &delay))
            return nullptr;

        if (key < 0 || key > 127 || channel < 0 || channel > 15)
            return PyErr_Format (PyExc_ValueError, "key is 0 to 127 and channel 0 to 15");

        auto* c = loadedChop (self);
        return c != nullptr ? PyLong_FromLong (c->host.noteOn (key, velocity, channel, samples (*c, delay))) : nullptr;
    }

    PyObject* noteOff (PyObject* self, PyObject* args, PyObject* kw)
    {
        static const char* names[] = { "noteId", "delay", nullptr };
        int noteId = 0;
        double delay = 0.0;

        if (! PyArg_ParseTupleAndKeywords (args, kw, "i|d", const_cast<char**> (names), &noteId, &delay))
            return nullptr;

        auto* c = loadedChop (self);
        return c != nullptr ? PyBool_FromLong (c->host.noteOff (noteId, samples (*c, delay))) : nullptr;
    }

    PyObject* voiceOf (PyObject* self, PyObject* arg)
    {
        const long noteId = PyLong_AsLong (arg);

        if (noteId == -1 && PyErr_Occurred() != nullptr)
            return nullptr;

        auto* c = loadedChop (self);

        if (c == nullptr)
            return nullptr;

        const auto voice = c->host.voiceOf ((int32_t) noteId);
        return voice ? PyLong_FromLong (*voice) : Py_NewRef (Py_None);
    }

    PyObject* panic (PyObject* self, PyObject*)
    {
        auto* c = loadedChop (self);

        if (c == nullptr)
            return nullptr;

        c->host.panic();
        Py_RETURN_NONE;
    }

    PyObject* noteExpression (PyObject* self, PyObject* args, PyObject* kw)
    {
        static const char* names[] = { "noteId", "expression", "value", "delay", nullptr };
        static const char* kinds[] = { "volume", "pan", "tuning", "vibrato", "expression", "brightness", "pressure" }; // in CLAP's order
        int noteId = 0;
        const char* kind = nullptr;
        double value = 0.0, delay = 0.0;

        if (! PyArg_ParseTupleAndKeywords (args, kw, "isd|d", const_cast<char**> (names), &noteId, &kind, &value, &delay))
            return nullptr;

        for (int i = 0; i < 7; ++i)
            if (std::strcmp (kind, kinds[i]) == 0)
            {
                auto* c = loadedChop (self);
                return c != nullptr ? PyBool_FromLong (c->host.noteExpression (noteId, i, value, samples (*c, delay))) : nullptr;
            }

        return PyErr_Format (PyExc_ValueError, "No such expression: %s", kind);
    }

    PyObject* setParam (PyObject* self, PyObject* args, PyObject* kw)
    {
        static const char* names[] = { "name", "value", "delay", nullptr };
        PyObject* which = nullptr;
        double value = 0.0, delay = 0.0;

        if (! PyArg_ParseTupleAndKeywords (args, kw, "Od|d", const_cast<char**> (names), &which, &value, &delay))
            return nullptr;

        auto* c = loadedChop (self);
        const auto* p = c != nullptr ? findParam (*c, which) : nullptr;

        if (p == nullptr)
            return nullptr;

        if ((p->flags & CLAP_PARAM_IS_READONLY) != 0)
            return PyErr_Format (PyExc_ValueError, "%s is read-only", p->name.c_str());

        c->host.setParam (p->id, value, samples (*c, delay));
        Py_RETURN_NONE;
    }

    PyObject* paramMod (PyObject* self, PyObject* args, PyObject* kw)
    {
        static const char* names[] = { "name", "amount", "noteId", "delay", nullptr };
        PyObject* which = nullptr;
        double amount = 0.0, delay = 0.0;
        PyObject* note = Py_None;

        if (! PyArg_ParseTupleAndKeywords (args, kw, "Od|Od", const_cast<char**> (names), &which, &amount, &note, &delay))
            return nullptr;

        const bool forOne = note != Py_None;
        const long noteId = forOne ? PyLong_AsLong (note) : -1;

        if (PyErr_Occurred() != nullptr)
            return nullptr;

        auto* c = loadedChop (self);

        if (c == nullptr)
            return nullptr;

        if (forOne && noteId < 0)
            return PyErr_Format (PyExc_ValueError, "No such note: %ld", noteId);

        const auto* p = findParam (*c, which);

        if (p == nullptr)
            return nullptr;

        if ((p->flags & (forOne ? CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID : CLAP_PARAM_IS_MODULATABLE)) == 0)
            return PyErr_Format (PyExc_ValueError, forOne ? "%s cannot be modulated for one note" : "%s cannot be modulated", p->name.c_str());

        return PyBool_FromLong (c->host.paramMod (p->id, amount, (int32_t) noteId, samples (*c, delay)));
    }

    PyObject* sendEvent (PyObject* self, PyObject* args, PyObject* kw)
    {
        static const char* names[] = { "space", "type", "data", "delay", nullptr };
        const char* space = nullptr;
        int type = 0;
        Py_buffer data {};
        double delay = 0.0;

        if (! PyArg_ParseTupleAndKeywords (args, kw, "si|y*d", const_cast<char**> (names), &space, &type, &data, &delay))
            return nullptr;

        PyObject* given = nullptr;

        if (type < 0 || type > UINT16_MAX)
            PyErr_SetString (PyExc_ValueError, "type is 0 to 65535");
        else if (data.len > (1 << 24))
            PyErr_SetString (PyExc_ValueError, "data is 16 MB at most");
        else if (auto* c = loadedChop (self))
        {
            if (c->host.sendEvent (space, (uint16_t) type, data.buf, (size_t) data.len, samples (*c, delay)))
                given = Py_NewRef (Py_None);
            else
                PyErr_Format (PyExc_KeyError, "The plugin has not asked for events of the kind '%s'", space);
        }

        if (data.obj != nullptr)
            PyBuffer_Release (&data);

        return given;
    }

    PyObject* saveState (PyObject* self, PyObject*)
    {
        auto* c = loadedChop (self);

        if (c == nullptr)
            return nullptr;

        std::vector<char> data;

        if (! c->host.saveState (data))
            return PyErr_Format (PyExc_RuntimeError, "The plugin gave no state");

        return PyBytes_FromStringAndSize (data.data(), (Py_ssize_t) data.size());
    }

    PyObject* loadState (PyObject* self, PyObject* args)
    {
        Py_buffer data {};

        if (! PyArg_ParseTuple (args, "y*", &data))
            return nullptr;

        auto* c = loadedChop (self);
        const std::vector<char> bytes (static_cast<const char*> (data.buf), static_cast<const char*> (data.buf) + data.len);
        PyBuffer_Release (&data);

        if (c == nullptr)
            return nullptr;

        c->valuesOther = c->host.loadState (bytes);
        return PyBool_FromLong (c->valuesOther);
    }

    PyObject* params (PyObject* self, PyObject*)
    {
        auto* c = loadedChop (self);

        if (c == nullptr)
            return nullptr;

        auto flag = [] (bool on) { return on ? Py_True : Py_False; };
        auto* list = PyList_New (0);

        for (auto& p : c->host.params())
        {
            // One that chooses from a list names its choices, unless there are very many
            auto* labels = Py_NewRef (Py_None);

            if ((p.flags & CLAP_PARAM_IS_ENUM) != 0 && p.max - p.min < 1000.0)
            {
                Py_SETREF (labels, PyList_New (0));

                for (double v = p.min; v <= p.max; v += 1.0)
                {
                    const auto text = c->host.paramText (p.id, v);
                    auto* s = PyUnicode_DecodeUTF8 (text.data(), (Py_ssize_t) text.size(), "replace");
                    PyList_Append (labels, s);
                    Py_DECREF (s);
                }
            }

            auto* d = Py_BuildValue ("{s:I,s:s,s:s,s:d,s:d,s:d,s:d,s:O,s:O,s:O,s:O,s:O,s:N}", "id", p.id, "name", p.name.c_str(), "module", p.module.c_str(),
                                     "min", p.min, "max", p.max, "default", p.def, "value", p.value,
                                     "modulatable", flag ((p.flags & CLAP_PARAM_IS_MODULATABLE) != 0),
                                     "perNote", flag ((p.flags & CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID) != 0),
                                     "readOnly", flag ((p.flags & CLAP_PARAM_IS_READONLY) != 0),
                                     "hidden", flag ((p.flags & CLAP_PARAM_IS_HIDDEN) != 0),
                                     "stepped", flag ((p.flags & CLAP_PARAM_IS_STEPPED) != 0), "labels", labels);

            if (d == nullptr || PyList_Append (list, d) != 0)
            {
                Py_XDECREF (d);
                Py_DECREF (list);
                return nullptr;
            }

            Py_DECREF (d);
        }

        return list;
    }

    PyObject* pluginInfo (PyObject* self, PyObject*)
    {
        auto* c = loadedChop (self);
        return c != nullptr ? Py_BuildValue ("{s:s,s:s,s:s}", "id", c->host.id().c_str(), "name", c->host.name().c_str(), "version", c->host.version().c_str()) : nullptr;
    }

    PyMethodDef methods[] = {
        { "noteOn", (PyCFunction) (void*) noteOn, METH_VARARGS | METH_KEYWORDS, "noteOn(key, velocity=1.0, channel=0, delay=0.0) -> noteId. delay is in seconds from the start of the next cook's audio." },
        { "noteOff", (PyCFunction) (void*) noteOff, METH_VARARGS | METH_KEYWORDS, "noteOff(noteId, delay=0.0) -> bool. False when no such note is held." },
        { "voiceOf", voiceOf, METH_O, "voiceOf(noteId) -> int or None. The note's Id in the Voices input. None for a note from noteOn(), or one that has ended." },
        { "panic", panic, METH_NOARGS, "panic(). Every note ends at once, without its release." },
        { "noteExpression", (PyCFunction) (void*) noteExpression, METH_VARARGS | METH_KEYWORDS, "noteExpression(noteId, expression, value, delay=0.0) -> bool. expression: volume, pan, tuning (semitones), vibrato, expression, brightness, pressure." },
        { "setParam", (PyCFunction) (void*) setParam, METH_VARARGS | METH_KEYWORDS, "setParam(name, value, delay=0.0). name: the parameter's name, or its id. In the parameter's own range, as params() gives it." },
        { "paramMod", (PyCFunction) (void*) paramMod, METH_VARARGS | METH_KEYWORDS, "paramMod(name, amount, noteId=None, delay=0.0) -> bool. Adds amount to the parameter and leaves the parameter where it is; 0 takes it away. With a noteId it is for that note alone, also while it fades. False when the note has ended." },
        { "sendEvent", (PyCFunction) (void*) sendEvent, METH_VARARGS | METH_KEYWORDS, "sendEvent(space, type, data=b'', delay=0.0). An event of the plugin's own kind, to the plugin. What goes into data is for the plugin's maker to say. KeyError when the plugin has not asked the host for that space." },
        { "saveState", saveState, METH_NOARGS, "saveState() -> bytes. Everything the plugin is, for loadState()." },
        { "loadState", loadState, METH_VARARGS, "loadState(bytes) -> bool. False when the plugin would not take it." },
        { "params", params, METH_NOARGS, "params() -> list of dicts: id, name, module, min, max, default, value, modulatable, perNote, readOnly, hidden, stepped, labels." },
        { "pluginInfo", pluginInfo, METH_NOARGS, "pluginInfo() -> dict: id, name, version." },
        { nullptr, nullptr, 0, nullptr } };

    const char* callbacks =
        "# Callbacks of the CLAP Host CHOP.\n"
        "\n"
        "def onLoad(op, restored):\n"
        "	# A plugin has loaded, and has not made a sound yet: the place for setParam() and loadState().\n"
        "	#\n"
        "	# restored - True after a reload that gave the plugin its state back\n"
        "	return\n"
        "\n"
        "def onNoteEnd(op, noteId, key, channel, seconds, voice):\n"
        "	# A note has stopped sounding, its release included. Also called for notes cut off by a reload.\n"
        "	#\n"
        "	# noteId - what noteOn() gave\n"
        "	# seconds - where in this cook's audio it ended\n"
        "	# voice - its Id in the Voices input, or None for a note from noteOn()\n"
        "	return\n"
        "\n"
        "def onNoteOut(op, on, noteId, key, velocity, channel, seconds):\n"
        "	# The plugin plays a note itself, such as an arpeggiator's. Each comes twice: when it goes on, and when it goes off.\n"
        "	#\n"
        "	# on - True or False\n"
        "	# noteId - the plugin's own number for it, or None. Not one from noteOn()\n"
        "	# seconds - where in this cook's audio it happened\n"
        "	return\n"
        "\n"
        "def onCustomEvent(op, space, type, data, seconds):\n"
        "	# The plugin has sent an event of its own. What is in it is for the plugin's maker to say.\n"
        "	#\n"
        "	# space - the name of the kind of events, such as 'com.example.plugin'\n"
        "	# type - the event's number in that space\n"
        "	# data - bytes, for struct.unpack()\n"
        "	# seconds - where in this cook's audio it happened\n"
        "	return\n"
        "\n"
        "def onParamValue(op, paramId, name, value, seconds):\n"
        "	# The plugin has moved a parameter, such as a knob turned in its window. Not called for setParam().\n"
        "	return\n"
        "\n"
        "def onParamsChanged(op):\n"
        "	# Any of the parameters may be others now, or have other values: after loadState(), or a preset chosen in the\n"
        "	# plugin's window. params() has them.\n"
        "	return\n";
}

extern "C"
{
    DLLEXPORT void FillCHOPPluginInfo (CHOP_PluginInfo* info)
    {
        if (! info->setAPIVersion (CHOPCPlusPlusAPIVersion))
            return;

        auto& op = info->customOPInfo;
        op.opType->setString ("Claphost");
        op.opLabel->setString ("CLAP Host");
        op.opIcon->setString ("CLP");
        op.authorName->setString ("Function Store");
        op.minInputs = 0;
        op.maxInputs = 3;
        op.pythonVersion->setString (PY_VERSION);
        op.pythonMethods = methods;
        op.pythonCallbacksDAT = callbacks;
    }

    DLLEXPORT CHOP_CPlusPlusBase* CreateCHOPInstance (const OP_NodeInfo* info) { return new ClapCHOP (info); }
    DLLEXPORT void DestroyCHOPInstance (CHOP_CPlusPlusBase* instance)          { delete static_cast<ClapCHOP*> (instance); }
}
