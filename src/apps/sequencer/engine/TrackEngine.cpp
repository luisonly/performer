#include "TrackEngine.h"

#include "Engine.h"

bool TrackEngine::usesRemoteMux() const {
    return usesMuxClock() && (_engine.muxEngine().remote() || usesExtMux());
}

uint32_t TrackEngine::ownTick(uint32_t tick) const {
    return tick - _engine.muxEngine().trackOrigin();
}

TrackEngine::MuxStep TrackEngine::muxTick() {
    const auto &muxEngine = _engine.muxEngine();
    bool remoteTrack = usesRemoteMux();
    _muxInterval = muxEngine.interval(_track.muxDiv(), remoteTrack);

    if (remoteTrack) {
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
        return muxEngine.trackFrozen(true) ? MuxStep::Hold : MuxStep::Advance;
    }

    if (_muxStarted && ++_muxCounter < _muxInterval) {
        return MuxStep::None;
    }

    _muxCounter = 0;
    _muxStarted = true;
    ++_muxSteps;
    return muxEngine.trackFrozen(false) ? MuxStep::Hold : MuxStep::Advance;
}

bool TrackEngine::muxFrozen() const {
    return _engine.muxEngine().trackFrozen(usesRemoteMux());
}

int TrackEngine::muxLoopLength() const {
    return _engine.muxEngine().trackLoopLength(usesRemoteMux());
}

TrackEngine::LoopStep TrackEngine::muxLoopHold(SequenceState &state, int loopLength, bool canStart, uint8_t stageRepeat) {
    uint32_t generation = _engine.muxEngine().trackLoopGeneration(usesRemoteMux());
    loopLength = clamp(loopLength, 1, LoopHistorySize);

    if (!_loop.active) {
        // a fresh Loop 1 is the classic freeze, played by the engine; a loop needs a step to start on
        if (loopLength < 2 || !canStart || state.step() < 0 || _loop.historyCount == 0) {
            return LoopStep::None;
        }
        // the last loopLength steps played, ending with the current one
        _loop.active = true;
        _loop.returnState = state;
        _loop.returnStageRepeat = stageRepeat;
        _loop.length = std::min<int>(loopLength, _loop.historyCount);
        _loop.start = _loop.historyCount - _loop.length;
        _loop.pos = 0;
        _loop.pass = 1;
        _loop.generation = generation;
    } else if (generation != _loop.generation) {
        // new length or new loop values while looping: the last steps of the history ending at the step now playing
        // (the track still continues after the step the first loop started on)
        int current = _loop.start + _loop.pos;
        _loop.length = std::min(loopLength, current + 1);
        _loop.start = current + 1 - _loop.length;
        _loop.pos = 0;
        _loop.pass = 1;
        _loop.generation = generation;
    } else {
        if (++_loop.pos >= _loop.length) {
            _loop.pos = 0;
            _loop.pass = std::min(_loop.pass + 1, 0xffff);
        }
    }

    state.setStep(_loop.history[_loop.start + _loop.pos]);
    return _loop.length >= 2 ? LoopStep::Play : LoopStep::Hold;
}

bool TrackEngine::muxLoopEnd(SequenceState &state) {
    if (!_loop.active) {
        return false;
    }
    _loop.active = false;
    state = _loop.returnState;
    return true;
}

void TrackEngine::muxLoopPush(int step) {
    if (step < 0) {
        return;
    }
    if (_loop.historyCount == LoopHistorySize) {
        for (int i = 1; i < LoopHistorySize; ++i) {
            _loop.history[i - 1] = _loop.history[i];
        }
        --_loop.historyCount;
    }
    _loop.history[_loop.historyCount++] = step;
}
