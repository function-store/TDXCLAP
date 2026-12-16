// Swarm: a small CLAP instrument that shows what CLAP has and MIDI has not. One file, and nothing but CLAP's headers.
//
//  - Every note is a voice with an id. Pitch, Pan, Brightness and Level can be modulated for one voice alone.
//  - Modulation is added to a parameter and leaves the parameter where it is.
//  - A voice tells the host when it has stopped sounding, its release included (CLAP_EVENT_NOTE_END).
//  - Two voices that come into tune with each other are reported, in an event of Swarm's own: see InTuneEvent.
//  - It has voices the host never asked for: short grains that scatter from each note. One event in each block tells
//    the host about all of them: see GrainRow. Each is sent as a note too, for another instrument to play.
//  - The host can have grains of its own played, any number in one event: see PlayRow.
//  - One slow oscillator (LFO) moves the low-pass filter of every voice. The read-only parameter Filter LFO says where it is.
//    It runs free, or keeps to the host's beat.
//
// Its window shows each voice as a spark: across is its pan, up its pitch, size its level, colour its brightness.
#include <clap/clap.h>

#define NOMINMAX
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

namespace
{
    constexpr int kVoices = 256, kGrains = 128;
    constexpr double kTwoPi = 6.283185307179586;

    enum ParamIndex { Pitch, Pan, Brightness, Level, Attack, Release, LfoRate, LfoDepth, GrainRate, GrainSize, GrainSpread, LfoSync, kParams };
    constexpr int kVoiceParams = 4; // the first four can be modulated, one voice at a time too

    struct ParamSpec { const char* name; double min, max, def; const char* unit; };

    // A parameter's id is its place here plus 1
    constexpr ParamSpec kSpecs[kParams] = {
        { "Pitch", -24.0, 24.0, 0.0, "st" }, { "Pan", -1.0, 1.0, 0.0, "" },        { "Brightness", 0.0, 1.0, 0.45, "" },
        { "Level", 0.0, 1.0, 0.7, "" },      { "Attack", 0.001, 2.0, 0.005, "s" }, { "Release", 0.01, 8.0, 0.4, "s" },
        { "Filter LFO Rate", 0.05, 8.0, 0.4, "Hz" }, { "Filter LFO Depth", 0.0, 4.0, 0.0, "oct" },
        { "Grains", 0.0, 20.0, 0.0, "/s" },  { "Grain Size", 0.02, 2.0, 0.35, "s" },   { "Grain Spread", 0.0, 1.0, 0.5, "" },
        { "Filter LFO Sync", 0.0, 6.0, 0.0, "" } };

    // Filter LFO Sync: how long one turn of the LFO is. Off: as Filter LFO Rate says
    struct Length { const char* name; double bars, beats; }; // a beat is a quarter note
    constexpr Length kLengths[] = { { "Off", 0, 0 }, { "4 bars", 4, 0 }, { "2 bars", 2, 0 }, { "1 bar", 1, 0 }, { "1/2", 0, 2 }, { "1/4", 0, 1 }, { "1/8", 0, 0.5 } };

    constexpr double kFilterOctaves = 7.5; // the low-pass filter's reach, from Brightness 0 to 1

    // Swarm's own event: two voices have come into tune by bending, and stayed there for a moment. Once, until they have
    // been apart again. The host gives the space its number, asked for by this name (clap.event-registry). A host that
    // does not know the extension gets no such events
    constexpr const char* kSpace = "com.function-store.tdxclap.swarm";
    constexpr uint16_t kInTune = 0;

    struct InTuneEvent
    {
        clap_event_header_t header;
        int32_t lower, higher; // the notes' ids
        float interval;        // 0 a unison, 7 a fifth, 12 an octave
        float strength;        // the level of the quieter of the two, 0 to 1
    };

    // Swarm's other event: every grain that sounds, as it is at the block's end. One in each block that has any, and an
    // empty one when the last has gone. The rows follow the header, as many as fit the event's size
    constexpr uint16_t kGrainTable = 1;

    struct GrainRow
    {
        int32_t id;    // its own, and not used again
        float pitch;   // as a MIDI key, with its fraction
        float pan;     // -1 left, 1 right
        float level;   // 0 to 1, its fade in and out included
        float age;     // 0 to 1 of its life
    };

    // And one the host may send: play these grains. The rows follow the header, as many as fit the event's size. They start
    // at the event's time. Where there is no room for another grain, the rest are not played
    constexpr uint16_t kPlayGrains = 2;

    struct PlayRow
    {
        float pitch; // as a MIDI key, with its fraction
        float pan;   // -1 left, 1 right
        float level; // 0 to 1
        float size;  // seconds, in the range of Grain Size
    };

    struct Grain
    {
        bool on = false;
        bool told = false;           // has its note gone out?
        int32_t id = 0, parent = -1; // parent: the id of the note it comes from
        int wait = 0;                // samples until it starts
        double pitch = 60.0, pan = 0.0, drift = 0.0, strength = 0.0, gain = 0.0, phase = 0.0, age = 0.0, step = 0.0;

        double window() const { const double s = std::sin (0.5 * kTwoPi * age); return s * s; }
    };

    constexpr double kNear = 0.1, kApart = 0.3; // semitones
    constexpr double kHold = 0.06;              // seconds
    constexpr double kAudible = 0.08;           // a voice below this level is in tune with nobody

    // Read-only: how far the LFO has moved the filter, in octaves. Not among the parameters above, as it is neither set nor saved
    constexpr clap_id kLfoId = 1000;

    double normalised (int i, double v) { return (v - kSpecs[i].min) / (kSpecs[i].max - kSpecs[i].min); }

    struct Voice
    {
        bool on = false, released = false, fresh = true;
        int32_t id = -1;
        int16_t port = 0, channel = 0, key = 60;
        uint64_t age = 0;
        bool met = false; // has it been compared with the others?
        double velocity = 1.0;
        std::array<double, kVoiceParams> mod {};          // what the host adds for this voice alone
        double volume = 1.0, panning = 0.0, tuning = 0.0; // its note expressions

        double phase = 0.0, envelope = 0.0, low = 0.0, band = 0.0;
        std::array<double, kVoiceParams> now {}; // the values in use, on their way to those asked for
    };

    // What the window shows of a voice. Written by the audio thread, read by the window's
    struct Seen
    {
        std::atomic<float> size { 0.0f }, height { 0.5f };          // height: its pitch, the key included
        std::array<std::atomic<float>, kVoiceParams> value {};      // where it is on each slider, 0 to 1
    };

    const wchar_t* const kClass = L"TDXCLAPSwarm";
    constexpr int kWidth = 480, kHeight = 452, kField = 252; // at 96 dpi
    int windowsOpen = 0;

    HINSTANCE thisModule()
    {
        HMODULE m = nullptr;
        GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR> (&thisModule), &m);
        return m;
    }
}

//==============================================================================
class Swarm
{
public:
    explicit Swarm (const clap_host_t* h) : host (h)
    {
        for (int i = 0; i < kParams; ++i)
            values[i] = kSpecs[i].def;

        ended.reserve (4 * kVoices + 4 * kGrains);
    }

    ~Swarm() { closeGui(); }

    const clap_plugin_t* start();

    //==========================================================================
    // Sound
    void reset()
    {
        for (auto& v : voices) v.on = false;
        for (auto& s : seen) s.size = 0.0f;
        for (auto& g : grains) g.on = false;
        hostMod.fill (0.0);
        lfoPhase = 0.0;
        lfoNow = 0.0;
        ended.clear();
    }

    clap_process_status process (const clap_process_t* p)
    {
        sendGuiChanges (p->out_events);

        const uint32_t events = p->in_events->size (p->in_events);
        uint32_t at = 0, next = 0;

        while (at < p->frames_count || next < events)
        {
            uint32_t until = p->frames_count;

            // Every event of this sample first, then the sound up to the next one: a new voice starts with all it was given
            for (; next < events; ++next)
            {
                const auto* e = p->in_events->get (p->in_events, next);

                if (e->time > at && at < p->frames_count)
                {
                    until = std::min (e->time, p->frames_count);
                    break;
                }

                handle (e);
            }

            if (p->audio_outputs_count > 0 && until > at)
            {
                keepTime (p->transport, at);
                render (p->audio_outputs[0].data32, at, until);
            }

            at = until;
        }

        if (p->audio_outputs_count > 0)
            renderGrains (p->audio_outputs[0].data32, p->frames_count);

        scatter (p->frames_count);
        sendEnded (p->out_events);

        if (p->frames_count > 0)
        {
            sendLfo (p->out_events, p->frames_count - 1);
            sendInTune (p->out_events, p->frames_count);
            sendGrains (p->out_events, p->frames_count - 1);
        }

        show();
        return CLAP_PROCESS_CONTINUE;
    }

    void handle (const clap_event_header_t* e)
    {
        if (e->space_id != CLAP_CORE_EVENT_SPACE_ID)
        {
            if (e->space_id == space && e->type == kPlayGrains)
                playGrains (*e);

            return;
        }

        switch (e->type)
        {
            case CLAP_EVENT_NOTE_ON:
                startVoice (*reinterpret_cast<const clap_event_note_t*> (e));
                break;

            case CLAP_EVENT_NOTE_OFF:
            case CLAP_EVENT_NOTE_CHOKE:
            {
                const auto& n = *reinterpret_cast<const clap_event_note_t*> (e);

                for (auto& v : voices)
                    if (matches (v, n.note_id, n.port_index, n.channel, n.key))
                    {
                        if (e->type == CLAP_EVENT_NOTE_OFF) { v.released = true; continue; }

                        endVoice (v, e->time);

                        for (auto& g : grains)
                            if (g.on && g.parent == v.id)
                                endGrain (g, e->time);
                    }

                break;
            }

            case CLAP_EVENT_NOTE_EXPRESSION:
            {
                const auto& x = *reinterpret_cast<const clap_event_note_expression_t*> (e);

                for (auto& v : voices)
                    if (matches (v, x.note_id, x.port_index, x.channel, x.key))
                    {
                        if (x.expression_id == CLAP_NOTE_EXPRESSION_VOLUME)      v.volume = std::clamp (x.value, 0.0, 4.0);
                        else if (x.expression_id == CLAP_NOTE_EXPRESSION_PAN)    v.panning = 2.0 * x.value - 1.0;
                        else if (x.expression_id == CLAP_NOTE_EXPRESSION_TUNING) v.tuning = x.value;
                    }

                break;
            }

            case CLAP_EVENT_PARAM_VALUE:
            {
                const auto& x = *reinterpret_cast<const clap_event_param_value_t*> (e);
                const int i = (int) x.param_id - 1;

                if (i >= 0 && i < kParams && x.note_id < 0 && x.key < 0 && x.channel < 0)
                    values[i] = stepped (i, std::clamp (x.value, kSpecs[i].min, kSpecs[i].max));

                break;
            }

            case CLAP_EVENT_PARAM_MOD:
            {
                const auto& x = *reinterpret_cast<const clap_event_param_mod_t*> (e);
                const int i = (int) x.param_id - 1;

                if (i < 0 || i >= kVoiceParams)
                    break;

                if (x.note_id < 0 && x.key < 0 && x.channel < 0)
                    hostMod[i] = x.amount;
                else
                    for (auto& v : voices)
                        if (matches (v, x.note_id, x.port_index, x.channel, x.key))
                            v.mod[i] = x.amount;

                break;
            }
        }
    }

    // Events out have to be in the order of their time, and voices end in any order
    void sendEnded (const clap_output_events_t* out)
    {
        std::sort (ended.begin(), ended.end(), [] (auto& a, auto& b) { return a.header.time < b.header.time; });
        for (auto& e : ended) out->try_push (out, &e.header);
        ended.clear();
    }

    void findSpace()
    {
        space = UINT16_MAX;

        if (const auto* r = static_cast<const clap_host_event_registry_t*> (host->get_extension (host, CLAP_EXT_EVENT_REGISTRY)))
            if (! r->query (host, kSpace, &space))
                space = UINT16_MAX;
    }

    static double sounding (const Voice& v) { return v.key + v.now[Pitch]; }
    static double loudness (const Voice& v) { return std::min (1.0, v.envelope * v.velocity * v.volume); }

    // How far two voices are from the nearest of the intervals that count
    static double outOfTune (const Voice& a, const Voice& b, double& interval)
    {
        const double apart = std::abs (sounding (a) - sounding (b));
        interval = apart < 3.5 ? 0.0 : apart < 9.5 ? 7.0 : 12.0;
        return std::abs (apart - interval);
    }

    // Every pair of voices, once a block
    void sendInTune (const clap_output_events_t* out, uint32_t frames)
    {
        if (space == UINT16_MAX)
            return;

        int on[kVoices], count = 0;

        for (int i = 0; i < kVoices; ++i)
            if (voices[i].on) on[count++] = i;

        for (int n = 1; n < count; ++n)
            for (int m = 0; m < n; ++m)
            {
                auto& a = voices[on[n]];
                auto& b = voices[on[m]];
                auto& held = inTune[on[n]][on[m]];
                double interval = 0.0;
                const double off = outOfTune (a, b, interval);

                if (! a.met || ! b.met)
                    held = off < kApart ? kTold : 0.0f; // in tune from the start, as two notes of one key are: no news
                else if (off > kApart)
                    held = 0.0f;
                else if (held != kTold)
                {
                    const double level = std::min (loudness (a), loudness (b));
                    held = off < kNear && level > kAudible ? held + (float) (frames / rate) : 0.0f;

                    if (held < kHold)
                        continue;

                    held = kTold;
                    const bool aLower = sounding (a) < sounding (b);
                    const InTuneEvent e { { sizeof (e), frames - 1, space, kInTune, 0 }, aLower ? a.id : b.id, aLower ? b.id : a.id, (float) interval, (float) level };
                    out->try_push (out, &e.header);
                }
            }

        for (int n = 0; n < count; ++n)
            voices[on[n]].met = true;
    }

    void sendGrains (const clap_output_events_t* out, uint32_t time)
    {
        struct { clap_event_header_t header; GrainRow rows[kGrains]; } e;
        int count = 0;

        for (auto& g : grains)
            if (g.on && g.wait <= 0)
                e.rows[count++] = { g.id, (float) g.pitch, (float) g.pan, (float) (g.strength * g.window()), (float) g.age };

        if (space == UINT16_MAX || (count == 0 && ! std::exchange (grainsTold, false)))
            return;

        grainsTold = count > 0;
        e.header = { (uint32_t) (sizeof (e.header) + count * sizeof (GrainRow)), time, space, kGrainTable, CLAP_EVENT_DONT_RECORD };
        out->try_push (out, &e.header);
    }

    double lfo() const { return lfoNow; }

    // The LFO's speed, and with a beat to keep to, its place `at` samples into the block. With the host standing still it runs on
    void keepTime (const clap_event_transport_t* t, uint32_t at)
    {
        const auto& length = kLengths[(int) values[LfoSync]];
        const bool timed = t != nullptr && (t->flags & CLAP_TRANSPORT_HAS_TEMPO) != 0 && t->tempo > 0.0;
        double beats = length.beats;

        if (length.bars > 0.0)
            beats = length.bars * (timed && (t->flags & CLAP_TRANSPORT_HAS_TIME_SIGNATURE) != 0 && t->tsig_denom > 0 ? 4.0 * t->tsig_num / t->tsig_denom : 4.0);

        if (! timed || beats <= 0.0)
        {
            lfoHz = values[LfoRate];
            return;
        }

        lfoHz = t->tempo / 60.0 / beats;

        if ((t->flags & CLAP_TRANSPORT_IS_PLAYING) != 0 && (t->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) != 0)
        {
            const double turns = (double) t->song_pos_beats / (double) CLAP_BEATTIME_FACTOR / beats + at / rate * lfoHz;
            lfoPhase = turns - std::floor (turns);
        }
    }

    // The read-only parameter, once a block. Sent last, at the block's last sample, so that it keeps to the order of time
    void sendLfo (const clap_output_events_t* out, uint32_t time)
    {
        const double now = values[LfoDepth] * std::sin (kTwoPi * lfoPhase);

        if (lfoNow.exchange (now) == now)
            return;

        const clap_event_param_value_t e { { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, CLAP_EVENT_DONT_RECORD }, kLfoId, nullptr, -1, -1, -1, -1, now };
        out->try_push (out, &e.header);
    }

    //==========================================================================
    // Parameters and state
    double value (int i) const { return values[i]; }

    void sendGuiChanges (const clap_output_events_t* out)
    {
        for (int i = 0; i < kParams; ++i)
            if (changedByGui[i].exchange (false))
            {
                const clap_event_param_value_t e { { sizeof (e), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, CLAP_EVENT_IS_LIVE },
                                                   (clap_id) (i + 1), nullptr, -1, -1, -1, -1, values[i] };
                out->try_push (out, &e.header);
            }
    }

    struct Saved { char what[8]; uint32_t version, count; double values[kParams]; };

    bool save (const clap_ostream_t* s) const
    {
        Saved d { "Swarm", 1, kParams, {} };
        for (int i = 0; i < kParams; ++i) d.values[i] = values[i];

        for (size_t at = 0; at < sizeof (d);)
        {
            const auto n = s->write (s, reinterpret_cast<const char*> (&d) + at, sizeof (d) - at);
            if (n <= 0) return false;
            at += (size_t) n;
        }

        return true;
    }

    bool load (const clap_istream_t* s)
    {
        Saved d {};
        size_t size = 0;

        while (size < sizeof (d))
        {
            const auto n = s->read (s, reinterpret_cast<char*> (&d) + size, sizeof (d) - size);
            if (n < 0) return false;
            if (n == 0) break;
            size += (size_t) n;
        }

        // One from before there was an LFO has fewer parameters, and the rest start where they are by default
        const size_t head = offsetof (Saved, values);

        if (size < head || std::memcmp (d.what, "Swarm", 6) != 0 || d.version != 1 || d.count > kParams || size < head + d.count * sizeof (double))
            return false;

        for (int i = (int) d.count; i < kParams; ++i)
            d.values[i] = kSpecs[i].def;

        for (int i = 0; i < kParams; ++i)
            if (std::isfinite (d.values[i])) values[i] = stepped (i, std::clamp (d.values[i], kSpecs[i].min, kSpecs[i].max));

        return true;
    }

    //==========================================================================
    // Window
    bool openGui (HWND parent)
    {
        if (window != nullptr)
            return false;

        if (windowsOpen++ == 0)
        {
            WNDCLASSEXW c {};
            c.cbSize = sizeof (c);
            c.style = CS_DBLCLKS;
            c.lpfnWndProc = procedure;
            c.hInstance = thisModule();
            c.hCursor = LoadCursorW (nullptr, IDC_ARROW);
            c.lpszClassName = kClass;
            RegisterClassExW (&c);
        }

        window = CreateWindowExW (0, kClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, (int) width, (int) height, parent, nullptr, thisModule(), this);

        if (window == nullptr)
        {
            if (--windowsOpen == 0) UnregisterClassW (kClass, thisModule());
            return false;
        }

        SetTimer (window, 1, 16, nullptr);
        return true;
    }

    void closeGui()
    {
        if (window == nullptr)
            return;

        DestroyWindow (window);
        window = nullptr;

        if (--windowsOpen == 0)
            UnregisterClassW (kClass, thisModule()); // it must not outlive this file's code
    }

    void resize (uint32_t w, uint32_t h)
    {
        width = w;
        height = h;
        if (window != nullptr) SetWindowPos (window, nullptr, 0, 0, (int) w, (int) h, SWP_NOMOVE | SWP_NOZORDER);
    }

    uint32_t width = kWidth, height = kHeight;
    HWND window = nullptr;
    const clap_host_t* host;
    double rate = 48000.0;

private:
    static bool matches (const Voice& v, int32_t id, int16_t port, int16_t channel, int16_t key)
    {
        return v.on && (id < 0 || id == v.id) && (port < 0 || port == v.port) && (channel < 0 || channel == v.channel) && (key < 0 || key == v.key);
    }

    void startVoice (const clap_event_note_t& n)
    {
        // A free voice, or else the oldest of those let go, or else the oldest
        auto* best = &voices[0];
        auto rank = [] (const Voice& v) { return ! v.on ? 0 : v.released ? 1 : 2; };

        for (auto& v : voices)
            if (rank (v) < rank (*best) || (rank (v) == rank (*best) && v.age < best->age))
                best = &v;

        if (best->on)
            endVoice (*best, n.header.time);

        *best = Voice {};
        best->on = true;
        best->id = n.note_id;
        best->port = n.port_index;
        best->channel = n.channel;
        best->key = n.key;
        best->velocity = n.velocity;
        best->age = ++ages;
    }

    void endVoice (Voice& v, uint32_t time)
    {
        v.on = false;
        ended.push_back ({ { sizeof (clap_event_note_t), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_END, 0 }, v.id, v.port, v.channel, v.key, 0.0 });
    }

    // The parameter, what the host adds for everyone, and what it adds for this voice
    double wanted (const Voice& v, int i) const
    {
        double x = values[i] + hostMod[i] + v.mod[i];
        if (i == Pitch) return std::clamp (x + v.tuning, -120.0, 120.0); // further than the knob goes
        if (i == Pan)   x += v.panning;
        return std::clamp (x, kSpecs[i].min, kSpecs[i].max);
    }

    void render (float* const* out, uint32_t from, uint32_t to)
    {
        std::fill (out[0] + from, out[0] + to, 0.0f);
        std::fill (out[1] + from, out[1] + to, 0.0f);

        const double attack = 1.0 / (values[Attack] * rate);
        const double release = std::pow (0.001, 1.0 / (values[Release] * rate)); // Release is the time to -60 dB
        const double follow = 1.0 - std::exp (-1.0 / (0.004 * rate));
        const double lfoStep = lfoHz / rate, lfoDepth = values[LfoDepth]; // the same for every voice
        constexpr uint32_t step = 16; // samples from one pitch, filter and gain to the next

        for (auto& v : voices)
        {
            if (! v.on)
                continue;

            std::array<double, kVoiceParams> goal;
            for (int i = 0; i < kVoiceParams; ++i) goal[i] = wanted (v, i);

            if (std::exchange (v.fresh, false))
                v.now = goal; // what came with the note holds from its first sample

            double increment = 0.0, f = 0.0, left = 0.0, right = 0.0;

            for (uint32_t s = from; s < to; ++s)
            {
                for (int i = 0; i < kVoiceParams; ++i)
                    v.now[i] += follow * (goal[i] - v.now[i]);

                if ((s - from) % step == 0)
                {
                    const double hz = 440.0 * std::pow (2.0, (v.key - 69 + v.now[Pitch]) / 12.0);
                    increment = std::min (0.45, hz / rate);
                    const double octaves = lfoDepth * std::sin (kTwoPi * (lfoPhase + (s - from) * lfoStep));
                    const double cutoff = std::min (0.15 * rate, 80.0 * std::pow (2.0, std::max (-2.0, v.now[Brightness] * kFilterOctaves + octaves)));
                    f = 2.0 * std::sin (0.5 * kTwoPi * cutoff / rate);
                    const double gain = 0.2 * v.velocity * v.volume * v.now[Level] * v.now[Level];
                    const double angle = 0.125 * kTwoPi * (v.now[Pan] + 1.0);
                    left = gain * std::cos (angle);
                    right = gain * std::sin (angle);
                }

                // A saw with its corner rounded off, through a low-pass filter
                double x = 2.0 * v.phase - 1.0;
                if (v.phase < increment)            { const double t = v.phase / increment; x -= t + t - t * t - 1.0; }
                else if (v.phase > 1.0 - increment) { const double t = (v.phase - 1.0) / increment; x -= t * t + t + t + 1.0; }
                v.phase += increment;
                if (v.phase >= 1.0) v.phase -= 1.0;

                v.low += f * v.band;
                v.band += f * (x - v.low - 0.9 * v.band);

                if (! v.released)
                    v.envelope = std::min (1.0, v.envelope + attack);
                else if ((v.envelope *= release) < 0.001)
                {
                    endVoice (v, s);
                    break;
                }

                out[0][s] += (float) (v.low * v.envelope * left);
                out[1][s] += (float) (v.low * v.envelope * right);
            }
        }

        lfoPhase += (to - from) * lfoStep;
        lfoPhase -= std::floor (lfoPhase);
    }

    double random() // 0 to 1
    {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return (double) (seed >> 11) / 9007199254740992.0;
    }

    // New grains for the next block, from the voices as they are now: on the note, or a fifth or octave above it
    void scatter (uint32_t frames)
    {
        static constexpr double above[] = { 0.0, 7.0, 12.0, 19.0, 24.0 };
        const double chance = values[GrainRate] * frames / rate, spread = values[GrainSpread];

        for (int n = 0, next = 0; chance > 0.0 && n < kVoices; ++n)
        {
            const auto& v = voices[n];

            if (! v.on || v.envelope < 0.02 || random() >= chance)
                continue;

            while (next < kGrains && grains[next].on) ++next;

            if (next == kGrains)
                return; // none free: this one is not played

            Grain g;
            g.on = true;
            g.id = ++grainIds;
            g.parent = v.id;
            g.wait = (int) (random() * frames);
            g.pitch = v.key + v.now[Pitch] + above[(int) (random() * 5.0)];
            g.pan = std::clamp (v.now[Pan] + spread * (random() - 0.5), -1.0, 1.0);
            g.drift = spread * (2.0 * random() - 1.0);
            g.strength = loudness (v);
            g.gain = 0.12 * g.strength * v.now[Level] * v.now[Level];
            g.step = 1.0 / (values[GrainSize] * rate);
            grains[next] = g;
        }
    }

    // Each a sine under a smooth window, on its way to one side
    void playGrains (const clap_event_header_t& e)
    {
        const auto* rows = reinterpret_cast<const PlayRow*> (&e + 1);
        const size_t count = (e.size - sizeof (e)) / sizeof (PlayRow);

        for (size_t i = 0, next = 0; i < count; ++i)
        {
            const auto& r = rows[i];

            if (! std::isfinite (r.pitch) || ! std::isfinite (r.pan) || ! std::isfinite (r.level) || ! std::isfinite (r.size))
                continue;

            while (next < kGrains && grains[next].on) ++next;

            if (next == kGrains)
                return;

            Grain g;
            g.on = true;
            g.id = ++grainIds;
            g.wait = (int) e.time;
            g.pitch = std::clamp ((double) r.pitch, 0.0, 127.0);
            g.pan = std::clamp ((double) r.pan, -1.0, 1.0);
            g.strength = std::clamp ((double) r.level, 0.0, 1.0);
            g.gain = 0.12 * g.strength * values[Level] * values[Level];
            g.step = 1.0 / (std::clamp ((double) r.size, kSpecs[GrainSize].min, kSpecs[GrainSize].max) * rate);
            grains[next] = g;
        }
    }

    // A grain is a note to the host, with the nearest key
    void tellGrain (Grain& g, bool on, uint32_t time)
    {
        g.told = on;
        ended.push_back ({ { sizeof (clap_event_note_t), time, CLAP_CORE_EVENT_SPACE_ID, (uint16_t) (on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0 },
                           g.id, 0, 0, (int16_t) std::clamp (std::lround (g.pitch), 0l, 127l), on ? g.strength : 0.0 });
    }

    void endGrain (Grain& g, uint32_t time)
    {
        g.on = false;
        if (g.told) tellGrain (g, false, time);
    }

    void renderGrains (float* const* out, uint32_t frames)
    {
        for (auto& g : grains)
        {
            if (! g.on)
                continue;

            const double increment = std::min (0.45, 440.0 * std::pow (2.0, (g.pitch - 69.0) / 12.0) / rate);
            const double angle = 0.125 * kTwoPi * (g.pan + 1.0), left = g.gain * std::cos (angle), right = g.gain * std::sin (angle);
            const double toPan = std::clamp (g.pan + g.drift * frames / rate, -1.0, 1.0), toAngle = 0.125 * kTwoPi * (toPan + 1.0);
            const double moveLeft = (g.gain * std::cos (toAngle) - left) / frames, moveRight = (g.gain * std::sin (toAngle) - right) / frames;
            g.pan = toPan;

            for (uint32_t s = 0; s < frames; ++s)
            {
                if (g.wait > 0) { --g.wait; continue; }
                if (! g.told) tellGrain (g, true, s);

                if ((g.age += g.step) >= 1.0)
                {
                    endGrain (g, s);
                    break;
                }

                const double x = std::sin (kTwoPi * g.phase) * g.window();
                g.phase += increment;
                if (g.phase >= 1.0) g.phase -= 1.0;
                out[0][s] += (float) (x * (left + moveLeft * s));
                out[1][s] += (float) (x * (right + moveRight * s));
            }
        }
    }

    void show()
    {
        for (int n = 0; n < kVoices; ++n)
        {
            const auto& v = voices[n];
            seen[n].size = v.on ? (float) (v.envelope * (0.35 + 0.65 * v.now[Level]) * std::sqrt (v.velocity)) : 0.0f;

            if (! v.on)
                continue;

            seen[n].height = (float) ((v.key - 60 + v.now[Pitch]) / 60.0 + 0.5);

            for (int i = 0; i < kVoiceParams; ++i)
                seen[n].value[i] = (float) normalised (i, std::clamp (v.now[i] + (i == Brightness ? lfoNow / kFilterOctaves : 0.0), kSpecs[i].min, kSpecs[i].max));
        }
    }

    //==========================================================================
    double unit() const { return height / (double) kHeight; }

    RECT track (int i) const
    {
        const double u = unit(), x = (i % 3) * 152.0 + 20.0, y = kField + 32.0 + (i / 3) * 46.0;
        return { (LONG) (x * u), (LONG) (y * u), (LONG) ((x + 136.0) * u), (LONG) ((y + 6.0) * u) };
    }

    // Times and the LFO's rate are finer towards their short end
    static bool isFine (int i) { return i == Attack || i == Release || i == LfoRate || i == GrainRate || i == GrainSize; }

    static double toSlider (int i, double v)
    {
        const double n = normalised (i, v);
        return isFine (i) ? std::cbrt (n) : n;
    }

    static double fromSlider (int i, double n)
    {
        if (isFine (i)) n = n * n * n;
        return kSpecs[i].min + n * (kSpecs[i].max - kSpecs[i].min);
    }

    // Filter LFO Sync has whole numbers only
    static double stepped (int i, double v) { return i == LfoSync ? std::round (v) : v; }

    void setFromGui (int i, double v)
    {
        values[i] = stepped (i, v);
        changedByGui[i] = true;

        if (const auto* p = static_cast<const clap_host_params_t*> (host->get_extension (host, CLAP_EXT_PARAMS)))
            p->request_flush (host);
    }

    void paint (HDC screen)
    {
        const int w = (int) width, h = (int) height;
        BITMAPINFO info {};
        info.bmiHeader = { sizeof (BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
        void* bits = nullptr;
        const auto dc = CreateCompatibleDC (screen);
        const auto bitmap = CreateDIBSection (screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);

        if (bitmap == nullptr)
        {
            DeleteDC (dc);
            return;
        }

        const auto oldBitmap = SelectObject (dc, bitmap);
        auto* pixels = static_cast<uint32_t*> (bits);
        const double u = unit();
        const int field = std::min (h, (int) (kField * u));

        std::fill (pixels, pixels + w * field, 0x0b0d14u);
        std::fill (pixels + w * field, pixels + w * h, 0x151925u);

        int sounding = 0;

        for (auto& s : seen)
        {
            const float size = s.size;
            if (size <= 0.0f) continue;
            ++sounding;
            spark (pixels, w, field, (0.04 + 0.92 * s.value[Pan]) * w, (0.96 - 0.92 * s.height) * field, (5.0 + 17.0 * size) * u, size, s.value[Brightness]);
        }

        auto box = [&] (double x0, double y0, double x1, double y1, uint32_t colour)
        {
            for (int y = std::max (0, (int) y0); y < std::min (h, (int) std::ceil (y1)); ++y)
                for (int x = std::max (0, (int) x0); x < std::min (w, (int) std::ceil (x1)); ++x)
                    pixels[y * w + x] = colour;
        };

        SetBkMode (dc, TRANSPARENT);
        const auto font = CreateFontW (-(int) (12 * u), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        const auto oldFont = SelectObject (dc, font);
        wchar_t text[64];

        for (int i = 0; i < kParams; ++i)
        {
            const auto r = track (i);
            const double x = r.left + toSlider (i, values[i]) * (r.right - r.left);
            GdiFlush();
            box (r.left, r.top, r.right, r.bottom, 0x2b3145);

            // Where each voice is on this slider, while its knob stays put
            for (auto& s : seen)
                if (i < kVoiceParams && s.size > 0.0f)
                {
                    const double at = r.left + s.value[i] * (r.right - r.left);
                    box (at - 0.5 * u, r.top - 3 * u, at + 0.5 * u, r.bottom + 3 * u, 0xffb454);
                }

            box (x - 3 * u, r.top - 5 * u, x + 3 * u, r.bottom + 5 * u, 0xe8ecf8);

            RECT label { r.left, (LONG) (r.top - 23 * u), r.right, r.top };
            SetTextColor (dc, RGB (150, 160, 185));
            swprintf (text, 64, L"%hs", kSpecs[i].name);
            DrawTextW (dc, text, -1, &label, DT_LEFT | DT_SINGLELINE);
            if (i == LfoSync) swprintf (text, 64, L"%hs", kLengths[(int) values[i]].name);
            else swprintf (text, 64, i == Pitch ? L"%+.1f %hs" : i < kVoiceParams ? L"%.2f%hs" : L"%.3g %hs", (double) values[i], kSpecs[i].unit);
            DrawTextW (dc, text, -1, &label, DT_RIGHT | DT_SINGLELINE);
        }

        RECT corner { (LONG) (12 * u), (LONG) (8 * u), w - (LONG) (12 * u), (LONG) (28 * u) };
        SetTextColor (dc, RGB (110, 120, 150));
        DrawTextW (dc, L"Swarm", -1, &corner, DT_LEFT | DT_SINGLELINE);
        swprintf (text, 64, sounding == 1 ? L"%d voice" : L"%d voices", sounding);
        DrawTextW (dc, text, -1, &corner, DT_RIGHT | DT_SINGLELINE);

        BitBlt (screen, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        SelectObject (dc, oldFont);
        SelectObject (dc, oldBitmap);
        DeleteObject (font);
        DeleteObject (bitmap);
        DeleteDC (dc);
    }

    static void spark (uint32_t* pixels, int w, int h, double cx, double cy, double radius, double strength, double bright)
    {
        const double red = 255.0 * (0.35 + 0.65 * bright), green = 255.0 * (0.3 + 0.4 * bright), blue = 255.0 * (1.0 - 0.65 * bright);

        for (int y = std::max (0, (int) (cy - radius)); y < std::min (h, (int) (cy + radius) + 1); ++y)
            for (int x = std::max (0, (int) (cx - radius)); x < std::min (w, (int) (cx + radius) + 1); ++x)
            {
                const double d = ((x - cx) * (x - cx) + (y - cy) * (y - cy)) / (radius * radius);

                if (d >= 1.0)
                    continue;

                const double glow = (1.0 - d) * (1.0 - d) * (1.0 - d) * strength;
                auto& p = pixels[y * w + x];
                const auto add = [&] (int shift, double c) { return (uint32_t) std::min (255.0, ((p >> shift) & 255) + glow * c) << shift; };
                p = add (16, red) | add (8, green) | add (0, blue);
            }
    }

    LRESULT message (UINT m, WPARAM wp, LPARAM lp)
    {
        const int x = GET_X_LPARAM (lp), y = GET_Y_LPARAM (lp);

        auto drag = [&]
        {
            const auto r = track (dragged);
            setFromGui (dragged, fromSlider (dragged, std::clamp ((x - r.left) / (double) (r.right - r.left), 0.0, 1.0)));
        };

        switch (m)
        {
            case WM_TIMER:
                InvalidateRect (window, nullptr, FALSE);
                return 0;

            case WM_ERASEBKGND:
                return 1;

            case WM_PAINT:
            {
                PAINTSTRUCT ps;
                paint (BeginPaint (window, &ps));
                EndPaint (window, &ps);
                return 0;
            }

            case WM_PRINTCLIENT:
                paint (reinterpret_cast<HDC> (wp));
                return 0;

            case WM_LBUTTONDOWN:
            case WM_LBUTTONDBLCLK:
                for (int i = 0; i < kParams; ++i)
                {
                    auto r = track (i);
                    InflateRect (&r, (int) (6 * unit()), (int) (12 * unit()));

                    if (! PtInRect (&r, { x, y }))
                        continue;

                    if (m == WM_LBUTTONDBLCLK)
                        setFromGui (i, kSpecs[i].def);
                    else
                    {
                        SetCapture (window);
                        dragged = i;
                        drag();
                    }
                }
                return 0;

            case WM_MOUSEMOVE:
                if (dragged >= 0) drag();
                return 0;

            case WM_LBUTTONUP:
                ReleaseCapture();
                return 0;

            case WM_CAPTURECHANGED:
                dragged = -1;
                return 0;
        }

        return DefWindowProcW (window, m, wp, lp);
    }

    static LRESULT CALLBACK procedure (HWND h, UINT m, WPARAM w, LPARAM l)
    {
        if (m == WM_NCCREATE)
        {
            auto* s = static_cast<Swarm*> (reinterpret_cast<CREATESTRUCTW*> (l)->lpCreateParams);
            s->window = h;
            SetWindowLongPtrW (h, GWLP_USERDATA, reinterpret_cast<LONG_PTR> (s));
        }

        auto* s = reinterpret_cast<Swarm*> (GetWindowLongPtrW (h, GWLP_USERDATA));
        return s != nullptr ? s->message (m, w, l) : DefWindowProcW (h, m, w, l);
    }

    clap_plugin_t plugin {};
    std::array<std::atomic<double>, kParams> values {};
    std::array<std::atomic<bool>, kParams> changedByGui {};
    std::array<double, kVoiceParams> hostMod {};
    std::array<Voice, kVoices> voices {};
    std::array<Seen, kVoices> seen {};
    std::vector<clap_event_note_t> ended;
    std::array<Grain, kGrains> grains {};
    int32_t grainIds = 0;
    bool grainsTold = false;
    uint64_t seed = 0x9e3779b97f4a7c15ull;
    uint64_t ages = 0;
    double lfoPhase = 0.0, lfoHz = kSpecs[LfoRate].def;
    std::atomic<double> lfoNow { 0.0 };
    uint16_t space = UINT16_MAX; // the number the host gave kSpace

    // Seconds each pair of voices has been in tune, or that it has been told
    static constexpr float kTold = -1.0f;
    std::array<std::array<float, kVoices>, kVoices> inTune {};
    int dragged = -1;
};

//==============================================================================
// The C functions CLAP asks for
namespace
{
    Swarm& of (const clap_plugin_t* p) { return *static_cast<Swarm*> (p->plugin_data); }

    template <size_t size>
    void copyText (char (&to)[size], const char* from) { std::snprintf (to, size, "%s", from); }

    bool isOurWindow (const char* api, bool floating) { return ! floating && std::strcmp (api, CLAP_WINDOW_API_WIN32) == 0; }

    const clap_plugin_audio_ports_t audioPorts {
        [] (const clap_plugin_t*, bool isInput) -> uint32_t { return isInput ? 0 : 1; },
        [] (const clap_plugin_t*, uint32_t index, bool isInput, clap_audio_port_info_t* info)
        {
            if (isInput || index != 0) return false;
            *info = {};
            info->id = 1;
            copyText (info->name, "Out");
            info->flags = CLAP_AUDIO_PORT_IS_MAIN;
            info->channel_count = 2;
            info->port_type = CLAP_PORT_STEREO;
            info->in_place_pair = CLAP_INVALID_ID;
            return true;
        } };

    const clap_plugin_note_ports_t notePorts {
        [] (const clap_plugin_t*, bool) -> uint32_t { return 1; },
        [] (const clap_plugin_t*, uint32_t index, bool isInput, clap_note_port_info_t* info)
        {
            if (index != 0) return false;
            *info = {};
            info->id = 1;
            copyText (info->name, isInput ? "Notes" : "Grains");
            info->supported_dialects = info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
            return true;
        } };

    const clap_plugin_voice_info_t voiceInfo {
        [] (const clap_plugin_t*, clap_voice_info_t* info)
        {
            *info = { kVoices, kVoices, CLAP_VOICE_INFO_SUPPORTS_OVERLAPPING_NOTES };
            return true;
        } };

    const clap_plugin_params_t paramsExt {
        [] (const clap_plugin_t*) -> uint32_t { return kParams + 1; },
        [] (const clap_plugin_t*, uint32_t i, clap_param_info_t* info)
        {
            if (i > kParams) return false;
            *info = {};
            info->id = i + 1;

            if (i == kParams)
            {
                info->id = kLfoId;
                info->flags = CLAP_PARAM_IS_READONLY;
                copyText (info->name, "Filter LFO");
                copyText (info->module, "Filter LFO");
                info->min_value = -kSpecs[LfoDepth].max;
                info->max_value = kSpecs[LfoDepth].max;
                return true;
            }

            info->flags = CLAP_PARAM_IS_AUTOMATABLE;
            if (i < kVoiceParams)
                info->flags |= CLAP_PARAM_IS_MODULATABLE | CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID | CLAP_PARAM_IS_MODULATABLE_PER_KEY
                             | CLAP_PARAM_IS_MODULATABLE_PER_CHANNEL | CLAP_PARAM_IS_MODULATABLE_PER_PORT;
            if (i == LfoSync)
                info->flags |= CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM;
            copyText (info->name, kSpecs[i].name);
            copyText (info->module, i < kVoiceParams ? "Voice" : i < LfoRate ? "Envelope" : i < GrainRate || i == LfoSync ? "Filter LFO" : "Grains");
            info->min_value = kSpecs[i].min;
            info->max_value = kSpecs[i].max;
            info->default_value = kSpecs[i].def;
            return true;
        },
        [] (const clap_plugin_t* p, clap_id id, double* v)
        {
            if (id == kLfoId) { *v = of (p).lfo(); return true; }
            if (id < 1 || id > kParams) return false;
            *v = of (p).value ((int) id - 1);
            return true;
        },
        [] (const clap_plugin_t*, clap_id id, double v, char* text, uint32_t size)
        {
            if (id != kLfoId && (id < 1 || id > kParams)) return false;
            if (id == LfoSync + 1)
            {
                std::snprintf (text, size, "%s", kLengths[(int) std::clamp (std::round (v), 0.0, kSpecs[LfoSync].max)].name);
                return true;
            }

            const auto* unit = id == kLfoId ? "oct" : kSpecs[id - 1].unit;
            std::snprintf (text, size, *unit != 0 ? "%.3g %s" : "%.3g", v, unit);
            return true;
        },
        [] (const clap_plugin_t*, clap_id id, const char* text, double* v)
        {
            if (id == LfoSync + 1)
            {
                for (int i = 0; i <= (int) kSpecs[LfoSync].max; ++i)
                    if (std::strcmp (text, kLengths[i].name) == 0) { *v = i; return true; }

                return false;
            }

            char* end = nullptr;
            *v = std::strtod (text, &end);
            return id >= 1 && id <= kParams && end != text;
        },
        [] (const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t* out)
        {
            for (uint32_t i = 0; i < in->size (in); ++i) of (p).handle (in->get (in, i));
            of (p).sendGuiChanges (out);
            of (p).sendEnded (out);
        } };

    const clap_plugin_state_t stateExt {
        [] (const clap_plugin_t* p, const clap_ostream_t* s) { return of (p).save (s); },
        [] (const clap_plugin_t* p, const clap_istream_t* s) { return of (p).load (s); } };

    const clap_plugin_gui_t guiExt {
        [] (const clap_plugin_t*, const char* api, bool floating) { return isOurWindow (api, floating); },
        [] (const clap_plugin_t*, const char** api, bool* floating) { *api = CLAP_WINDOW_API_WIN32; *floating = false; return true; },
        [] (const clap_plugin_t*, const char* api, bool floating) { return isOurWindow (api, floating); },
        [] (const clap_plugin_t* p) { of (p).closeGui(); },
        [] (const clap_plugin_t* p, double scale)
        {
            auto& s = of (p);
            s.resize ((uint32_t) std::lround (kWidth * scale), (uint32_t) std::lround (kHeight * scale));

            if (s.window != nullptr) // on to another monitor: the host's window has to follow
                if (const auto* g = static_cast<const clap_host_gui_t*> (s.host->get_extension (s.host, CLAP_EXT_GUI)))
                    g->request_resize (s.host, s.width, s.height);

            return true;
        },
        [] (const clap_plugin_t* p, uint32_t* w, uint32_t* h) { *w = of (p).width; *h = of (p).height; return true; },
        [] (const clap_plugin_t*) { return true; },
        [] (const clap_plugin_t*, clap_gui_resize_hints_t* hints) { *hints = { true, true, true, kWidth, kHeight }; return true; },
        [] (const clap_plugin_t*, uint32_t* w, uint32_t* h)
        {
            *h = std::clamp<uint32_t> (*h, kHeight / 2, kHeight * 4);
            *w = *h * kWidth / kHeight;
            return true;
        },
        [] (const clap_plugin_t* p, uint32_t w, uint32_t h) { of (p).resize (w, h); return true; },
        [] (const clap_plugin_t* p, const clap_window_t* w) { return of (p).openGui (static_cast<HWND> (w->win32)); },
        [] (const clap_plugin_t*, const clap_window_t*) { return false; },
        [] (const clap_plugin_t*, const char*) {},
        [] (const clap_plugin_t* p) { ShowWindow (of (p).window, SW_SHOW); return true; },
        [] (const clap_plugin_t* p) { ShowWindow (of (p).window, SW_HIDE); return true; } };

    const void* CLAP_ABI extension (const clap_plugin_t*, const char* id)
    {
        if (std::strcmp (id, CLAP_EXT_AUDIO_PORTS) == 0) return &audioPorts;
        if (std::strcmp (id, CLAP_EXT_NOTE_PORTS) == 0)  return &notePorts;
        if (std::strcmp (id, CLAP_EXT_VOICE_INFO) == 0)  return &voiceInfo;
        if (std::strcmp (id, CLAP_EXT_PARAMS) == 0)      return &paramsExt;
        if (std::strcmp (id, CLAP_EXT_STATE) == 0)       return &stateExt;
        if (std::strcmp (id, CLAP_EXT_GUI) == 0)         return &guiExt;
        return nullptr;
    }

    const char* const features[] = { CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER, CLAP_PLUGIN_FEATURE_STEREO, nullptr };

    const clap_plugin_descriptor_t descriptor { CLAP_VERSION, "com.function-store.tdxclap.swarm", "Swarm", "Function Store", "", "", "", "0.4.0",
                                                "A voice for every particle: the example instrument of TDXCLAP", features };

    const clap_plugin_factory_t factory {
        [] (const clap_plugin_factory_t*) -> uint32_t { return 1; },
        [] (const clap_plugin_factory_t*, uint32_t i) -> const clap_plugin_descriptor_t* { return i == 0 ? &descriptor : nullptr; },
        [] (const clap_plugin_factory_t*, const clap_host_t* host, const char* id) -> const clap_plugin_t*
        {
            if (! clap_version_is_compatible (host->clap_version) || std::strcmp (id, descriptor.id) != 0) return nullptr;
            return (new Swarm (host))->start();
        } };
}

const clap_plugin_t* Swarm::start()
{
    plugin.desc = &descriptor;
    plugin.plugin_data = this;
    plugin.init = [] (const clap_plugin_t* p) { of (p).findSpace(); return true; };
    plugin.destroy = [] (const clap_plugin_t* p) { delete &of (p); };
    plugin.activate = [] (const clap_plugin_t* p, double sampleRate, uint32_t, uint32_t)
    {
        of (p).rate = sampleRate;
        of (p).reset();
        return true;
    };
    plugin.deactivate = [] (const clap_plugin_t*) {};
    plugin.start_processing = [] (const clap_plugin_t*) { return true; };
    plugin.stop_processing = [] (const clap_plugin_t*) {};
    plugin.reset = [] (const clap_plugin_t* p) { of (p).reset(); };
    plugin.process = [] (const clap_plugin_t* p, const clap_process_t* data) { return of (p).process (data); };
    plugin.get_extension = extension;
    plugin.on_main_thread = [] (const clap_plugin_t*) {};
    return &plugin;
}

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry {
    CLAP_VERSION,
    [] (const char*) { return true; },
    [] {},
    [] (const char* id) -> const void* { return std::strcmp (id, CLAP_PLUGIN_FACTORY_ID) == 0 ? &factory : nullptr; } };
