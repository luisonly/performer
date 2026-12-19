#pragma once

#include <cstdint>

class Project;

// SD Random (doc/SD_RANDOM_SPEC.md): randomizes several tracks at once with the existing Random generator, at full
// range (scale 10, no smoothing).
// - Note tracks 1-4: gates (density = the generator's bias), VEL and MOD shape / min / max. Notes are never touched.
// - Curve tracks 5-8: shape / min / max of each step (any of the curve shapes).
// Only each track's playing pattern and only its active step range (first to last step) change; min <= max on every
// step it writes. A track of the wrong type is skipped.
namespace SdRandom {

    static constexpr int DefaultDensity = 50;   // gate density in %, 0-100 in steps of 10

    // tracks 1-4 must be note tracks, tracks 5-8 curve tracks
    bool trackAvailable(const Project &project, int trackIndex);
    uint8_t availableTracks(const Project &project);

    // a new base seed for every run: ticks (os::ticks(), the time of the confirm press) mixed with a run counter, so
    // two runs never get the same seed
    uint32_t newBaseSeed(uint32_t ticks);

    // seed of one track, derived from the run's base seed: differs for every track
    uint32_t trackSeed(uint32_t baseSeed, int trackIndex);

    // randomizes the selected (bit n = track n + 1) available tracks
    void randomize(Project &project, uint8_t tracks, uint32_t baseSeed, int density);

} // namespace SdRandom
