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
    // VEL / MOD position in the current step (0..1)
    float velModFraction() const { return std::min(1.f, float(_velModTick) / _velModInterval); }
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

    // VEL / MOD (tracks 1-4): position in the current step, on the note playhead; held while frozen
    uint32_t _velModTick = 0;
    uint32_t _velModInterval = 1;
    bool _velModHold = false;
    void updateVelMod(bool restart, uint32_t interval);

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
