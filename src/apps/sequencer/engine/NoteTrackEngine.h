#pragma once

#include "TrackEngine.h"
#include "SequenceState.h"
#include "SortedQueue.h"
#include "Groove.h"
#include "RecordHistory.h"
#include "model/NoteSequence.h"
#include "StepRecorder.h"

class NoteTrackEngine : public TrackEngine {
public:
    NoteTrackEngine(Engine &engine, Model &model, Track &track, const TrackEngine *linkedTrackEngine) :
        TrackEngine(engine, model, track, linkedTrackEngine),
        _noteTrack(track.noteTrack())
    {
        reset();
    }

    virtual Track::TrackMode trackMode() const override { return Track::TrackMode::Note; }

    virtual void reset() override;
    virtual void restart() override;
    virtual void releaseGates() override;
    virtual TickResult tick(uint32_t tick) override;
    virtual void update(float dt) override;

    virtual void changePattern() override;

    virtual void monitorMidi(uint32_t tick, const MidiMessage &message) override;
    virtual void clearMidiMonitoring() override;

    virtual const TrackLinkData *linkData() const override { return &_linkData; }

    virtual bool activity() const override { return _activity; }
    virtual bool gateOutput(int index) const override { return _gateOutput; }
    virtual float cvOutput(int index) const override { return _cvOutput; }
    virtual float sequenceProgress() const override {
        return _currentStep < 0 ? 0.f : float(_currentStep - _sequence->firstStep()) / (_sequence->lastStep() - _sequence->firstStep());
    }

    const NoteSequence &sequence() const { return *_sequence; }
    bool isActiveSequence(const NoteSequence &sequence) const { return &sequence == _sequence; }

    int currentStep() const { return _currentStep; }
    // VEL / MOD playheads: step (-1 = not started) and position in the step (0..1)
    int velModStep(VelModSection::Kind kind) const { return _velMod.started ? _velMod.heads[int(kind)].step : -1; }
    float velModFraction(VelModSection::Kind kind) const { return velModFraction(int(kind), velModDiv(int(kind))); }
    int currentRecordStep() const { return _stepRecorder.stepIndex(); }
    void setCurrentRecordStep(int value) {
        _stepRecorder.setStepIndex(value);
    }

    void setMonitorStep(int index);

    Types::PlayMode playMode() const { return _noteTrack.playMode(); }

    SequenceState sequenceState() {
        return _sequenceState;
    }


private:
    // gateOnly: retrigger the gate pattern but keep the CV (used while the mux section is frozen)
    void triggerStep(uint32_t tick, uint32_t divisor, bool nextStep, bool gateOnly = false);
    void triggerStep(uint32_t tick, uint32_t divisor);
    void recordStep(uint32_t tick, uint32_t divisor);
    int noteFromMidiNote(uint8_t midiNote) const;

    // gate freeze mode of the step the track plays at the given sequence position (rotation applied)
    NoteSequence::GateFreezeMode gateFreezeMode(int sequenceStep) const;

    bool fill() const {
        return (_noteTrack.fillMuted() || !TrackEngine::mute()) ? TrackEngine::fill() : false;
    }

    NoteTrack &_noteTrack;

    TrackLinkData _linkData;

    NoteSequence *_sequence;
    const NoteSequence *_fillSequence;

    uint32_t _freeRelativeTick;
    SequenceState _sequenceState;
    int _currentStep;
    bool _prevCondition;

    int _monitorStepIndex = -1;

    RecordHistory _recordHistory;
    bool _monitorOverrideActive = false;
    StepRecorder _stepRecorder;

    bool _activity;
    bool _gateOutput;
    float _cvOutput;
    float _cvOutputTarget;
    bool _slideActive;
    unsigned int _currentStageRepeat;

    // Gate Freeze (doc/GATE_FREEZE_SPEC.md, 1): mux pulses on the current step (1 = arrival), counting frozen pulses
    uint16_t _freezeHit = 0;
    // linked track: last sequence position of the linked track, to tell a held step from a new one
    int _linkedLastStep = -1;
    // set while triggering a step whose gate is filtered out by gate freeze (CV still updates)
    bool _gateMuted = false;

    // VEL / MOD (tracks 1-4, doc/VEL_MOD_SHAPES_DIV_SPEC.md, 3 and 4): each curve has its own playhead on the track's
    // clock. Internal mux: one step every clock value * 8 * curve mux div ticks (like a track). Received mux notes:
    // every curve mux div received pulses. Own clock: every curve mux div track steps.
    // Freeze holds the curves from the track's first held step to its next new step, so they stay aligned with the
    // notes; loops of 2+ replay them from where they were at the start of the loop's first step.
    enum class VelModEvent : uint8_t {
        None,       // no track step on this tick
        Advance,    // the track moved to a new step
        Hold,       // frozen: the track held its step
        LoopStart,  // first step of a pass of a loop of 2+
        LoopStep,   // any other looped step
    };

    struct VelModHead {
        uint16_t ticks = 0;     // since the start of the step
        uint8_t step = 0;
        uint8_t pulses = 0;     // pulses since the start of the step; internal mux: 1 = the step has ended (while held)
    };
    typedef std::array<VelModHead, int(VelModSection::Kind::Last)> VelModHeads;

    struct VelModState {
        VelModHeads heads;
        VelModHeads returnHeads;                                // where the curves were when the loop (jump ahead: the freeze) started
        std::array<VelModHeads, LoopHistorySize> history;       // at the start of the last steps played, oldest first
        uint8_t historyCount = 0;
        bool started : 1;
        bool hold : 1;
        bool looping : 1;
        bool ahead : 1;                                         // jump ahead: returnHeads keep moving while frozen
    };
    // a step pulse while frozen: holds the step or plays the loop. Returns None if the track has to advance (not started,
    // or on a step with gate freeze NF)
    VelModEvent holdStep(uint32_t tick, uint32_t interval);
    // jump ahead: moves the position to continue from on by one step
    void advanceAhead();

    VelModState _velMod;
    uint32_t _velModPeriod = 1;     // ticks of one step at curve mux div 1

    void updateVelMod(VelModEvent event, uint32_t trackDivisor);
    void advanceVelMod(VelModHeads &heads, bool internal, bool pulse);
    void endHeldVelModSteps(bool internal);
    void restartVelMod() { _velMod.heads = VelModHeads(); _velMod.started = _velMod.hold = _velMod.looping = _velMod.ahead = false; }
    int velModDiv(int kind) const;
    const VelModSection::Settings &velModSettings(int kind) const;
    float velModFraction(int kind, int muxDiv) const;

    struct Gate {
        uint32_t tick;
        bool gate;
    };

    struct GateCompare {
        bool operator()(const Gate &a, const Gate &b) {
            return a.tick < b.tick;
        }
    };

    SortedQueue<Gate, 16, GateCompare> _gateQueue;

    struct Cv {
        uint32_t tick;
        float cv;
        bool slide;
    };

    struct CvCompare {
        bool operator()(const Cv &a, const Cv &b) {
            return a.tick < b.tick;
        }
    };

    SortedQueue<Cv, 16, CvCompare> _cvQueue;
};
