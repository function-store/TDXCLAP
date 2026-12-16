#include "Playhead.h"

#include <algorithm>
#include <cmath>

ClapHost::Transport Playhead::next (const Timeline& t, bool follow, int samples, double rate)
{
    const double tempo = std::clamp (t.tempo, 1.0, 999.0);

    // The timeline moves a frame at a time, the sound in samples: small differences are left alone, so that the beat runs
    // evenly. A jump, such as its loop or a click in it, is followed. Between jumps beats are counted on, so a change of
    // tempo does not move the music to another place
    const double allowed = t.playing ? 3.0 * t.frame : 1.0e-6;

    if (follow && std::abs (t.seconds - seconds) > allowed)
    {
        seconds = std::max (0.0, t.seconds);
        beats = seconds * tempo / 60.0;
    }

    const ClapHost::Transport now { t.playing, tempo, std::clamp (t.numerator, 1, 64), std::clamp (t.denominator, 1, 64), seconds, beats };

    if (t.playing && rate > 0.0)
    {
        seconds += samples / rate;
        beats += samples / rate * tempo / 60.0;
    }

    return now;
}
