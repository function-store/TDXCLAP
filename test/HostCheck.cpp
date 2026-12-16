// Checks ClapHost with the example instrument, outside TouchDesigner: ClapHostCheck [Swarm.clap]
#include "ClapHost.h"
#include "Inputs.h"
#include "Playhead.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>

namespace
{
    int failures = 0;

    void check (bool ok, const char* what, double value = NAN)
    {
        std::printf ("%s  %s", ok ? "ok  " : "FAIL", what);
        if (! std::isnan (value)) std::printf ("  (%g)", value);
        std::printf ("\n");
        failures += ok ? 0 : 1;
    }

    // As TouchDesigner does between frames: a plugin's timers and messages come this way
    void pump()
    {
        for (MSG m; PeekMessageW (&m, nullptr, 0, 0, PM_REMOVE);)
        {
            TranslateMessage (&m);
            DispatchMessageW (&m);
        }
    }

    // 60 fps at 48 kHz: 800 samples a cook, so blocks of 512 and 288
    std::vector<float> run (ClapHost& host, int cooks, int slice = 800)
    {
        std::vector<float> all;

        for (int i = 0; i < cooks; ++i)
        {
            pump();
            host.idle();
            std::vector<float> l ((size_t) slice), r ((size_t) slice);
            float* out[] = { l.data(), r.data() };
            host.process (nullptr, 0, out, 2, (uint32_t) slice);
            all.insert (all.end(), l.begin(), l.end());
        }

        return all;
    }

    float peakOf (const std::vector<float>& x)
    {
        float p = 0.0f;
        for (float v : x) p = std::max (p, std::abs (v));
        return p;
    }

    // The loudest frequency between 60 Hz and 2 kHz, in steps of a tenth of a semitone
    double strongest (const std::vector<float>& x)
    {
        double best = 0.0, bestHz = 0.0;

        for (double f = 60.0; f < 2000.0; f *= std::pow (2.0, 1.0 / 120.0))
        {
            double re = 0.0, im = 0.0;

            for (size_t i = 0; i < x.size(); ++i)
            {
                const double w = 0.5 - 0.5 * std::cos (6.283185307179586 * (double) i / (double) x.size());
                re += w * x[i] * std::cos (6.283185307179586 * f * (double) i / 48000.0);
                im += w * x[i] * std::sin (6.283185307179586 * f * (double) i / 48000.0);
            }

            if (re * re + im * im > best) { best = re * re + im * im; bestHz = f; }
        }

        return bestHz;
    }

    int firstSound (const std::vector<float>& x)
    {
        for (size_t i = 0; i < x.size(); ++i)
            if (std::abs (x[i]) > 1.0e-6f) return (int) i;
        return -1;
    }

    double value (const ClapHost& host, const char* name)
    {
        for (auto& p : host.params())
            if (p.name == name) return p.value;
        return NAN;
    }

    void set (ClapHost& host, const char* name, double v)
    {
        for (auto& p : host.params())
            if (p.name == name) { host.setParam (p.id, v, 0); return; }
        check (false, name);
    }

    clap_id idOf (const ClapHost& host, const char* name)
    {
        for (auto& p : host.params())
            if (p.name == name) return p.id;
        return CLAP_INVALID_ID;
    }

    // How loud one frequency is, against the others
    double loudness (const std::vector<float>& x, double hz)
    {
        double re = 0.0, im = 0.0;

        for (size_t i = 0; i < x.size(); ++i)
        {
            const double w = 0.5 - 0.5 * std::cos (6.283185307179586 * (double) i / (double) x.size());
            re += w * x[i] * std::cos (6.283185307179586 * hz * (double) i / 48000.0);
            im += w * x[i] * std::sin (6.283185307179586 * hz * (double) i / 48000.0);
        }

        return 2.0 * std::sqrt (re * re + im * im) / (double) x.size();
    }

    // What CLAP is here for: modulation for one voice, knobs that stay put, and the end of a voice
    void checkVoices (const std::wstring& path)
    {
        std::string error;
        ClapHost host;
        host.load (path, 0, true, 48000.0, error);
        const auto pitch = idOf (host, "Pitch");

        // Two notes of the same key: only their ids tell them apart
        const auto one = host.noteOn (60, 0.8, 0, 0), two = host.noteOn (60, 0.8, 0, 0);
        host.paramMod (pitch, 7.0, two, 0);
        run (host, 10);
        auto x = run (host, 60);
        const double c = 261.63, g = 392.0;
        check (loudness (x, c) > 0.01 && loudness (x, g) > 0.01, "of two notes on one key, only the one modulated moves", loudness (x, g) / loudness (x, c));
        check (value (host, "Pitch") == 0.0, "the parameter itself stays where it is");

        host.paramMod (pitch, 0.0, two, 0);
        run (host, 10);
        x = run (host, 60);
        check (loudness (x, g) < 0.001, "taking the modulation away gives the sound back", loudness (x, g));

        host.paramMod (pitch, 12.0, -1, 0);
        run (host, 10);
        x = run (host, 60);
        check (loudness (x, c) < 0.001 && value (host, "Pitch") == 0.0, "without a note it is for all of them", loudness (x, c));
        host.paramMod (pitch, 0.0, -1, 0);

        // The end of a note: after its release, at the sample it happened
        set (host, "Release", 0.5);
        run (host, 2);
        check (host.takeNoteEnds().empty() && host.notesSounding() == 2, "no note has ended while they are held");
        host.noteOff (one, 100);
        int64_t at = 0, endedAt = -1;

        for (int i = 0; i < 60; ++i, at += 800)
        {
            run (host, 1);
            for (auto& n : host.takeNoteEnds()) { endedAt = n.id == one && n.key == 60 ? at + n.offset : -2; }

            if (i == 10)
                check (host.paramMod (pitch, 3.0, one, 0), "a note can be steered while it fades");
        }

        std::printf ("      let go at 100, ended at %lld\n", (long long) endedAt);
        check (std::abs (endedAt - 24100) < 100, "a note ends when its release of 0.5 s is over", (double) endedAt);
        check (! host.paramMod (pitch, 3.0, one, 0) && ! host.noteOff (one, 0) && host.notesSounding() == 1, "and then it is gone, and the other is not");
        host.noteOff (two, 0);
        run (host, 60);
        host.takeNoteEnds();

        // Two hundred voices, each with a pitch of its own, some let go every cook
        std::vector<int32_t> ids;
        for (int i = 0; i < 200; ++i)
        {
            ids.push_back (host.noteOn (60, 0.1, 0, i * 4));
            host.paramMod (pitch, (i - 100) * 0.2, ids.back(), i * 4);
        }

        LARGE_INTEGER t0, t1, frequency;
        run (host, 5);
        QueryPerformanceCounter (&t0);
        for (int cook = 0; cook < 60; ++cook)
        {
            for (int i = 0; i < 200; ++i) host.paramMod (pitch, (i - 100) * 0.2 + 0.2 * std::sin (cook * 0.3 + i), ids[(size_t) i], 0);
            run (host, 1);
        }
        QueryPerformanceCounter (&t1);
        QueryPerformanceFrequency (&frequency);
        std::printf ("      200 voices, each modulated every cook: %.2f ms a cook\n", 1000.0 * (double) (t1.QuadPart - t0.QuadPart) / (double) frequency.QuadPart / 60.0);
        check (host.notesSounding() == 200, "200 voices sound at once", host.notesSounding());

        for (int i = 0; i < 200; ++i) host.noteOff (ids[(size_t) i], i * 37);

        std::vector<int32_t> over;
        int64_t last = -1;
        bool inOrder = true;
        at = 0;

        for (int i = 0; i < 80; ++i, at += 800)
        {
            run (host, 1);
            for (auto& n : host.takeNoteEnds()) { over.push_back (n.id); inOrder &= at + n.offset >= last; last = at + n.offset; }
        }

        std::sort (over.begin(), over.end());
        check (over == ids && host.notesSounding() == 0, "each of them ends, once", (double) over.size());
        check (inOrder, "in the order they ended");

        // Panic: silence at once, also for notes that were still to come
        host.noteOn (60, 0.8, 0, 0);
        host.noteOn (64, 0.8, 0, 4000);
        run (host, 3);
        set (host, "Release", 0.6);
        host.panic();
        check (host.takeNoteEnds().size() == 2 && host.notesSounding() == 0 && peakOf (run (host, 20)) < 1.0e-6f, "panic ends every note at once");
        check (value (host, "Release") == 0.6 && host.takeNoteEnds().empty(), "and leaves the parameters alone");

        // More notes than voices: those that give way have ended
        for (int i = 0; i < 300; ++i) host.noteOn (40 + i % 40, 0.1, 0, 0);
        run (host, 2);
        check (host.takeNoteEnds().size() == 44 && host.notesSounding() == 256, "notes that lose their voice to others have ended", host.notesSounding());
        host.unload();
        check (host.takeNoteEnds().size() == 256, "and so have those of a plugin that is unloaded");
    }

    // A table from its columns, as a CHOP would give it
    struct Columns
    {
        std::map<std::string, std::vector<float>> channels;

        Table table() const
        {
            Table t;

            for (auto& [name, values] : channels)
            {
                t.names.push_back (name);
                t.data.push_back (values.data());
                t.samples = (int) values.size();
            }

            return t;
        }
    };

    // Voices and modulation from tables, with no call for any one note
    void checkInputs (const std::wstring& path)
    {
        std::string error;
        ClapHost host;
        host.load (path, 0, true, 48000.0, error);
        set (host, "Release", 0.1);
        VoiceInput voices;
        ModulationInput modulation;
        const double c = 261.63, g = 392.0;

        auto cooks = [&] (const Columns& v, const Columns& m, int n)
        {
            std::vector<float> all;

            for (int i = 0; i < n; ++i)
            {
                host.idle();
                voices.apply (host, v.table());
                modulation.apply (host, m.table(), 800);
                const auto x = run (host, 1);
                all.insert (all.end(), x.begin(), x.end());
            }

            return all;
        };

        const Columns none;
        Columns v { { { "Id", { 7, 9 } }, { "Gate", { 1, 0 } }, { "Key", { 60, 60 } }, { "Velocity", { 0.8f, 0.8f } }, { "Pitch", { 0, 7 } } } };
        cooks (v, none, 10);
        check (host.notesSounding() == 1 && voices.problem().empty(), "a voice with its gate up has a note, the other has none", host.notesSounding());
        v.channels["Gate"] = { 1, 1 };
        cooks (v, none, 10);
        auto x = cooks (v, none, 60);
        check (host.notesSounding() == 2 && loudness (x, c) > 0.01 && loudness (x, g) > 0.01, "each is modulated by its own sample");

        // The samples change places, the voices do not
        v = { { { "Id", { 9, 7 } }, { "Gate", { 0, 1 } }, { "Key", { 60, 60 } }, { "Velocity", { 0.8f, 0.8f } }, { "Pitch", { 7, 0 } } } };
        cooks (v, none, 20);
        x = cooks (v, none, 60);
        const auto over = host.takeNoteEnds();
        check (over.size() == 1 && over[0].voice == 9 && host.notesSounding() == 1 && loudness (x, c) > 0.01 && loudness (x, g) < 0.001,
               "a gate that falls ends that voice, and it says which", over.empty() ? NAN : (double) over[0].voice.value_or (-1));

        // For every voice at once, with the knob where it was
        Columns m { { { "Pitch", { 7 } } } };
        cooks (v, m, 10);
        x = cooks (v, m, 60);
        check (loudness (x, g) > 0.01 && loudness (x, c) < 0.001 && value (host, "Pitch") == 0.0, "the modulation table moves them all, and no knob");
        cooks (v, none, 10);
        x = cooks (v, none, 60);
        check (loudness (x, c) > 0.01 && loudness (x, g) < 0.001, "without its channel the sound is back");

        // A channel of the voices that goes away
        v.channels["Pitch"] = { 7, 7 };
        cooks (v, none, 10);
        v.channels.erase ("Pitch");
        cooks (v, none, 10);
        x = cooks (v, none, 60);
        check (loudness (x, c) > 0.01 && loudness (x, g) < 0.001, "the same for one voice");

        // Panic holds until the gate rises again
        host.panic();
        cooks (v, none, 5);
        check (host.notesSounding() == 0, "after a panic, a gate that stays up plays nothing", host.notesSounding());
        v.channels["Gate"] = { 0, 0 };
        cooks (v, none, 1);
        v.channels["Gate"] = { 0, 1 };
        cooks (v, none, 1);
        check (host.notesSounding() == 1, "until it has fallen and risen", host.notesSounding());

        v.channels["Nothing"] = { 1, 1 };
        v.channels["Attack"] = { 1, 1 };
        cooks (v, none, 1);
        check (! voices.problem().empty(), voices.problem().c_str());

        // A voice whose sample goes, and an input with nothing on it
        host.takeNoteEnds();
        cooks (none, none, 30);
        const auto gone = host.takeNoteEnds();
        check (host.notesSounding() == 0 && gone.size() == 1 && gone[0].voice == 7, "a voice whose sample is gone is let go");

        // No Id and no Gate: the sample's index, for as long as it is there
        cooks ({ { { "Key", { 60, 64, 67 } } } }, none, 5);
        check (host.notesSounding() == 3 && voices.problem().empty(), "three samples alone are three voices", host.notesSounding());

        // Started anew, a gate that is up plays again
        host.setSampleRate (44100.0, error);
        cooks ({ { { "Key", { 60, 64, 67 } } } }, none, 5);
        check (host.takeNoteEnds().size() == 3 && host.notesSounding() == 3, "they come back after another sample rate");
        cooks (none, none, 60);
        host.takeNoteEnds();

        // What is still waiting on its delay does not play after that
        host.noteOn (60, 0.8, 0, 4000);
        host.setSampleRate (48000.0, error);
        check (host.takeNoteEnds().size() == 1 && peakOf (run (host, 30)) < 1.0e-6f && host.takeNoteEnds().empty(), "another sample rate drops a note that was still to come");

        // 240 voices with three parameters each, new every cook
        Columns many { { { "Gate", std::vector<float> (240, 1.0f) }, { "Velocity", std::vector<float> (240, 0.1f) } } };
        LARGE_INTEGER t0, t1, frequency;
        QueryPerformanceFrequency (&frequency);
        double ms = 0.0;

        for (int cook = 0; cook < 120; ++cook)
        {
            for (auto* name : { "Pitch", "Pan", "Brightness" })
            {
                auto& y = many.channels[name];
                y.resize (240);
                for (int i = 0; i < 240; ++i) y[(size_t) i] = 0.3f * (float) std::sin (cook * 0.1 + i);
            }

            QueryPerformanceCounter (&t0);
            voices.apply (host, many.table());
            QueryPerformanceCounter (&t1);
            ms += 1000.0 * (double) (t1.QuadPart - t0.QuadPart) / (double) frequency.QuadPart / 120.0;
            run (host, 1);
        }

        std::printf ("      240 voices from a table, three parameters each: %.2f ms a cook\n", ms);
        check (host.notesSounding() == 240, "240 voices from a table", host.notesSounding());
    }

    int childSize (HWND w, int& width, int& height)
    {
        RECT r {};
        int n = 0;
        for (auto c = GetWindow (w, GW_CHILD); c != nullptr; c = GetWindow (c, GW_HWNDNEXT)) { GetClientRect (c, &r); ++n; }
        width = r.right;
        height = r.bottom;
        return n;
    }

    // The window as it is drawn, as a .bmp
    // Following a timeline that moves a frame at a time, 60 of them a second
    void checkPlayhead()
    {
        Playhead head;
        Playhead::Timeline t;
        double worst = 0.0, at = 0.0;

        for (int i = 0; i < 300; ++i)
        {
            t.seconds = (i + (i % 3 == 0 ? 1 : 0)) / 60.0; // now and then a frame early
            const auto now = head.next (t, true, 800, 48000.0);
            worst = std::max (worst, std::abs (now.seconds - i / 60.0));
            at = now.beats;
        }

        check (worst < 1.0e-9 && std::abs (at - 2.0 * 299 / 60.0) < 1.0e-9, "the playhead runs evenly under a timeline that does not", worst);

        t.tempo = 60.0;
        t.seconds = 5.0;
        head.next (t, true, 800, 48000.0);
        t.seconds += 1.0 / 60.0;
        const auto slower = head.next (t, true, 800, 48000.0);
        check (std::abs (slower.beats - 10.0 - 1.0 / 60.0) < 1.0e-6, "another tempo leaves the music where it is", slower.beats);

        t.seconds = 0.0;
        check (head.next (t, true, 800, 48000.0).beats == 0.0, "when the timeline loops, so does the playhead");

        t.playing = false;
        t.seconds = 2.5;
        head.next (t, true, 800, 48000.0);
        const auto still = head.next (t, true, 800, 48000.0);
        check (still.seconds == 2.5 && still.beats == 2.5 && ! still.playing, "it stands still with the timeline, at its place", still.beats);

        head.restart();
        t.playing = true;
        t.seconds = 77.0;
        head.next (t, false, 48000, 48000.0);
        check (head.next (t, false, 800, 48000.0).seconds == 1.0, "by itself it starts at 0, wherever the timeline is");
    }

    // Swarm's LFO in time with the host
    void checkTransport (const std::wstring& path)
    {
        ClapHost host;
        std::string error;
        host.load (path, 0, true, 48000.0, error);
        const auto shown = host.readOnlyParams()[0].id;
        set (host, "Filter LFO Depth", 3.0);
        set (host, "Filter LFO Sync", 5.0); // 1/4: one turn a beat
        Playhead head;
        Playhead::Timeline t;
        t.tempo = 90.0;
        t.seconds = 8.4;

        // What the LFO says after each cook, against the beat that it has got to
        auto furthest = [&] (int cooks, double turnsPerBeat)
        {
            double off = 0.0;

            for (int i = 0; i < cooks; ++i)
            {
                pump();
                host.idle();
                std::vector<float> l (800), r (800);
                float* out[] = { l.data(), r.data() };
                const auto now = head.next (t, false, 800, 48000.0);
                host.process (nullptr, 0, out, 2, 800, &now);
                const double beats = now.beats + 800 / 48000.0 * now.tempo / 60.0;
                off = std::max (off, std::abs (host.paramValue (shown) - 3.0 * std::sin (6.283185307179586 * beats * turnsPerBeat)));
            }

            return off;
        };

        double off = furthest (200, 1.0);
        check (off < 1.0e-4, "the LFO keeps to the beat", off);

        t.tempo = 133.0;
        off = furthest (200, 1.0);
        check (off < 1.0e-4, "also after another tempo", off);

        t.numerator = 3;
        set (host, "Filter LFO Sync", 3.0);
        off = furthest (400, 1.0 / 3.0);
        check (off < 1.0e-4, "and to a bar of 3/4", off);

        t.numerator = 7;
        t.denominator = 8;
        off = furthest (400, 1.0 / 3.5);
        check (off < 1.0e-4, "or of 7/8", off);

        t.playing = false;
        const double before = host.paramValue (shown);
        furthest (10, 1.0);
        check (host.paramValue (shown) != before, "with the host standing still it runs on");
    }

    // What a page of parameters needs to know
    void checkParams (const std::wstring& path, const std::vector<char>& state)
    {
        ClapHost host;
        std::string error;
        host.load (path, 0, true, 48000.0, error);
        const auto sync = idOf (host, "Filter LFO Sync"), bright = idOf (host, "Brightness");
        check (host.paramText (sync, 0.0) == "Off" && host.paramText (sync, 3.0) == "1 bar", "a parameter names its choices");

        set (host, "Filter LFO Depth", 2.0);
        run (host, 10);
        check (host.takeParamChanges().empty() && ! host.takeParamsChanged(), "what the host sets, and an LFO, are no news");
        check (host.knownParams().size() == host.params().size() && host.loadState (state) && host.paramValue (bright) == 0.8, "the list is as long as the plugin's");

        // A knob turned in the window
        host.openWindow (nullptr, error);
        pump();
        const auto inside = GetWindow (static_cast<HWND> (host.windowHandle()), GW_CHILD);
        RECT r {};
        GetClientRect (inside, &r);
        const double u = r.bottom / 452.0;
        const auto at = MAKELPARAM ((int) ((2 * 152 + 20) * u), (int) ((252 + 35) * u)); // the left end of the third slider
        SendMessageW (inside, WM_LBUTTONDOWN, MK_LBUTTON, at);
        SendMessageW (inside, WM_LBUTTONUP, 0, at);
        run (host, 1);
        const auto moved = host.takeParamChanges();
        check (moved.size() == 1 && moved[0].id == bright && moved[0].value < 0.05, "a knob turned in the window is", moved.empty() ? NAN : moved[0].value);
        check (host.takeParamChanges().empty(), "once");
        host.closeWindow();
    }

    // Swarm's filter LFO, read from its read-only parameter
    void checkReadOnly (const std::wstring& path, const std::vector<char>& state)
    {
        ClapHost host;
        std::string error;
        host.load (path, 0, true, 48000.0, error);
        const auto shown = host.readOnlyParams();
        check (shown.size() == 1 && shown[0].name == "Filter LFO", "the plugin's read-only parameter is found", (double) shown.size());

        if (shown.empty())
            return;

        set (host, "Release", 0.1);
        host.noteOn (48, 0.8, 0, 0);
        run (host, 10);
        check (host.paramValue (shown[0].id) == 0.0, "with no depth the LFO does nothing");

        host.load (path, 0, true, 48000.0, error);
        set (host, "Filter LFO Rate", 2.0);
        set (host, "Filter LFO Depth", 3.0);
        host.noteOn (48, 0.8, 0, 0);
        run (host, 10);

        // Two seconds: what it says at the end of each cook, against the sine and against that cook's sound
        double furthest = 0.0, sharp[2] {}, count[2] {};

        for (int i = 0; i < 120; ++i)
        {
            const auto x = run (host, 1);
            const double octaves = host.paramValue (host.readOnlyParams()[0].id);
            furthest = std::max (furthest, std::abs (octaves - 3.0 * std::sin (6.283185307179586 * (i + 11) * 800 * 2.0 / 48000.0)));

            if (std::abs (octaves) < 2.0)
                continue;

            double bend = 0.0, size = 0.0; // the second difference weighs high partials most
            for (size_t s = 2; s < x.size(); ++s) { const double d = x[s] - 2.0 * x[s - 1] + x[s - 2]; bend += d * d; size += x[s] * x[s]; }
            sharp[octaves > 0.0] += std::sqrt (bend / size);
            ++count[octaves > 0.0];
        }

        const double ratio = (sharp[1] / count[1]) / (sharp[0] / count[0]);
        check (furthest < 1.0e-3, "it says where the LFO is after each cook", furthest);
        check (ratio > 5.0, "and the sound is brighter when it says the filter is open", ratio);

        // A state from before the LFO: six parameters
        auto old = state;
        old.resize (16 + 6 * sizeof (double));
        old[12] = 6;
        check (host.loadState (old) && value (host, "Brightness") == 0.8 && value (host, "Filter LFO Depth") == 0.0, "a state from before the LFO still loads");
        old.pop_back();
        check (! host.loadState (old), "one that is cut short does not");
    }

    // Swarm's own event: two voices come into tune
    void checkCustomEvents (const std::wstring& path)
    {
        struct InTune { int32_t lower, higher; float interval, strength; };
        ClapHost host;
        std::string error;
        host.load (path, 0, true, 48000.0, error);
        const auto pitch = host.params()[0].id;

        // Bends a note from one place to another, then gives what was sent meanwhile
        auto bend = [&] (int32_t note, double from, double to, int cooks)
        {
            for (int i = 1; i <= cooks; ++i)
            {
                host.paramMod (pitch, from + (to - from) * i / cooks, note, 0);
                run (host, 1);
            }

            run (host, 20);
            return host.takeCustomEvents();
        };

        const auto a = host.noteOn (60, 0.8, 0, 0, 100), b = host.noteOn (65, 0.5, 0, 0, 200), c = host.noteOn (60, 0.8, 0, 0, 300);
        check (bend (b, 0.0, 0.0, 10).empty(), "voices on one key are no news, nor is a fourth");

        auto events = bend (b, 0.0, 2.0, 20); // both on key 60 are a fifth below it now
        InTune e {};
        const bool sized = events.size() == 2 && events[0].data.size() == sizeof (e);
        if (sized) std::memcpy (&e, events[0].data.data(), sizeof (e));
        check (sized && events[0].space == "com.function-store.tdxclap.swarm" && events[0].type == 0, "the plugin's own event comes, with its space's name", (double) events.size());
        check ((e.lower == a || e.lower == c) && e.higher == b && e.interval == 7.0f && std::abs (e.strength - 0.5f) < 0.01f, "with the two notes, the fifth and the level", e.strength);
        check (events.empty() || events[0].offset == 511 || events[0].offset == 799, "at its sample in the cook");
        check (host.voiceOf (a) == 100 && host.voiceOf (b) == 200 && ! host.voiceOf (9999), "a note's id gives the caller's own number");

        check (bend (b, 2.0, 2.0, 60).empty(), "it is told once");
        check (bend (b, 2.0, 3.0, 20).empty() && bend (b, 3.0, 2.0, 20).size() == 2, "and again after they were apart");
        check (bend (b, 2.0, -5.0, 10).size() == 2, "passing a fourth is nothing, the unison at the end is"); // 60, 60 and 60
        check (bend (b, -5.0, 9.0, 6).empty(), "nor is rushing past a fifth");
        check (bend (b, 9.0, 7.0, 20).size() == 2, "an octave counts");

        host.panic();
        run (host, 2);
        host.takeCustomEvents();
        host.noteOn (60, 0.8, 0, 0);
        const auto quiet = host.noteOn (65, 0.05, 0, 0);
        check (bend (quiet, 0.0, 2.0, 20).empty(), "a voice that is hardly heard does not count");
        host.panic();

        // What comparing everyone with everyone costs
        std::vector<int32_t> many;
        for (int i = 0; i < 250; ++i) many.push_back (host.noteOn (40 + i % 48, 0.5, 0, 0));
        run (host, 10);
        const auto start = std::chrono::steady_clock::now();
        run (host, 120);
        std::printf ("      250 voices: %.2f ms a cook, the sound included\n", std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count() / 120);
        host.takeCustomEvents();

        host.load (path, 0, true, 48000.0, error);
        host.noteOn (60, 0.8, 0, 0);
        const auto again = host.noteOn (65, 0.8, 0, 0);
        run (host, 5);
        check (bend (again, 0.0, 2.0, 20).size() == 1, "the space is there again after a reload");
    }

    // Swarm's grains: voices of its own, all of them in one event for each block
    void checkGrains (const std::wstring& path)
    {
        struct Row { int32_t id; float pitch, pan, level, age; };
        ClapHost host;
        std::string error;
        host.load (path, 0, true, 48000.0, error);

        auto last = [&]
        {
            std::vector<Row> rows;
            for (auto& e : host.takeCustomEvents())
                if (e.type == 1)
                {
                    rows.resize (e.data.size() / sizeof (Row));
                    std::memcpy (rows.data(), e.data.data(), e.data.size());
                }
            return rows;
        };

        set (host, "Release", 0.1);
        set (host, "Level", 0.0); // the notes alone are silent now, and so are their grains
        const auto a = host.noteOn (60, 0.8, 0, 0);
        run (host, 20);
        check (last().empty(), "no grains unless asked for");

        set (host, "Grains", 20.0);
        set (host, "Grain Size", 0.5);
        std::map<int32_t, float> ages;
        bool fits = true, grows = true;
        double most = 0.0, sum = 0.0;

        for (int i = 0; i < 300; ++i)
        {
            run (host, 1);
            const auto rows = last();
            std::map<int32_t, float> now;

            for (auto& r : rows)
            {
                const float above = r.pitch - 60.0f;
                fits = fits && (above == 0.0f || above == 7.0f || above == 12.0f || above == 19.0f || above == 24.0f) && std::abs (r.pan) <= 1.0f && r.level >= 0.0f && r.level <= 0.81f && r.age >= 0.0f && r.age < 1.0f;
                grows = grows && (ages.count (r.id) == 0 || r.age > ages[r.id]);
                now[r.id] = r.age;
            }

            fits = fits && now.size() == rows.size();
            ages = now;
            most = std::max (most, (double) rows.size());
            if (i >= 60) sum += (double) rows.size() / 240.0;
        }

        check (fits && grows, "every grain has an id of its own, and is where it should be");
        check (sum > 7.0 && sum < 13.0, "20 a second, each half a second long, are about 10 at once", sum);

        host.noteOff (a, 0);
        run (host, 60);
        host.takeCustomEvents();
        run (host, 20);
        check (host.takeCustomEvents().empty(), "when the last has gone there is nothing more to tell");

        // Heard, and all 128 of them
        set (host, "Level", 0.7);
        for (int i = 0; i < 100; ++i) host.noteOn (40 + i % 40, 0.5, 0, 0);
        run (host, 60);
        host.takeCustomEvents();
        const auto start = std::chrono::steady_clock::now();
        const auto x = run (host, 120);
        const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count() / 120;
        const auto full = last();
        check (full.size() > 110 && full.size() <= 128 && peakOf (x) > 0.1f, "there are never more than 128", (double) full.size());
        std::printf ("      100 voices and %d grains: %.2f ms a cook\n", (int) full.size(), ms);
        host.panic();
        run (host, 2);
        check (last().empty() && peakOf (run (host, 5)) < 1.0e-6f, "panic ends them too");
    }

    // Events of the plugin's own, to the plugin: Swarm plays a table of grains. And the notes it sends: one for each grain
    void checkBothWays (const std::wstring& path)
    {
        struct Play { float pitch, pan, level, size; };
        const std::string space = "com.function-store.tdxclap.swarm";
        ClapHost host;
        std::string error;
        host.load (path, 0, true, 48000.0, error);
        const std::vector<Play> three { { 60.0f, -1.0f, 1.0f, 0.1f }, { 67.2f, 0.0f, 0.5f, 0.1f }, { 72.0f, 1.0f, 0.25f, 0.2f } };
        auto send = [&] (const std::vector<Play>& rows, int64_t delay) { return host.sendEvent (space, 2, rows.data(), rows.size() * sizeof (Play), delay); };

        // Every note goes on once and off once, in this order
        auto paired = [] (const std::vector<ClapHost::NoteOut>& all)
        {
            std::map<int32_t, int> on;
            for (auto& n : all)
                if ((on[n.id] += n.on ? 1 : -1) != (n.on ? 1 : 0)) return false;
            return std::all_of (on.begin(), on.end(), [] (auto& o) { return o.second == 0; });
        };

        check (! host.sendEvent ("com.example.other", 2, three.data(), 16, 0), "an event of a kind the plugin did not ask for is refused");
        check (send (three, 1000) && peakOf (run (host, 1)) == 0.0f && host.takeNotesOut().empty(), "a table of grains waits for its time");
        const auto x = run (host, 1); // samples 800 to 1599
        auto notes = host.takeNotesOut();
        check (peakOf (x) > 0.0f && notes.size() == 3, "then all of them sound, and each is sent as a note", (double) notes.size());
        check (notes.size() == 3 && notes[0].on && notes[0].key == 60 && notes[1].key == 67 && notes[2].key == 72 && notes[0].velocity == 1.0 && notes[2].velocity == 0.25, "with its key and level");
        check (notes.size() == 3 && notes[0].offset == 200 && notes[2].offset == 200, "at its sample", notes.empty() ? -1.0 : (double) notes[0].offset);
        run (host, 15);
        auto more = host.takeNotesOut();
        check (more.size() == 3 && ! more[0].on && ! more[2].on, "and goes off when it has ended", (double) more.size());
        notes.insert (notes.end(), more.begin(), more.end());
        check (paired (notes) && peakOf (run (host, 5)) == 0.0f && host.notesSounding() == 0, "on and off once each, and none of them counts as a note of ours");

        // Nonsense from outside
        const float nan = std::nanf ("");
        host.sendEvent (space, 2, nullptr, 0, 0);
        host.sendEvent (space, 2, "abc", 3, 0);
        host.sendEvent (space, 99, three.data(), 16, 0);
        send ({ { nan, 0.0f, 1.0f, 0.1f }, { 1.0e30f, -50.0f, 90.0f, -1.0f } }, 0);
        send (std::vector<Play> (5000, { 60.0f, 0.0f, 0.1f, 0.1f }), 0);
        const float loud = peakOf (run (host, 30));
        notes = host.takeNotesOut();
        check (std::isfinite (loud) && notes.size() == 2 * 128 && paired (notes), "broken and oversized tables do no harm", (double) notes.size());

        // With notes of its own going on and off, some cut short
        set (host, "Grains", 20.0);
        std::vector<ClapHost::NoteOut> all;
        auto keep = [&] { const auto n = host.takeNotesOut(); all.insert (all.end(), n.begin(), n.end()); };

        for (int i = 0; i < 200; ++i)
        {
            if (i % 10 == 0) host.noteOn (40 + i % 37, 0.8, 0, 0);
            if (i % 90 == 89) host.panic();
            if (i % 7 == 0) send (three, i);
            run (host, 1);
            keep();
        }

        check (! paired (all), "some are still on now");
        host.setSampleRate (44100.0, error);
        keep();
        check (all.size() > 200 && paired (all), "when the plugin stops, those still on go off", (double) all.size());

        // An event of the plugin's own is not mistaken for a note when notes are dropped
        host.takeNotesOut();
        set (host, "Grains", 0.0);
        send (three, 0);
        host.panic();
        run (host, 1);
        check (host.takeNotesOut().size() == 3, "panic drops notes, not these events");
        host.unload();
        check (host.takeNotesOut().size() == 3 && ! send (three, 0), "nor is there anyone to take one after unloading");
    }

    void picture (HWND w, const wchar_t* file)
    {
        RECT r {};
        GetClientRect (w, &r);
        const auto screen = GetDC (nullptr);
        const auto dc = CreateCompatibleDC (screen);
        BITMAPINFO info {};
        info.bmiHeader = { sizeof (BITMAPINFOHEADER), r.right, -r.bottom, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
        void* pixels = nullptr;
        const auto bitmap = CreateDIBSection (dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        SelectObject (dc, bitmap);
        PrintWindow (w, dc, PW_CLIENTONLY | 2 /* PW_RENDERFULLCONTENT */);
        const DWORD size = (DWORD) (r.right * r.bottom * 4);
        BITMAPFILEHEADER head { 0x4d42, 54 + size, 0, 0, 54 };
        info.bmiHeader.biHeight = -r.bottom;

        if (FILE* f = _wfopen (file, L"wb"))
        {
            fwrite (&head, 14, 1, f);
            fwrite (&info.bmiHeader, 40, 1, f);
            fwrite (pixels, size, 1, f);
            fclose (f);
        }

        DeleteDC (dc);
        DeleteObject (bitmap);
        ReleaseDC (nullptr, screen);
    }

    void checkWindow (ClapHost& host)
    {
        auto rest = [&] { for (int i = 0; i < 40; ++i) { run (host, 1); Sleep (16); } };
        auto fits = [&] (int& w, int& h)
        {
            RECT r {};
            GetClientRect ((HWND) host.windowHandle(), &r);
            return childSize ((HWND) host.windowHandle(), w, h) == 1 && w > 0 && w == r.right && h == r.bottom;
        };
        std::string error;
        int w = 0, h = 0, w2 = 0, h2 = 0;

        check (host.windowHandle() == nullptr && host.openWindow (nullptr, error) && host.windowHandle() != nullptr, "the plugin's window opens");
        rest();
        check (fits (w, h), "the plugin fills it");
        std::printf ("      %d by %d at %u dpi\n", w, h, GetDpiForWindow ((HWND) host.windowHandle()));
        picture ((HWND) host.windowHandle(), L"window.bmp");

        host.noteOn (60, 0.8, 0, 0);
        check (peakOf (run (host, 60)) > 0.01f, "a note sounds with it open");

        const auto window = (HWND) host.windowHandle();
        RECT r {};
        GetWindowRect (window, &r);
        const auto moved = r;
        r.right -= 300;
        SendMessageW (window, WM_SIZING, WMSZ_RIGHT, (LPARAM) &r);
        SetWindowPos (window, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
        rest();
        const bool fitting = fits (w2, h2);
        check (fitting && w2 < w && std::abs ((double) w2 / h2 - (double) w / h) < 0.02, "dragging its side makes it smaller, in shape", w2);
        picture (window, L"window-small.bmp");

        PostMessageW (window, WM_CLOSE, 0, 0);
        rest();
        check (host.windowHandle() == nullptr && ! IsWindow (window), "its close button closes it");
        check (host.openWindow (nullptr, error), "and it opens again");
        rest();
        RECT again {};
        GetWindowRect ((HWND) host.windowHandle(), &again);
        check (again.left == moved.left && again.top == moved.top, "where it was");
    }

    int copiesLeft()
    {
        int n = 0;
        std::error_code ec;
        const auto mine = L"-" + std::to_wstring (GetCurrentProcessId()) + L"-";
        for (auto& f : std::filesystem::directory_iterator (std::filesystem::temp_directory_path() / L"ClapCHOP", ec))
            n += f.path().filename().wstring().find (mine) != std::wstring::npos;
        return n;
    }
}

int wmain (int argc, wchar_t** argv)
{
    wchar_t self[MAX_PATH] {};
    GetModuleFileNameW (nullptr, self, MAX_PATH);
    const std::wstring path = argc > 1 ? argv[1] : (std::filesystem::path (self).parent_path() / L"Swarm.clap").wstring();
    std::string error;
    ClapHost host;

    check (! host.load (L"C:\\no such.clap", 0, true, 48000.0, error) && ! error.empty(), "a missing file is an error, not a crash");
    check (! host.load (path, 99, true, 48000.0, error) && ! host.isLoaded(), "so is a plugin number the file does not have");
    error.clear();
    check (host.load (path, 0, true, 48000.0, error), "loads");

    if (! host.isLoaded())
        return std::printf ("%s\n", error.c_str()), 1;

    std::printf ("      %s %s, %s: %u in, %u out, latency %u, %d parameters\n", host.name().c_str(), host.version().c_str(), host.id().c_str(),
                 host.numInputs(), host.numOutputs(), host.latency(), (int) host.params().size());

    check (peakOf (run (host, 30)) < 1.0e-6f, "silent before a note");

    const auto note = host.noteOn (60, 0.8, 0, 0);
    check (peakOf (run (host, 60)) > 0.01f, "a note sounds");
    check (host.noteOff (note, 0) && ! host.noteOff (note, 0), "a note ends once");
    run (host, 240);
    const auto after = run (host, 30);
    check (peakOf (after) < 1.0e-4f, "and goes quiet", peakOf (after));

    // Where a note lands: the same note 0 and 1000 samples in, from the same start
    int onset[2] {};
    for (int i = 0; i < 2; ++i)
    {
        ClapHost fresh;
        fresh.load (path, 0, true, 48000.0, error);
        run (fresh, 10);
        fresh.noteOn (60, 0.8, 0, i * 1000);
        onset[i] = firstSound (run (fresh, 30));
    }
    std::printf ("      first sound at %d and %d\n", onset[0], onset[1]);
    check (onset[0] >= 0 && std::abs (onset[1] - onset[0] - 1000) <= 2, "a delay is kept to the sample, across blocks", onset[1] - onset[0]);

    // State
    set (host, "Brightness", 0.8);
    run (host, 5);
    check (value (host, "Brightness") == 0.8, "a parameter is set");
    std::vector<char> state;
    const bool saved = host.saveState (state);
    check (saved && ! state.empty(), "state is saved", (double) state.size());
    check (host.load (path, 0, true, 48000.0, error) && value (host, "Brightness") != 0.8, "loaded again, it is new");
    check (host.loadState (state) && value (host, "Brightness") == 0.8, "and has its state back");

    // A note's own tuning, by the strongest partial's frequency
    double hz[2] {};
    for (int i = 0; i < 2; ++i)
    {
        ClapHost fresh;
        fresh.load (path, 0, true, 48000.0, error);
        fresh.loadState (state);
        run (fresh, 10);
        const auto id = fresh.noteOn (60, 0.8, 0, 0);
        fresh.noteExpression (id, CLAP_NOTE_EXPRESSION_TUNING, i * 7.0, 0);
        hz[i] = strongest (run (fresh, 90));
    }
    const double semitones = 12.0 * std::log2 (hz[1] / hz[0]);
    std::printf ("      strongest at %.1f and %.1f Hz\n", hz[0], hz[1]);
    check (std::abs (semitones - 7.0) < 0.2, "a tuning of 7 raises the note by 7 semitones", semitones);

    // Two at once
    {
        ClapHost second;
        check (second.load (path, 0, true, 48000.0, error) && value (second, "Brightness") != 0.8, "a second one has settings of its own");
        second.noteOn (60, 0.8, 0, 0);
        check (peakOf (run (second, 60)) > 0.01f && peakOf (run (host, 5)) < 1.0e-4f, "and only it plays its note");
    }

    checkVoices (path);
    checkInputs (path);
    checkReadOnly (path, state);
    checkPlayhead();
    checkTransport (path);
    checkParams (path, state);
    checkCustomEvents (path);
    checkGrains (path);
    checkBothWays (path);
    checkWindow (host);

    check (host.setSampleRate (44100.0, error), "runs at another sample rate");
    host.noteOn (60, 0.8, 0, 0);
    check (peakOf (run (host, 60, 735)) > 0.01f, "and sounds there");

    check (copiesLeft() == 1, "two instances share one copy of the file", copiesLeft());
    host.unload();
    pump();
    check (copiesLeft() == 0, "unloading frees the file and deletes the copy", copiesLeft());

    for (int i = 0; i < 10; ++i)
    {
        host.load (path, 0, true, 48000.0, error);
        host.noteOn (60, 0.8, 0, 0);
        std::string ignored;
        host.openWindow (nullptr, ignored);
        run (host, 10);
    }
    check (host.isLoaded() && peakOf (run (host, 30)) > 0.01f, "ten reloads while sounding with the window open, and it still plays");
    host.unload();
    check (copiesLeft() == 0, "with nothing left behind", copiesLeft());

    std::printf (failures == 0 ? "ALL CHECKS PASSED\n" : "%d FAILED\n", failures);
    return failures;
}
