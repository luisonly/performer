#pragma once

#include "Config.h"

#include "EngineState.h"
#include "MidiPort.h"
#include "SequenceState.h"

#include "model/Model.h"

#include "core/midi/MidiMessage.h"
#include "core/utils/EnumUtils.h"

#include <cstdint>

class Engine;
class SequenceState;

struct TrackLinkData {
    uint32_t divisor;
    uint32_t relativeTick;
    SequenceState *sequenceState;
};

#if CONFIG_ENABLE_SANITIZE
# define SANITIZE_TRACK_MODE(_actual_, _expected_) ASSERT(_actual_ == _expected_, "invalid track mode");
#else // CONFIG_ENABLE_SANITIZE
# define SANITIZE_TRACK_MODE(_actual_, _expected_) {}
#endif // CONFIG_ENABLE_SANITIZE

class TrackEngine {
public:
    // Set of updates resulting from calling tick().
    enum TickResult {
        NoUpdate    = 0,
        CvUpdate    = (1<<0),
        GateUpdate  = (1<<1),
    };

    TrackEngine(Engine &engine, Model &model, Track &track, const TrackEngine *linkedTrackEngine) :
        _engine(engine),
        _model(model),
        _track(track),
        _trackState(model.project().playState().trackState(track.trackIndex())),
        _linkedTrackEngine(linkedTrackEngine)
    {
        changePattern();
    }

    const TrackEngine *linkedTrackEngine() const { return _linkedTrackEngine; }
    void setLinkedTrackEngine(const TrackEngine *linkedTrackEngine) {
        _linkedTrackEngine = linkedTrackEngine;
    }

    template<typename T>
    const T &as() const {
        SANITIZE_TRACK_MODE(_track.trackMode(), trackMode());
        return *static_cast<const T *>(this);
    }

    template<typename T>
    T &as() {
        SANITIZE_TRACK_MODE(_track.trackMode(), trackMode());
        return *static_cast<T *>(this);
    }

    virtual Track::TrackMode trackMode() const = 0;

    // sequencer control

    virtual void reset() = 0;
    virtual void restart() = 0;
    // turn the gate output off now and drop pending gate events (MuxSlave stop / timeout)
    virtual void releaseGates() {}
    virtual TickResult tick(uint32_t tick) = 0;
    virtual void update(float dt) = 0;

    virtual void changePattern() {}

    virtual bool receiveMidi(MidiPort port, const MidiMessage &message) { return false; }
    virtual void monitorMidi(uint32_t tick, const MidiMessage &message) {}
    virtual void clearMidiMonitoring() {}

    virtual const TrackLinkData *linkData() const { return nullptr; }

    // track output

    virtual bool activity() const = 0;
    virtual bool gateOutput(int index) const = 0;
    virtual float cvOutput(int index) const = 0;

    virtual float sequenceProgress() const { return -1.f; }

    // helpers

    bool isSelected() const { return _model.project().selectedTrackIndex() == _track.trackIndex(); }

    // swing is not applied to tracks clocked by the mux section (not in scope for v1)
    int swing() const { return usesMuxClock() ? 50 : _model.project().swing(); }

    // true if this track is clocked by the mux section, either directly or through the track it links to
    bool usesMuxClock() const {
        if (_linkedTrackEngine && _linkedTrackEngine->linkData()) {
            return _linkedTrackEngine->usesMuxClock();
        }
        return _track.followsMux();
    }

    // true if this track is a Mux Ext track (itself or through the track it links to)
    bool usesExtMux() const {
        if (_linkedTrackEngine && _linkedTrackEngine->linkData()) {
            return _linkedTrackEngine->usesExtMux();
        }
        return _track.followsMuxExt();
    }

    // see MuxEngine::trackLoopGeneration(), also called by the mux engine on every tick
    uint8_t muxLoopGeneration() const;

    // true if this track follows the received mux notes: any mux track in MuxSlave, Mux Ext tracks otherwise
    // (doc/STUTTER_LOOP_SPEC.md, 7)
    bool usesRemoteMux() const;

    int pattern() const { return _trackState.pattern(); }

    // mux debug page: received pulses towards the next step (MuxSlave), and steps taken on the mux clock
    int muxPulseCount() const { return _muxPulseCount; }
    uint32_t muxSteps() const { return _muxSteps; }

    // mux loop (doc/STUTTER_LOOP_SPEC.md, 2): true while this track plays a loop of 2 or more steps, and the
    // current pass (1 = first), which is the gate freeze hit of every looped step
    bool muxMultiLoop() const { return _loop.active && _loop.length >= 2; }
    int muxLoopPass() const { return _loop.pass; }
    // the loop of this track, or of the track it links to: position in the loop (0 = first step of a pass) and steps
    // from the loop's first step to the newest step of the history
    bool muxLoopActive() const { return loopTrack()._loop.active; }
    int muxLoopPosition() const { return loopTrack()._loop.pos; }
    int muxLoopHistoryAge() const { const auto &loop = loopTrack()._loop; return loop.historyCount - 1 - loop.start; }
    bool mute() const { return _trackState.mute(); }
    bool fill() const { return _trackState.fill(); }
    int fillAmount() const { return _trackState.fillAmount(); }

protected:
    // tracks on their own clock: ticks since transport start or the last pattern reset
    uint32_t ownTick(uint32_t tick) const;

    // mux clock (see doc/mux section spec.md, 5.2 - 5.4)

    enum class MuxStep {
        None,       // no step this tick
        Advance,    // advance to the next step and trigger it
        Hold,       // freeze is on: keep the position and retrigger the held step's gate
    };

    // call once per engine tick when usesMuxClock() and the track is not linked.
    // the interval is recomputed every tick from the current clock value, so rate changes apply immediately.
    MuxStep muxTick();

    // restart the mux clock, the next muxTick() triggers a step
    void resetMuxClock() {
        _muxCounter = 0;
        _muxPulseCount = 0;
        _muxStarted = false;
    }

    // true while this track is frozen (also on its own clock)
    bool muxFrozen() const;
    // freeze return (doc/PATTERN_SYNC_SPEC.md, 5): after a freeze the track continues where it would be without it. Set
    // per track (linked: of the track it links to). A change during a freeze affects the steps still to come.
    bool freezeJumpAhead() const;

    // mux loops (doc/STUTTER_LOOP_SPEC.md, 2). Loop 1 is the classic freeze and is played by each engine's own hold
    // code; a loop of 2-8 replays the last steps played. Fresh Loop 1 freezes don't use this state at all.
    static constexpr int LoopHistorySize = 8;

    struct MuxLoop {
        uint8_t history[LoopHistorySize];  // last steps played, oldest first
        uint8_t historyCount = 0;
        bool active = false;
        uint8_t start = 0;          // history index of the first loop step
        uint8_t length = 0;         // steps in the loop (1 = hold the step at start)
        uint8_t pos = 0;            // loop position played last
        uint16_t pass = 0;          // current pass, 1 = first
        uint32_t generation = 0;    // muxLoopGeneration() the loop belongs to
        SequenceState returnState;  // position when the loop started: the track continues after it
        uint8_t returnStageRepeat = 1;
        bool ahead = false;         // jump ahead: returnState keeps moving while frozen, also in a classic freeze
        uint16_t held = 0;          // resume, aligned on its own clock: steps held since the last reset
    };

    enum class LoopStep {
        None,       // no loop: the engine plays the pulse as before (advance, or classic Loop 1 hold)
        Hold,       // loop of 1 (a loop shortened to 1 step): hold the step now set in the sequence state
        Play,       // loop of 2+: play the step now set in the sequence state (a full step, not a retrigger)
    };

    // call on a Hold pulse, with the loop length this track uses (1 for tracks that only hold) and whether the
    // current step may start a loop (false on a note track's NF step: the track keeps advancing). Sets the sequence
    // state to the step to play.
    LoopStep muxLoopHold(SequenceState &state, int loopLength, bool canStart, uint8_t stageRepeat);
    // jump ahead: call on every held pulse before muxLoopHold(). Returns true if the engine has to move
    // _loop.returnState (and returnStageRepeat) on by one step
    bool muxHoldAhead(const SequenceState &state, uint8_t stageRepeat);
    // call on an Advance pulse before advancing: ends a running loop, restoring the position it started from (jump
    // ahead: where the track would be without the freeze).
    // Returns true if the position was restored (the stage repeat to continue with is in _loop.returnStageRepeat).
    bool muxLoopEnd(SequenceState &state);
    // call after advancing to a new step
    void muxLoopPush(int step);
    // transport start: history cleared
    void muxLoopReset() { _loop = MuxLoop(); }
    // mux reset (tracks back to step 1): a running loop ends, the history is kept
    void muxLoopStop() { _loop.active = false; _loop.ahead = false; _loop.held = 0; }
    // loop length the mux section asks for (1-8)
    int muxLoopLength() const;

    MuxLoop _loop;

    const TrackEngine &loopTrack() const {
        return _linkedTrackEngine && _linkedTrackEngine->linkData() ? _linkedTrackEngine->loopTrack() : *this;
    }

    // ticks since the last mux step and current interval (in engine ticks)
    uint32_t _muxCounter = 0;
    uint32_t _muxInterval = 1;
    bool _muxStarted = false;
    // MuxSlave: received pulses since the last step
    uint8_t _muxPulseCount = 0;
    uint32_t _muxSteps = 0;

    Engine &_engine;
    Model &_model;
    Track &_track;
    const PlayState::TrackState &_trackState;
    const TrackEngine *_linkedTrackEngine;
};

ENUM_CLASS_OPERATORS(TrackEngine::TickResult)

#undef SANITIZE_TRACK_MODE
