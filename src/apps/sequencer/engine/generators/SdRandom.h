#pragma once

#include "model/SdRandomOptions.h"

#include <cstdint>

class Project;

// SD Random (doc/SD_RANDOM_SPEC.md, options: doc/VEL_MOD_SHAPES_DIV_SPEC.md, 5): randomizes several tracks at once, each
// one by its options.
// - Note tracks 1-4: gates (density), notes (the Range Random generator, off by default), VEL and MOD shape / min / max.
// - Curve tracks 5-8: shape / min / max of each step.
// Only each track's playing pattern and only its active step range (VEL / MOD: 1 to their length) change; min <= max on
// every step it writes. A track of the wrong type is skipped. Shapes are picked from the enabled ones, each equally
// often; with none enabled the shapes stay.
namespace SdRandom {

    // tracks 1-4 must be note tracks, tracks 5-8 curve tracks
    bool trackAvailable(const Project &project, int trackIndex);
    uint8_t availableTracks(const Project &project);

    // a new base seed for every run: ticks (os::ticks(), the time of the confirm press) mixed with a run counter, so
    // two runs never get the same seed
    uint32_t newBaseSeed(uint32_t ticks);

    // seed of one track, derived from the run's base seed: differs for every track
    uint32_t trackSeed(uint32_t baseSeed, int trackIndex);

    // randomizes the selected (bit n = track n + 1) available tracks
    void randomize(Project &project, uint8_t tracks, uint32_t baseSeed, const SdRandomOptions &options);

} // namespace SdRandom
