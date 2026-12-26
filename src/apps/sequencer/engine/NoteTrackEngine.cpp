#include "NoteTrackEngine.h"

#include "Engine.h"
#include "Groove.h"
#include "Slide.h"
#include "SequenceUtils.h"

#include "core/Debug.h"
#include "core/utils/Random.h"
#include "core/math/Math.h"

#include "model/NoteSequence.h"
#include "model/Scale.h"
#include "ui/MatrixMap.h"
#include <climits>
#include <ctime>

static Random rng;

// evaluate if step gate is active
static bool evalStepGate(const NoteSequence::Step &step, int probabilityBias) {
    int probability = clamp(step.gateProbability() + probabilityBias, -1, NoteSequence::GateProbability::Max);
    return step.gate() && int(rng.nextRange(NoteSequence::GateProbability::Range)) <= probability;
}

// evaluate step condition
static bool evalStepCondition(const NoteSequence::Step &step, int iteration, bool fill, bool &prevCondition) {
    auto condition = step.condition();
    switch (condition) {
    case Types::Condition::Off:                                         return true;
    case Types::Condition::Fill:        prevCondition = fill;           return prevCondition;
    case Types::Condition::NotFill:     prevCondition = !fill;          return prevCondition;
    case Types::Condition::Pre:                                         return prevCondition;
    case Types::Condition::NotPre:                                      return !prevCondition;
    case Types::Condition::First:       prevCondition = iteration == 0; return prevCondition;
    case Types::Condition::NotFirst:    prevCondition = iteration != 0; return prevCondition;
    default:
        int index = int(condition);
        if (index >= int(Types::Condition::Loop) && index < int(Types::Condition::Last)) {
            auto loop = Types::conditionLoop(condition);
            prevCondition = iteration % loop.base == loop.offset;
            if (loop.invert) prevCondition = !prevCondition;
            return prevCondition;
        }
    }
    return true;
}

// evaluate step retrigger count
static int evalStepRetrigger(const NoteSequence::Step &step, int probabilityBias) {
    int probability = clamp(step.retriggerProbability() + probabilityBias, -1, NoteSequence::RetriggerProbability::Max);
    return int(rng.nextRange(NoteSequence::RetriggerProbability::Range)) <= probability ? step.retrigger() + 1 : 1;
}

// evaluate step length
static int evalStepLength(const NoteSequence::Step &step, int lengthBias) {
    int length = NoteSequence::Length::clamp(step.length() + lengthBias) + 1;
    int probability = step.lengthVariationProbability();
    if (int(rng.nextRange(NoteSequence::LengthVariationProbability::Range)) <= probability) {
        int offset = step.lengthVariationRange() == 0 ? 0 : rng.nextRange(std::abs(step.lengthVariationRange()) + 1);
        if (step.lengthVariationRange() < 0) {
            offset = -offset;
        }
        length = clamp(length + offset, 0, NoteSequence::Length::Range);
    }
    return length;
}

// evaluate transposition
static int evalTransposition(const Scale &scale, int octave, int transpose) {
    return octave * scale.notesPerOctave() + transpose;
}

// evaluate note voltage
static float evalStepNote(const NoteSequence::Step &step, int probabilityBias, const Scale &scale, int rootNote, int octave, int transpose, bool useVariation = true) {


    if (step.bypassScale()) {
        const Scale &bypassScale = Scale::get(0);
        int note = step.note() + evalTransposition(bypassScale, octave, transpose);
        int probability = clamp(step.noteVariationProbability() + probabilityBias, -1, NoteSequence::NoteVariationProbability::Max);
        if (useVariation && int(rng.nextRange(NoteSequence::NoteVariationProbability::Range)) <= probability) {
            int offset = step.noteVariationRange() == 0 ? 0 : rng.nextRange(std::abs(step.noteVariationRange()) + 1);
            if (step.noteVariationRange() < 0) {
                offset = -offset;
            }
            note = NoteSequence::Note::clamp(note + offset);
        }
        return bypassScale.noteToVolts(note) + (bypassScale.isChromatic() ? rootNote : 0) * (1.f / 12.f);
    }
    int note = step.note() + evalTransposition(scale, octave, transpose);
    int probability = clamp(step.noteVariationProbability() + probabilityBias, -1, NoteSequence::NoteVariationProbability::Max);
    if (useVariation && int(rng.nextRange(NoteSequence::NoteVariationProbability::Range)) <= probability) {
        int offset = step.noteVariationRange() == 0 ? 0 : rng.nextRange(std::abs(step.noteVariationRange()) + 1);
        if (step.noteVariationRange() < 0) {
            offset = -offset;
        }
        note = NoteSequence::Note::clamp(note + offset);
    }
    return scale.noteToVolts(note) + (scale.isChromatic() ? rootNote : 0) * (1.f / 12.f);
}

void NoteTrackEngine::reset() {
    restartVelMod();
    _velMod.historyCount = 0;
    _freeRelativeTick = 0;
    _currentStageRepeat = 1;
    _freezeHit = 0;
    _linkedLastStep = -1;
    _gateMuted = false;
    resetMuxClock();
    muxLoopReset();
    _sequenceState.reset();
    _currentStep = -1;
    _prevCondition = false;
    _activity = false;
    _gateOutput = false;
    if (_model.project().resetCvOnStop()) {
        _cvOutput = 0.f;
        _cvOutputTarget = 0.f;
    }
    _slideActive = false;
    _gateQueue.clear();
    _cvQueue.clear();
    //_recordHistory.clear();

    changePattern();
}

void NoteTrackEngine::releaseGates() {
    _gateQueue.clear();
    _activity = false;
    _gateOutput = false;
    _engine.midiOutputEngine().sendGate(_track.trackIndex(), false);
}

void NoteTrackEngine::restart() {
    restartVelMod();
    _freeRelativeTick = 0;
    _currentStageRepeat = 1;
    _freezeHit = 0;
    _linkedLastStep = -1;
    _gateMuted = false;
    resetMuxClock();
    muxLoopStop();
    _sequenceState.reset();
    _currentStep = -1;
}

TrackEngine::TickResult NoteTrackEngine::tick(uint32_t tick) {
    ASSERT(_sequence != nullptr, "invalid sequence");
    const auto &sequence = *_sequence;
    const auto *linkData = _linkedTrackEngine ? _linkedTrackEngine->linkData() : nullptr;

    VelModEvent velModEvent = VelModEvent::None;
    uint32_t velModDivisor = 1;     // track step in ticks, when not clocked by the mux section

    if (linkData) {
        _linkData = *linkData;
        _sequenceState = *linkData->sequenceState;
        velModDivisor = linkData->divisor;

        if (linkData->relativeTick % linkData->divisor == 0) {
            int abstoluteStep = int(linkData->relativeTick / linkData->divisor);
            recordStep(tick+1, linkData->divisor);
            if (abstoluteStep == 0 ||abstoluteStep >= _model.project().recordDelay()+1) {
                    recordStep(tick+1, linkData->divisor);
                }
            // linked to a track that is frozen and holds its step: retrigger the gate only.
            // Gate freeze filters the gates with this track's own steps (NF has no effect here, the
            // position is the linked track's)
            bool frozen = muxFrozen();
            int position = _sequenceState.step();
            bool hold = frozen && _currentStep >= 0 && position == _linkedLastStep;
            _freezeHit = hold ? std::min(_freezeHit + 1, 0xffff) : 1;
            _gateMuted = frozen && !NoteSequence::gateFreezePlays(gateFreezeMode(position), _freezeHit);
            if (frozen && _linkedTrackEngine->muxMultiLoop()) {
                // the linked track plays a loop of 2+: every looped step plays, gate freeze filters by its pass
                auto mode = gateFreezeMode(position);
                hold = false;
                _freezeHit = _linkedTrackEngine->muxLoopPass();
                _gateMuted = mode != NoteSequence::GateFreezeMode::NoFreeze && !NoteSequence::gateFreezePlays(mode, _freezeHit);
            }
            triggerStep(tick, linkData->divisor, false, hold);
            _gateMuted = false;
            _linkedLastStep = position;
            if (frozen && muxLoopActive()) {
                velModEvent = !_linkedTrackEngine->muxMultiLoop() ? VelModEvent::Hold :
                              muxLoopPosition() == 0 ? VelModEvent::LoopStart : VelModEvent::LoopStep;
            } else {
                velModEvent = hold ? VelModEvent::Hold : VelModEvent::Advance;
            }
        }
    } else if (usesMuxClock()) {
        // clocked by the mux section: step interval = clock value * 8 * mux div, recomputed every tick
        auto muxStep = muxTick();
        uint32_t interval = _muxInterval;

        bool frozen = muxStep == MuxStep::Hold;
        if (frozen) {
            velModEvent = holdStep(tick, interval);
        }

        if (velModEvent == VelModEvent::None && muxStep != MuxStep::None) {
            // a loop ended: continue after the step it started on
            if (muxLoopEnd(_sequenceState)) {
                _currentStageRepeat = _loop.returnStageRepeat;
            }
            if (_currentStageRepeat == 1) {
                _sequenceState.advanceFree(sequence.runMode(), sequence.firstStep(), sequence.lastStep(), rng);
            }
            muxLoopPush(_sequenceState.step());
            recordStep(tick, interval);

            // arrival is hit 1; arriving while frozen (after an NF step, or the first step) filters the gate
            _freezeHit = 1;
            _gateMuted = frozen && !NoteSequence::gateFreezePlays(gateFreezeMode(_sequenceState.step()), _freezeHit);

            const auto &step = sequence.step(_sequenceState.step());
            bool isLastStageStep = (int(step.stageRepeats() + 1) - int(_currentStageRepeat)) <= 0;
            triggerStep(tick, interval);
            _gateMuted = false;
            _currentStageRepeat = isLastStageStep ? 1 : _currentStageRepeat + 1;
            velModEvent = VelModEvent::Advance;
        }

        _linkData.divisor = interval;
        _linkData.relativeTick = _muxCounter;
        _linkData.sequenceState = &_sequenceState;
    } else {
        uint32_t divisor = sequence.divisor() * (CONFIG_PPQN / CONFIG_SEQUENCE_PPQN);
        uint32_t resetDivisor = sequence.resetMeasure() * _engine.measureDivisor();
        velModDivisor = divisor;
        uint32_t relativeTick = resetDivisor == 0 ? ownTick(tick) : ownTick(tick) % resetDivisor;

        if (int(_model.project().stepsToStop()) != 0 && int(relativeTick / divisor) == int(_model.project().stepsToStop())) {
            _engine.clockStop();
        }

        // handle reset measure
        if (relativeTick == 0) {
            // the last steps played are kept for loops
            auto loop = _loop;
            int velModHistoryCount = _velMod.historyCount;
            reset();
            _loop = loop;
            muxLoopStop();
            _velMod.historyCount = velModHistoryCount;
            _currentStageRepeat = 1;
        }
        auto &sequence = *_sequence;

        // freeze (doc/PATTERN_SYNC_SPEC.md, 5): counted in the track's own steps
        bool frozen = muxFrozen();
        bool freePlayMode = _noteTrack.playMode() == Types::PlayMode::Free;
        bool held = false;
        if (freePlayMode ? _freeRelativeTick == 0 : relativeTick % divisor == 0) {
            if (frozen) {
                velModEvent = holdStep(tick, divisor);
                held = velModEvent != VelModEvent::None;
            }
            if (held) {
                _loop.held += freezeJumpAhead() ? 0 : 1;
            } else if (muxLoopEnd(_sequenceState) && freePlayMode) {
                _currentStageRepeat = _loop.returnStageRepeat;
            }
        }
        // a new step: like on the mux clock, arriving while frozen (after an NF step) filters the gate
        auto arrive = [&] () {
            muxLoopPush(_sequenceState.step());
            _freezeHit = 1;
            _gateMuted = frozen && !NoteSequence::gateFreezePlays(gateFreezeMode(_sequenceState.step()), _freezeHit);
        };

        // advance sequence
        switch (_noteTrack.playMode()) {
        case Types::PlayMode::Aligned:
            if (relativeTick % divisor == 0 && !held) {
                int abstoluteStep = std::max(0, int(relativeTick / divisor) - _loop.held);
                _sequenceState.advanceAligned(abstoluteStep, sequence.runMode(), sequence.firstStep(), sequence.lastStep(), rng);

                if (abstoluteStep == 0 ||abstoluteStep >= _model.project().recordDelay()+1) {
                    recordStep(tick+1, divisor);
                }
                arrive();
                triggerStep(tick, divisor);
                _gateMuted = false;
                velModEvent = VelModEvent::Advance;

                const auto &step = sequence.step(_sequenceState.step());
                if (step.gateOffset()<0) {
                    _sequenceState.calculateNextStepAligned(
                            abstoluteStep + 1,
                            sequence.runMode(),
                            sequence.firstStep(),
                            sequence.lastStep(),
                            rng
                        );
                        
                    triggerStep(tick + divisor, divisor, true);
                }
            }
            break;
        case Types::PlayMode::Free:
            relativeTick = _freeRelativeTick;
            if (++_freeRelativeTick >= divisor) {
                _freeRelativeTick = 0;
            }
            if (relativeTick == 0 && !held) {

                if (_currentStageRepeat == 1) {
                     _sequenceState.advanceFree(sequence.runMode(), sequence.firstStep(), sequence.lastStep(), rng);
                      _sequenceState.calculateNextStepFree(
                        sequence.runMode(), sequence.firstStep(), sequence.lastStep(), rng);
                }

                arrive();
                recordStep(tick, divisor);
                const auto &step = sequence.step(_sequenceState.step());
                bool isLastStageStep = ((int) (step.stageRepeats()+1) - (int) _currentStageRepeat) <= 0;
                velModEvent = VelModEvent::Advance;

                if (step.gateOffset() >= 0) {
                    triggerStep(tick, divisor);
                }
                _gateMuted = false;

                if (!isLastStageStep && step.gateOffset() < 0) {
                    triggerStep(tick + divisor, divisor, false);
                }

                if (isLastStageStep 
                        && sequence.step(_sequenceState.nextStep()).gateOffset() < 0) {
                    triggerStep(tick + divisor, divisor, true);
                }

                if (isLastStageStep) {
                   _currentStageRepeat = 1;
                } else {
                    _currentStageRepeat++;
                }

            }
            break;
        case Types::PlayMode::Last:
            break;
        }

        _linkData.divisor = divisor;
        _linkData.relativeTick = relativeTick;
        _linkData.sequenceState = &_sequenceState;
    }

    // before the gates: a note on takes the VEL value of this tick
    updateVelMod(velModEvent, velModDivisor);

    auto &midiOutputEngine = _engine.midiOutputEngine();

    TickResult result = TickResult::NoUpdate;

    while (!_gateQueue.empty() && tick >= _gateQueue.front().tick) {
        if (!_monitorOverrideActive) {
            result |= TickResult::GateUpdate;
            _activity = _gateQueue.front().gate;
            _gateOutput = (!mute() || fill()) && _activity;
            midiOutputEngine.sendGate(_track.trackIndex(), _gateOutput);
        }
        _gateQueue.pop();

    }

    while (!_cvQueue.empty() && tick >= _cvQueue.front().tick) {
        if (!mute() || _noteTrack.cvUpdateMode() == NoteTrack::CvUpdateMode::Always) {
            if (!_monitorOverrideActive) {
                result |= TickResult::CvUpdate;
                _cvOutputTarget = _cvQueue.front().cv;
                _slideActive = _cvQueue.front().slide;
                midiOutputEngine.sendCv(_track.trackIndex(), _cvOutputTarget);
                midiOutputEngine.sendSlide(_track.trackIndex(), _slideActive);
            }
        }
        _cvQueue.pop();
    }

    return result;
}

NoteTrackEngine::VelModEvent NoteTrackEngine::holdStep(uint32_t tick, uint32_t interval) {
    auto isNoFreeze = [this] (int step) {
        return gateFreezeMode(step) == NoteSequence::GateFreezeMode::NoFreeze;
    };

    // a step with gate freeze NF ignores freeze: the track advances as if not frozen until it lands on another one.
    // Within a loop NF steps play on every pass.
    if (!_loop.active && (_sequenceState.step() < 0 || isNoFreeze(_sequenceState.step()))) {
        return VelModEvent::None;
    }
    _sequenceState.clearNextStep();
    if (muxHoldAhead(_sequenceState, _currentStageRepeat)) {
        advanceAhead();
    }

    // loops of 2-8 steps (doc/STUTTER_LOOP_SPEC.md, 2), loop 1 is the classic freeze
    auto loopStep = muxLoopHold(_sequenceState, muxLoopLength(), true, _currentStageRepeat);
    int step = _sequenceState.step();

    if (loopStep == LoopStep::Play) {
        // the looped step plays in full; gate freeze filters it by pass (hit = pass)
        _freezeHit = _loop.pass;
        _gateMuted = !isNoFreeze(step) && !NoteSequence::gateFreezePlays(gateFreezeMode(step), _loop.pass);
        triggerStep(tick, interval);
        _gateMuted = false;
        return _loop.pos == 0 ? VelModEvent::LoopStart : VelModEvent::LoopStep;
    }

    // position stays put, CV holds, the held step's gate is retriggered on the hits gate freeze lets through.
    // A loop shortened to 1 step is held the same way, hit = pass
    _freezeHit = loopStep == LoopStep::Hold ? int(_loop.pass) : std::min(_freezeHit + 1, 0xffff);
    if (NoteSequence::gateFreezePlays(gateFreezeMode(step), _freezeHit)) {
        triggerStep(tick, interval, false, true);
    }
    return VelModEvent::Hold;
}

void NoteTrackEngine::advanceAhead() {
    const auto &sequence = *_sequence;
    auto &state = _loop.returnState;
    if (_loop.returnStageRepeat == 1) {
        state.advanceFree(sequence.runMode(), sequence.firstStep(), sequence.lastStep(), rng);
    }
    // aligned on its own clock: the step comes from the transport, there are no stage repeats
    bool stageRepeats = usesMuxClock() || _noteTrack.playMode() == Types::PlayMode::Free;
    bool last = !stageRepeats || _loop.returnStageRepeat > sequence.step(state.step()).stageRepeats();
    _loop.returnStageRepeat = last ? 1 : _loop.returnStageRepeat + 1;
}

void NoteTrackEngine::update(float dt) {
    bool running = _engine.state().running();
    bool recording = _engine.state().recording();

    const auto &sequence = *_sequence;
    const auto &scale = sequence.selectedScale(_model.project().scale());
    int rootNote = sequence.selectedRootNote(_model.project().rootNote());
    int octave = _noteTrack.octave();
    int transpose = _noteTrack.transpose();

    // enable/disable step recording mode
    if (recording && _model.project().recordMode() == Types::RecordMode::StepRecord) {
        if (!_stepRecorder.enabled()) {
            _stepRecorder.start(sequence);
        }
    } else {
        if (_stepRecorder.enabled()) {
            _stepRecorder.stop();
        }
    }

    // helper to send gate/cv from monitoring to midi output engine
    auto sendToMidiOutputEngine = [this] (bool gate, float cv = 0.f) {
        auto &midiOutputEngine = _engine.midiOutputEngine();
        midiOutputEngine.sendGate(_track.trackIndex(), gate);
        if (gate) {
            midiOutputEngine.sendCv(_track.trackIndex(), cv);
            midiOutputEngine.sendSlide(_track.trackIndex(), false);
        }
    };

    // set monitor override
    auto setOverride = [&] (float cv) {
        _cvOutputTarget = cv;
        _activity = _gateOutput = true;
        _monitorOverrideActive = true;
        // pass through to midi engine
        sendToMidiOutputEngine(true, cv);
    };

    // clear monitor override
    auto clearOverride = [&] () {
        if (_monitorOverrideActive) {
            _activity = _gateOutput = false;
            _monitorOverrideActive = false;
            sendToMidiOutputEngine(false);
        }
    };

    // check for step monitoring
    bool stepMonitoring = CONFIG_NOTE_MONITORING && (!running && _monitorStepIndex >= 0);

    // check for live monitoring
    auto monitorMode = _model.project().monitorMode();
    bool liveMonitoring = CONFIG_NOTE_MONITORING && (
        (monitorMode == Types::MonitorMode::Always) ||
        (monitorMode == Types::MonitorMode::Stopped && !running));

    if (stepMonitoring) {
        const auto &step = sequence.step(_monitorStepIndex);
        setOverride(evalStepNote(step, 0, scale, rootNote, octave, transpose, false));
    } else if (liveMonitoring && _recordHistory.isNoteActive()) {
        int note = noteFromMidiNote(_recordHistory.activeNote()) + evalTransposition(scale, octave, transpose);
        setOverride(scale.noteToVolts(note) + (scale.isChromatic() ? rootNote : 0) * (1.f / 12.f));
    } else {
        clearOverride();
    }

    if (_slideActive && _noteTrack.slideTime() > 0) {
        _cvOutput = Slide::applySlide(_cvOutput, _cvOutputTarget, _noteTrack.slideTime(), dt);
    } else {
        _cvOutput = _cvOutputTarget;
    }
}

void NoteTrackEngine::changePattern() {
    _sequence = &_noteTrack.sequence(pattern());
    _fillSequence = &_noteTrack.sequence(std::min(pattern() + 1, CONFIG_PATTERN_COUNT - 1));
}

void NoteTrackEngine::monitorMidi(uint32_t tick, const MidiMessage &message) {
    _recordHistory.write(tick, message);

    // step record (disabled with CONFIG_MIDI_RECORDING 0)
    if (CONFIG_MIDI_RECORDING && _engine.recording() && _model.project().recordMode() == Types::RecordMode::StepRecord) {
        _stepRecorder.process(message, *_sequence, [this] (int midiNote) { return noteFromMidiNote(midiNote); });
        if (Routing::isRouted(Routing::Target::CurrentRecordStep, _model.project().selectedTrackIndex())) {
            _sequence->setCurrentRecordStep(_stepRecorder.stepIndex(), true);
        } else {
            _sequence->setCurrentRecordStep(_stepRecorder.stepIndex(), false);
        }
    }
}

void NoteTrackEngine::clearMidiMonitoring() {
    _recordHistory.clear();
}

void NoteTrackEngine::setMonitorStep(int index) {
    _monitorStepIndex = (index >= 0 && index < CONFIG_STEP_COUNT) ? index : -1;

    // in step record mode, select step to start recording recording from
    if (_engine.recording() && _model.project().recordMode() == Types::RecordMode::StepRecord &&
        index >= _sequence->firstStep() && index <= _sequence->lastStep()) {
        _stepRecorder.setStepIndex(index);
    }
}
void NoteTrackEngine::triggerStep(uint32_t tick, uint32_t divisor, bool forNextStep, bool gateOnly) {
    int octave = _noteTrack.octave();
    int transpose = _noteTrack.transpose();
    int rotate = _noteTrack.rotate();
    bool fillStep = fill() && (rng.nextRange(100) < uint32_t(fillAmount()));
    bool useFillGates = fillStep && _noteTrack.fillMode() == NoteTrack::FillMode::Gates;
    bool useFillSequence = fillStep && _noteTrack.fillMode() == NoteTrack::FillMode::NextPattern;
    bool useFillCondition = fillStep && _noteTrack.fillMode() == NoteTrack::FillMode::Condition;

    const auto &sequence = *_sequence;
    const auto &evalSequence = useFillSequence ? *_fillSequence : *_sequence;

    // TODO do we need to encounter rotate?
    _currentStep = SequenceUtils::rotateStep(_sequenceState.step(), sequence.firstStep(), sequence.lastStep(), rotate);

    int stepIndex;

    if (forNextStep) {
        stepIndex = _sequenceState.nextStep();
    } else {
        stepIndex = _currentStep;
    }

    if (stepIndex < 0) return;

    const auto &step = evalSequence.step(stepIndex);

    int gateOffset = ((int) divisor * step.gateOffset()) / (NoteSequence::GateOffset::Max + 1);
    // the mux interval of the next step is not known in advance, so negative gate offsets are not supported
    if (gateOffset < 0 && usesMuxClock()) {
        gateOffset = 0;
    }
    uint32_t stepTick = (int) tick + gateOffset;

    bool stepGate = evalStepGate(step, _noteTrack.gateProbabilityBias()) || useFillGates;
    if (stepGate) {
        stepGate = evalStepCondition(step, _sequenceState.iteration(), useFillCondition, _prevCondition);
    }
    switch (step.stageRepeatMode()) {
        case Types::StageRepeatMode::Each:
            break;
        case Types::StageRepeatMode::First:
            stepGate = stepGate && _currentStageRepeat == 1;
            break;
        case Types::StageRepeatMode::Last:
            stepGate = stepGate && _currentStageRepeat == step.stageRepeats()+1;
            break;
        case Types::StageRepeatMode::Middle:
            stepGate = stepGate && _currentStageRepeat == (step.stageRepeats()+1)/2;
            break;
        case Types::StageRepeatMode::Odd:
            stepGate = stepGate && _currentStageRepeat % 2 != 0;
            break;
        case Types::StageRepeatMode::Even:
            stepGate = stepGate && _currentStageRepeat % 2 == 0;
            break;
        case Types::StageRepeatMode::Triplets:
            stepGate = stepGate && (_currentStageRepeat - 1) % 3 == 0;
            break;
        case Types::StageRepeatMode::Random:
                int rndMode = rng.nextRange(6);
                switch (rndMode) {
                    case 0:
                        break;
                    case 1:
                        stepGate = stepGate && _currentStageRepeat == 1;
                        break;
                    case 2:
                        stepGate = stepGate && _currentStageRepeat == step.stageRepeats()+1;
                        break;
                    case 3:
                        stepGate = stepGate && _currentStageRepeat % ((step.stageRepeats()+1)/2)+1 == 0;
                        break;
                    case 4:
                        stepGate = stepGate && _currentStageRepeat % 2 != 0;
                        break;
                    case 5:
                        stepGate = stepGate && _currentStageRepeat % 2 == 0;
                        break;
                    case 6:
                        stepGate = stepGate && (_currentStageRepeat - 1) % 3 == 0;
                        break;

                }
                break;
    }

    // gate freeze filtered this hit: no gate, the CV still follows the step (below)
    if (stepGate && !_gateMuted) {
        uint32_t stepLength = (divisor * evalStepLength(step, _noteTrack.lengthBias())) / NoteSequence::Length::Range;
        int stepRetrigger = evalStepRetrigger(step, _noteTrack.retriggerProbabilityBias());
        if (stepRetrigger > 1) {
            uint32_t retriggerLength = divisor / stepRetrigger;
            uint32_t retriggerOffset = 0;
            while (stepRetrigger-- > 0 && retriggerOffset <= stepLength) {
                _gateQueue.pushReplace({ Groove::applySwing(stepTick + retriggerOffset, swing()), true });
                _gateQueue.pushReplace({ Groove::applySwing(stepTick + retriggerOffset + retriggerLength / 2, swing()), false });
                retriggerOffset += retriggerLength;
            }
        } else {
            _gateQueue.pushReplace({ Groove::applySwing(stepTick, swing()), true });
            _gateQueue.pushReplace({ Groove::applySwing(stepTick + stepLength, swing()), false });
        }
    }

    if (gateOnly) {
        return;
    }

    if (stepGate || _noteTrack.cvUpdateMode() == NoteTrack::CvUpdateMode::Always) {
        const auto &scale = evalSequence.selectedScale(_model.project().scale());
        int rootNote = evalSequence.selectedRootNote(_model.project().rootNote());
        _cvQueue.push({ Groove::applySwing(stepTick, swing()), evalStepNote(step, _noteTrack.noteProbabilityBias(), scale, rootNote, octave, transpose), step.slide() });
    }
}

NoteSequence::GateFreezeMode NoteTrackEngine::gateFreezeMode(int sequenceStep) const {
    const auto &sequence = *_sequence;
    if (sequenceStep < 0) {
        return NoteSequence::GateFreezeMode::Default;
    }
    int stepIndex = SequenceUtils::rotateStep(sequenceStep, sequence.firstStep(), sequence.lastStep(), _noteTrack.rotate());
    if (stepIndex < 0 || stepIndex >= CONFIG_STEP_COUNT) {
        return NoteSequence::GateFreezeMode::Default;
    }
    return sequence.step(stepIndex).gateFreeze();
}

int NoteTrackEngine::velModDiv(int kind) const {
    return velModSettings(kind).muxDiv();
}

const VelModSection::Settings &NoteTrackEngine::velModSettings(int kind) const {
    return _model.project().velMod().settings(_track.trackIndex(), pattern(), VelModSection::Kind(kind));
}

float NoteTrackEngine::velModFraction(int kind, int muxDiv) const {
    // a late pulse doesn't run over the end of the curve
    return std::min(0.9999f, float(_velMod.heads[kind].ticks) / (_velModPeriod * muxDiv));
}

void NoteTrackEngine::advanceVelMod(VelModHeads &heads, bool internal, bool pulse) {
    for (int kind = 0; kind < int(VelModSection::Kind::Last); ++kind) {
        auto &head = heads[kind];
        int muxDiv = velModDiv(kind);
        if (head.ticks < 0xffff) {
            ++head.ticks;
        }
        bool next;
        if (internal) {
            next = head.pulses > 0 || head.ticks >= _velModPeriod * muxDiv;
        } else {
            head.pulses += pulse ? 1 : 0;
            next = head.pulses >= muxDiv;
        }
        if (next) {
            head.step = (head.step + 1) % velModSettings(kind).length();
            head.ticks = 0;
            head.pulses = 0;
        }
    }
}

// The track holds its step or starts a loop on this tick: a curve step ending on this tick too has to end on the tick
// the track moves on, also when the clock speed changes in the meantime.
void NoteTrackEngine::endHeldVelModSteps(bool internal) {
    if (internal) {
        for (int kind = 0; kind < int(VelModSection::Kind::Last); ++kind) {
            auto &head = _velMod.heads[kind];
            if (uint32_t(head.ticks) + 1 >= _velModPeriod * velModDiv(kind)) {
                head.pulses = 1;
            }
        }
    }
}

void NoteTrackEngine::updateVelMod(VelModEvent event, uint32_t trackDivisor) {
    int trackIndex = _track.trackIndex();
    if (!VelModSection::hasTrack(trackIndex)) {
        return;
    }

    const auto &muxEngine = _engine.muxEngine();
    bool mux = usesMuxClock();
    bool remote = usesRemoteMux();
    bool internal = mux && !remote;
    // received pulses, or the steps of a track on its own clock
    bool pulse = remote ? muxEngine.remotePulse() : event != VelModEvent::None;
    _velModPeriod = std::max(uint32_t(1), mux ? muxEngine.interval(1, remote) : trackDivisor);

    auto &state = _velMod;

    if (!state.started) {
        // the first step of the track starts the curves
        if (event == VelModEvent::None) {
            return;
        }
        state.started = true;
        state.heads = VelModHeads();
    } else {
        // jump ahead: the curves keep moving in the background from the first held step on
        if (!state.ahead && freezeJumpAhead() && (event == VelModEvent::Hold || event == VelModEvent::LoopStart)) {
            if (!state.looping) {
                state.returnHeads = state.heads;
            }
            state.ahead = true;
        }
        if (state.ahead) {
            if (event == VelModEvent::Advance) {
                state.heads = state.returnHeads;
                state.ahead = state.looping = false;
            } else {
                advanceVelMod(state.returnHeads, internal, pulse);
            }
        }

        switch (event) {
        case VelModEvent::Hold:
            if (!state.hold) {
                endHeldVelModSteps(internal);
                state.hold = true;
            }
            break;
        case VelModEvent::LoopStart:
            if (!state.looping) {
                if (!state.hold) {
                    endHeldVelModSteps(internal);
                }
                if (!state.ahead) {
                    state.returnHeads = state.heads;
                }
                state.looping = true;
            }
            state.hold = false;
            if (state.historyCount > 0) {
                state.heads = state.history[clamp(state.historyCount - 1 - muxLoopHistoryAge(), 0, state.historyCount - 1)];
            }
            break;
        case VelModEvent::Advance:
            if (state.looping) {
                state.heads = state.returnHeads;
                state.looping = false;
            }
            state.hold = false;
            advanceVelMod(state.heads, internal, pulse);
            break;
        case VelModEvent::LoopStep:
            state.hold = false;
            advanceVelMod(state.heads, internal, pulse);
            break;
        case VelModEvent::None:
            if (!state.hold) {
                advanceVelMod(state.heads, internal, pulse);
            }
            break;
        }
    }

    const auto &velMod = _model.project().velMod();
    int slot = pattern();
    int values[int(VelModSection::Kind::Last)];
    for (int i = 0; i < int(VelModSection::Kind::Last); ++i) {
        auto kind = VelModSection::Kind(i);
        auto &head = state.heads[i];
        const auto &settings = velMod.settings(trackIndex, slot, kind);
        // also keeps the position within the length of a new pattern
        head.step %= settings.length();
        values[i] = VelModSection::midiValue(kind, velMod.sequence(trackIndex, slot, kind)[head.step], velModFraction(i, settings.muxDiv()));
    }

    if (event == VelModEvent::Advance) {
        // same steps as the loop history of the track (TrackEngine::muxLoopPush)
        if (state.historyCount == LoopHistorySize) {
            std::move(state.history.begin() + 1, state.history.end(), state.history.begin());
            --state.historyCount;
        }
        state.history[state.historyCount++] = state.heads;
    }

    _engine.midiOutputEngine().sendVelMod(trackIndex, values[int(VelModSection::Kind::Vel)], values[int(VelModSection::Kind::Mod)]);
}

void NoteTrackEngine::triggerStep(uint32_t tick, uint32_t divisor) {
    triggerStep(tick, divisor, false);
}

void NoteTrackEngine::recordStep(uint32_t tick, uint32_t divisor) {
    // live record (disabled with CONFIG_MIDI_RECORDING 0)
    if (!CONFIG_MIDI_RECORDING) {
        return;
    }

    if (!_engine.state().recording() || _model.project().recordMode() == Types::RecordMode::StepRecord || _sequenceState.prevStep()==-1) {
        return;
    }

    bool stepWritten = false;

    auto writeStep = [this, divisor, &stepWritten] (int stepIndex, int note, int lengthTicks) {
        auto &step = _sequence->step(stepIndex);
        int length = (lengthTicks * NoteSequence::Length::Range) / divisor;

        step.setGate(true);
        step.setGateProbability(NoteSequence::GateProbability::Max);
        step.setRetrigger(0);
        step.setRetriggerProbability(NoteSequence::RetriggerProbability::Max);
        step.setLength(length);
        step.setLengthVariationRange(0);
        step.setLengthVariationProbability(NoteSequence::LengthVariationProbability::Max);
        step.setNote(noteFromMidiNote(note));
        step.setNoteVariationRange(0);
        step.setNoteVariationProbability(NoteSequence::NoteVariationProbability::Max);
        step.setCondition(Types::Condition::Off);


        stepWritten = true;
    };

    auto clearStep = [this] (int stepIndex) {
        auto &step = _sequence->step(stepIndex);

        step.clear();
    };

    uint32_t stepStart = tick - divisor;
    uint32_t stepEnd = tick;
    uint32_t margin = divisor / 2;

    for (size_t i = 0; i < _recordHistory.size(); ++i) {
        if (_recordHistory[i].type != RecordHistory::Type::NoteOn) {
            continue;
        }

        int note = _recordHistory[i].note;
        uint32_t noteStart = _recordHistory[i].tick;
        uint32_t noteEnd = i + 1 < _recordHistory.size() ? _recordHistory[i + 1].tick : tick;

        if (noteStart >= stepStart - margin && noteStart < stepStart + margin) {
            // note on during step start phase
            if (noteEnd >= stepEnd) {
                // note hold during step
                int length = std::min(noteEnd, stepEnd) - stepStart;
                writeStep(_sequenceState.prevStep(), note, length);
            } else {
                // note released during step
                int length = noteEnd - noteStart;
                writeStep(_sequenceState.prevStep(), note, length);
            }
        } else if (noteStart < stepStart && noteEnd > stepStart) {
            // note on during previous step
            int length = std::min(noteEnd, stepEnd) - stepStart;
            writeStep(_sequenceState.prevStep(), note, length);
        }
    }

    if (isSelected() && !stepWritten && _model.project().recordMode() == Types::RecordMode::Overwrite) {
        clearStep(_sequenceState.prevStep());
    }
}

int NoteTrackEngine::noteFromMidiNote(uint8_t midiNote) const {
    const auto &scale = _sequence->selectedScale(_model.project().scale());
    int rootNote = _sequence->selectedRootNote(_model.project().rootNote());

    if (scale.isChromatic()) {
        return scale.noteFromVolts((midiNote - 60 - rootNote) * (1.f / 12.f));
    } else {
        return scale.noteFromVolts((midiNote - 60) * (1.f / 12.f));
    }
}
