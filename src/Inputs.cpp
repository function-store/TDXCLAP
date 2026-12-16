#include "Inputs.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace
{
    // "Filter Cutoff" and "Filter_Cutoff" are the same: a CHOP channel's name has no spaces
    std::string plain (const std::string& s)
    {
        std::string out;

        for (unsigned char c : s)
            if (std::isalnum (c))
                out += (char) std::tolower (c);

        return out;
    }

    const float* channel (const Table& t, const char* name)
    {
        for (size_t i = 0; i < t.names.size(); ++i)
            if (plain (t.names[i]) == plain (name))
                return t.data[i];

        return nullptr;
    }

    int whole (float x, int low, int high) { return std::isfinite (x) ? (int) std::lround (std::clamp (x, (float) low, (float) high)) : low; }

    // Is this something new to send for that parameter? Then it is taken as sent
    bool isNews (std::vector<std::pair<clap_id, double>>& sent, clap_id id, double value)
    {
        const auto it = std::find_if (sent.begin(), sent.end(), [=] (auto& s) { return s.first == id; });

        if (it == sent.end())
        {
            sent.emplace_back (id, value);
            return value != 0.0;
        }

        return std::exchange (it->second, value) != value;
    }

    // The parameters that had a channel and have none any more
    std::vector<clap_id> takeGone (std::vector<std::pair<clap_id, double>>& sent, const std::vector<ParamColumns::Column>& columns)
    {
        std::vector<clap_id> gone;

        for (auto& s : sent)
            if (std::none_of (columns.begin(), columns.end(), [&] (auto& c) { return c.id == s.first; }))
                gone.push_back (s.first);

        sent.erase (std::remove_if (sent.begin(), sent.end(), [&] (auto& s)
                    { return std::find (gone.begin(), gone.end(), s.first) != gone.end(); }), sent.end());
        return gone;
    }
}

//==============================================================================
void ParamColumns::find (const ClapHost& host, const Table& t, const std::vector<std::string>& reserved, bool perNote)
{
    if (! known || names != t.names)
    {
        known = true;
        names = t.names;
        matches.clear();
        problem.clear();
        const auto all = host.params();

        for (size_t i = 0; i < names.size(); ++i)
        {
            const auto name = plain (names[i]);

            if (std::any_of (reserved.begin(), reserved.end(), [&] (auto& r) { return plain (r) == name; }))
                continue;

            const auto p = std::find_if (all.begin(), all.end(), [&] (auto& x) { return plain (x.name) == name; });

            if (p == all.end())
                problem = "The plugin has no parameter for the channel " + names[i];
            else if ((p->flags & (perNote ? CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID : CLAP_PARAM_IS_MODULATABLE)) == 0)
                problem = p->name + (perNote ? " cannot be modulated for one note" : " cannot be modulated");
            else if (std::none_of (matches.begin(), matches.end(), [&] (auto& m) { return m.id == p->id; }))
                matches.push_back ({ i, p->id });
        }
    }

    columns.clear();

    for (auto& m : matches)
        columns.push_back ({ m.id, t.data[m.channel] });
}

//==============================================================================
void VoiceInput::apply (ClapHost& host, const Table& t)
{
    if (! host.isLoaded())
        return;

    // Another plugin, or the same one started anew: its notes are gone
    if (generation != host.generation())
    {
        generation = host.generation();
        voices.clear();
        params.clear();
    }

    params.find (host, t, { "Id", "Gate", "Key", "Velocity", "Channel" }, true);

    const auto* id = channel (t, "Id");
    const auto* gate = channel (t, "Gate");
    const auto* key = channel (t, "Key");
    const auto* velocity = channel (t, "Velocity");
    const auto* midiChannel = channel (t, "Channel");
    ++round;

    for (int i = 0; i < t.samples; ++i)
    {
        const int voice = id != nullptr ? whole (id[i], -(1 << 24), 1 << 24) : i; // a float holds no larger whole numbers
        auto& v = voices[voice];

        if (v.seen == round)
            continue; // two samples with one id: the first counts

        v.seen = round;
        const bool on = gate == nullptr || gate[i] > 0.0f;

        if (on && ! v.gate)
        {
            const double loud = velocity != nullptr && std::isfinite (velocity[i]) ? std::clamp ((double) velocity[i], 0.0, 1.0) : 1.0;
            v.note = host.noteOn (key != nullptr ? whole (key[i], 0, 127) : 60, loud,
                                  midiChannel != nullptr ? whole (midiChannel[i], 0, 15) : 0, 0, voice);
            v.sent.clear();
        }
        else if (! on && v.gate)
            host.noteOff (v.note, 0);

        v.gate = on;

        if (v.note >= 0)
            modulate (host, v, i);
    }

    for (auto it = voices.begin(); it != voices.end();)
    {
        if (it->second.seen == round)
        {
            ++it;
            continue;
        }

        if (it->second.gate) // its sample is gone
            host.noteOff (it->second.note, 0);

        it = voices.erase (it);
    }
}

void VoiceInput::modulate (ClapHost& host, Voice& v, int sample)
{
    if (! host.isSounding (v.note))
    {
        v.note = -1;
        return;
    }

    for (auto gone : takeGone (v.sent, params.columns))
        host.paramMod (gone, 0.0, v.note, 0);

    for (auto& c : params.columns)
        if (std::isfinite (c.data[sample]) && isNews (v.sent, c.id, c.data[sample]))
            host.paramMod (c.id, c.data[sample], v.note, 0);
}

//==============================================================================
void ModulationInput::apply (ClapHost& host, const Table& t, int blockSamples)
{
    if (! host.isLoaded())
        return;

    if (generation != host.generation())
    {
        generation = host.generation();
        sent.clear();
        params.clear();
    }

    params.find (host, t, {}, false);

    for (auto gone : takeGone (sent, params.columns))
        host.paramMod (gone, 0.0, -1, 0);

    constexpr int64_t kApart = 64;

    for (auto& c : params.columns)
    {
        int64_t next = 0;

        for (int i = 0; i < t.samples; ++i)
        {
            const int64_t at = (int64_t) i * blockSamples / t.samples;

            if (at < next || ! std::isfinite (c.data[i]))
                continue;

            next = at + kApart;

            if (isNews (sent, c.id, c.data[i]))
                host.paramMod (c.id, c.data[i], -1, at);
        }
    }
}
