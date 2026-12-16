// Notes and modulation from tables of numbers, such as CHOPs: what the operator's Voices and Modulation inputs do.
// Knows nothing of TouchDesigner.
#pragma once

#include "ClapHost.h"

#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Channels of the same length. They have to stay alive during apply()
struct Table
{
    std::vector<std::string> names;
    std::vector<const float*> data;
    int samples = 0;
};

// Which of a table's channels go to which of the plugin's parameters
class ParamColumns
{
public:
    struct Column { clap_id id; const float* data; };

    // Channels are matched by name, with case, spaces and punctuation left aside. `reserved` are not parameters
    void find (const ClapHost& host, const Table& t, const std::vector<std::string>& reserved, bool perNote);
    void clear() { known = false; }

    std::vector<Column> columns;
    std::string problem; // a channel that goes nowhere, or empty

private:
    struct Match { size_t channel; clap_id id; };
    bool known = false;
    std::vector<std::string> names;
    std::vector<Match> matches;
};

// One sample for each voice. Channels:
//   Id        which voice the sample is, when samples change places. Without it, the sample's index
//   Gate      above 0 the voice has a note. Without it, for as long as the sample is there
//   Key, Velocity, Channel   read when the note starts. 60, 1 and 0 without them
//   and any parameter the plugin can modulate for one note: added for this voice alone, also while it fades
class VoiceInput
{
public:
    void apply (ClapHost& host, const Table& t);
    const std::string& problem() const { return params.problem; }

private:
    struct Voice
    {
        int32_t note = -1;
        bool gate = false;
        int64_t seen = 0;
        std::vector<std::pair<clap_id, double>> sent;
    };

    void modulate (ClapHost& host, Voice& v, int sample);

    ParamColumns params;
    std::unordered_map<int, Voice> voices;
    int64_t round = 0, generation = -1;
};

// One channel for each parameter, added to it for every note. The table's samples are spread over the block of audio,
// with at most one event every 64 samples of it
class ModulationInput
{
public:
    void apply (ClapHost& host, const Table& t, int blockSamples);
    const std::string& problem() const { return params.problem; }

private:
    ParamColumns params;
    std::vector<std::pair<clap_id, double>> sent;
    int64_t generation = -1;
};
