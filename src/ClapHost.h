// A small CLAP host: loads one plugin, gives it events and audio, keeps its state. Knows nothing of TouchDesigner.
//
// Every call comes from one thread, the program's main thread. process() counts as CLAP's audio thread
// while it runs, which CLAP allows: a host may mark any thread, the main one included, as the audio thread.
#pragma once

#include <clap/clap.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class ClapModule;
class PluginWindow;

class ClapHost
{
public:
    struct Param
    {
        clap_id id = 0;
        std::string name, module;
        double min = 0.0, max = 1.0, def = 0.0, value = 0.0;
        uint32_t flags = 0;
    };

    struct Stats
    {
        int64_t blocks = 0, samples = 0;
        int64_t noteEnds = 0, notesOut = 0, paramsOut = 0, customOut = 0, otherOut = 0; // events the plugin sent
    };

    // A note the plugin has finished with, `offset` samples after the start of the process() it happened in
    struct NoteEnd { int32_t id; int16_t key, channel; int64_t offset; std::optional<int> voice; };

    // A note the plugin plays itself, for whoever listens. Each that goes on goes off once, also when the plugin stops before
    // it said so. id: the plugin's own number for it, -1 if it gave none
    struct NoteOut { bool on; int32_t id; int16_t key, channel; double velocity; int64_t offset; };

    // An event of the plugin's own, in a space it asked for by name. data is what comes after CLAP's header
    struct CustomEvent { std::string space; uint16_t type; std::vector<char> data; int64_t offset; };

    // A parameter the plugin has moved by itself, such as a knob turned in its window
    struct ParamChange { clap_id id; double value; int64_t offset; };

    // Where the music is at the start of a process(), for plugins that keep to a tempo. A beat is a quarter note
    struct Transport
    {
        bool playing = true;
        double tempo = 120.0;
        int numerator = 4, denominator = 4;
        double seconds = 0.0, beats = 0.0;
    };

    static constexpr uint32_t kMaxBlock = 512;

    ClapHost();
    ~ClapHost();
    ClapHost (const ClapHost&) = delete;
    ClapHost& operator= (const ClapHost&) = delete;

    // shadow: load a copy, so that a build can replace the file while it is in use
    bool load (const std::wstring& path, uint32_t index, bool shadow, double sampleRate, std::string& error);
    void unload();
    bool isLoaded() const { return plugin != nullptr; }

    bool setSampleRate (double sampleRate, std::string& error);

    // What a plugin asked to have done on the main thread. Call it once a cook.
    void idle();

    std::string id() const, name() const, version() const;
    uint32_t numInputs() const, numOutputs() const; // channels, all ports together
    uint32_t latency() const;

    // transport null: the plugin is told nothing of a tempo
    void process (const float* const* in, uint32_t numIn, float* const* out, uint32_t numOut, uint32_t numSamples,
                  const Transport* transport = nullptr);

    // Events, `delay` samples after the start of the next process(). Those at the same sample keep the order
    // they were given in, so a note's expressions follow its note-on.
    // noteOn gives the note's id. voice is the caller's own number for it, which comes back when it ends
    int32_t noteOn (int key, double velocity, int channel, int64_t delay, std::optional<int> voice = {});
    bool noteOff (int32_t noteId, int64_t delay);                                   // false: no such note
    bool noteExpression (int32_t noteId, int32_t expression, double value, int64_t delay);
    void panic();                                                                   // every note ends at once
    void setParam (clap_id id, double value, int64_t delay);

    // An event of the plugin's own, to the plugin. data is what comes after CLAP's header. false: it has not asked for this space
    bool sendEvent (const std::string& space, uint16_t type, const void* data, size_t size, int64_t delay);

    // Added to the parameter, which stays where it is. noteId -1: for every note. Otherwise for that note alone,
    // which can still be steered after its note-off, for as long as it sounds
    bool paramMod (clap_id id, double amount, int32_t noteId, int64_t delay);

    // The notes that stopped sounding since this was last called. A note still there when the plugin stops counts too
    std::vector<NoteEnd> takeNoteEnds();
    std::vector<NoteOut> takeNotesOut();         // those played since this was last called
    std::vector<CustomEvent> takeCustomEvents(); // those sent since this was last called
    std::vector<ParamChange> takeParamChanges(); // the same, the last of each parameter. Read-only ones are not among them

    // True once after the parameters have become others, or have other values, without the plugin saying which
    bool takeParamsChanged() { return std::exchange (paramsOther, false); }

    int notesSounding() const { return (int) notes.size(); }
    bool isSounding (int32_t noteId) { return findNote (noteId) != nullptr; }

    // The caller's own number for a note, as given to noteOn. Nothing if it has none, or has ended
    std::optional<int> voiceOf (int32_t noteId) { const auto* n = findNote (noteId); return n != nullptr ? n->voice : std::nullopt; }

    // Another number each time the plugin starts: after loading, and when it was stopped. Notes and modulation are gone then
    int64_t generation() const { return starts; }

    std::vector<Param> params() const;
    double paramValue (clap_id id) const;
    std::string paramText (clap_id id, double value) const; // how the plugin writes it. Empty: it does not say

    // The same without their values, and without asking the plugin again
    const std::vector<Param>& knownParams();

    // What the plugin shows and nobody may set: a meter, an LFO. Their values are current after each process()
    const std::vector<Param>& readOnlyParams();

    bool saveState (std::vector<char>& out) const;
    bool loadState (const std::vector<char>& in);

    // The plugin's window. owner is an HWND, or null. A window that is open already comes to the front.
    bool openWindow (void* owner, std::string& error);
    void closeWindow();
    void* windowHandle() const; // null: not open

    const Stats& stats() const { return counted; }

private:
    union AnyEvent
    {
        clap_event_header_t header;
        clap_event_note_t note;
        clap_event_note_expression_t expression;
        clap_event_param_value_t param;
        clap_event_param_mod_t mod;
    };

    // own: an event of the plugin's own, header and all, in eights of bytes as it has to be aligned. event then has its header only
    struct Queued
    {
        int64_t at;
        AnyEvent event;
        std::vector<uint64_t> own;
        clap_event_header_t& header() { return own.empty() ? event.header : *reinterpret_cast<clap_event_header_t*> (own.data()); }
    };

    struct Note { int32_t id; int16_t key, channel; bool released; std::optional<int> voice; };
    struct Port { std::vector<std::vector<float>> data; std::vector<float*> pointers; };

    void push (const AnyEvent& e, int64_t delay, std::vector<uint64_t> own = {});
    bool activate (std::string& error);
    void deactivate();
    void dropQueuedNotes(); // those that have not started yet never do
    Note* findNote (int32_t id);
    void customEvent (const clap_event_header_t& e, int64_t offset);
    void paramMoved (const clap_event_param_value_t& e, int64_t offset);
    void noteEnded (const clap_event_note_t& e, int64_t offset);
    void noteOutOn (const NoteOut& n);
    void noteOutOff (const NoteOut& n); // -1 for its id, key or channel: any
    void midiOut (const clap_event_midi_t& e, int64_t offset);
    void makePorts (bool isInput, std::vector<Port>& ports, std::vector<clap_audio_buffer_t>& buffers);

    static const void* CLAP_ABI getExtension (const clap_host_t*, const char* id);
    static ClapHost& self (const clap_host_t* h) { return *static_cast<ClapHost*> (h->host_data); }

    clap_host_t host {};
    std::shared_ptr<ClapModule> module;
    const clap_plugin_t* plugin = nullptr;
    const clap_plugin_params_t* paramsExt = nullptr;
    const clap_plugin_state_t* stateExt = nullptr;

    unsigned long mainThread = 0;
    bool active = false, processing = false, inProcess = false;
    std::unique_ptr<PluginWindow> window;
    long windowPlace[2] {};
    bool windowPlaced = false; // it opens again where it was
    bool wantsCallback = false, wantsRestart = false;
    double rate = 48000.0;
    int64_t position = 0;
    int32_t nextNoteId = 0;
    int64_t starts = 0;

    std::vector<Queued> queue;   // sorted by time
    std::vector<Queued> block;   // those of the block being processed
    std::vector<Note> notes;     // until the plugin says they have ended
    std::vector<NoteEnd> ended;
    std::vector<NoteOut> notesOut, heldOut; // heldOut: those on now
    std::vector<std::string> spaces; // the event spaces plugins asked for: the first is number 1, as 0 is CLAP's own
    std::vector<CustomEvent> custom;
    std::vector<Port> inPorts, outPorts;
    std::vector<ParamChange> moved;
    std::vector<Param> known, readOnly;
    bool paramsKnown = false; // until the plugin says that its parameters are others
    bool paramsOther = false;
    std::vector<clap_audio_buffer_t> inBuffers, outBuffers;
    Stats counted;
};
