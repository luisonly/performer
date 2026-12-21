#include "TrackEngine.h"

#include "Engine.h"

TrackEngine::MuxStep TrackEngine::muxTick() {
    const auto &muxEngine = _engine.muxEngine();
    _muxInterval = muxEngine.interval(_track.muxDiv());

    if (muxEngine.remote()) {
        // MuxSlave: a step every mux div received pulses, the first pulse after a (re)start plays the first step
        ++_muxCounter;
        if (!muxEngine.remotePulse()) {
            return MuxStep::None;
        }
        if (_muxStarted && ++_muxPulseCount < _track.muxDiv()) {
            return MuxStep::None;
        }
        _muxPulseCount = 0;
        _muxCounter = 0;
        _muxStarted = true;
        ++_muxSteps;
        return muxEngine.frozen() ? MuxStep::Hold : MuxStep::Advance;
    }

    if (_muxStarted && ++_muxCounter < _muxInterval) {
        return MuxStep::None;
    }

    _muxCounter = 0;
    _muxStarted = true;
    ++_muxSteps;
    return muxEngine.frozen() ? MuxStep::Hold : MuxStep::Advance;
}

bool TrackEngine::muxFrozen() const {
    return _engine.muxEngine().frozen();
}
