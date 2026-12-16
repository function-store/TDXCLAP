// Where the music is, for the plugin: follows a timeline that moves in frames, to the sample, or runs by itself.
// Knows nothing of TouchDesigner.
#pragma once

#include "ClapHost.h"

class Playhead
{
public:
    // What the timeline says at the start of a cook
    struct Timeline
    {
        bool playing = true;
        double seconds = 0.0, frame = 1.0 / 60.0; // where it is, and how long one of its frames lasts
        double tempo = 120.0;
        int numerator = 4, denominator = 4;
    };

    // For the next `samples`. follow: keep to the timeline's place. Otherwise only its tempo, signature and playing count
    ClapHost::Transport next (const Timeline& t, bool follow, int samples, double rate);

    void restart() { seconds = beats = 0.0; }

private:
    double seconds = 0.0, beats = 0.0;
};
