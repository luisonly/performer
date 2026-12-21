#pragma once

#include "Config.h"

#include "EngineState.h"
#include "MidiPort.h"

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

    int pattern() const { return _trackState.pattern(); }

    // mux debug page: received pulses towards the next step (MuxSlave), and steps taken on the mux clock
    int muxPulseCount() const { return _muxPulseCount; }
    uint32_t muxSteps() const { return _muxSteps; }
    bool mute() const { return _trackState.mute(); }
    bool fill() const { return _trackState.fill(); }
    int fillAmount() const { return _trackState.fillAmount(); }

protected:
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

    // true while the mux section's freeze sequence is on
    bool muxFrozen() const;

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
