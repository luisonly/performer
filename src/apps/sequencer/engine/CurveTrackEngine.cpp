#include "CurveTrackEngine.h"

#include "Engine.h"
#include "Groove.h"
#include "Slide.h"
#include "SequenceUtils.h"

#include "core/Debug.h"
#include "core/utils/Random.h"
#include "core/math/Math.h"

#include "model/Curve.h"
#include "model/Types.h"

static Random rng;

static float evalStepShape(const CurveSequence::Step &step, bool variation, bool invert, float fraction, int direction) {
    auto function = Curve::function(Curve::Type(variation ? step.shapeVariation() : step.shape()));
    if (direction == -1) {
        function = Curve::function(Curve::Type(variation ? step.shapeVariation() : Curve::revAt(step.shape())));
    }
    float value = function(fraction);
    if (invert) {
        value = 1.f - value;
    }
    float min = float(step.min()) / CurveSequence::Min::Max;
    float max = float(step.max()) / CurveSequence::Max::Max;
    return min + value * (max - min);
}

static bool evalShapeVariation(const CurveSequence::Step &step, int probabilityBias) {
    int probability = clamp(step.shapeVariationProbability() + probabilityBias, 0, 8);
    return int(rng.nextRange(8)) < probability;
}

static bool evalGate(const CurveSequence::Step &step, int probabilityBias) {
    int probability = clamp(step.gateProbability() + probabilityBias, -1, CurveSequence::GateProbability::Max);
    return int(rng.nextRange(CurveSequence::GateProbability::Range)) <= probability;
}

void CurveTrackEngine::reset() {
    resetMuxClock();
    muxLoopReset();
    _muxPhase = 0;
    _sequenceState.reset();
    _currentStep = -1;
    _currentStepFraction = 0.f;
    _shapeVariation = false;
    _fillMode = CurveTrack::FillMode::None;
    _activity = false;
    _gateOutput = false;

    _recorder.reset();
    _gateQueue.clear();

    changePattern();
}

void CurveTrackEngine::releaseGates() {
    _gateQueue.clear();
    _activity = false;
    _gateOutput = false;
    _engine.midiOutputEngine().sendGate(_track.trackIndex(), false);
}

void CurveTrackEngine::restart() {
    resetMuxClock();
    muxLoopStop();
    _muxPhase = 0;
    _sequenceState.reset();
    _currentStep = -1;
    _currentStepFraction = 0.f;
}

TrackEngine::TickResult CurveTrackEngine::tick(uint32_t tick) {
    ASSERT(_sequence != nullptr, "invalid sequence");
    const auto &sequence = *_sequence;
    const auto *linkData = _linkedTrackEngine ? _linkedTrackEngine->linkData() : nullptr;

    if (linkData) {
        _linkData = *linkData;
        _sequenceState = *linkData->sequenceState;

        // linked to a track that is frozen: hold position and output, retrigger gates only; a linked
        // track playing a loop of 2+ is followed step by step (doc/STUTTER_LOOP_SPEC.md, 2.4)
        bool hold = muxFrozen() && _currentStep >= 0 && !_linkedTrackEngine->muxMultiLoop();

        if (!hold) {
            updateRecording(linkData->relativeTick, linkData->divisor);
        }

        if (linkData->relativeTick % linkData->divisor == 0) {
            triggerStep(tick, linkData->divisor, hold);
        }

        if (!hold) {
            updateOutput(linkData->relativeTick, linkData->divisor);
        }
    } else if (usesMuxClock()) {
        // clocked by the mux section: step interval = clock value * 8 * mux div, recomputed every tick
        auto muxStep = muxTick();
        uint32_t interval = _muxInterval;
        bool started = _sequenceState.step() >= 0;

        if (muxStep == MuxStep::Hold && started) {
            holdStep(tick, interval);
        }
        // a loop of 2+ plays its curves, loop 1 holds flat
        bool holding = started && muxFrozen() && !muxMultiLoop();

        if (muxStep == MuxStep::Advance || (muxStep == MuxStep::Hold && !started)) {
            // record the step that just ended, then advance (after a loop: from the step it started on)
            updateRecording(0, interval);
            _muxPhase = 0;
            muxLoopEnd(_sequenceState);
            _sequenceState.advanceFree(sequence.runMode(), sequence.firstStep(), sequence.lastStep(), rng);
            muxLoopPush(_sequenceState.step());
            triggerStep(tick, interval);
            holding = false;
        } else if (muxStep == MuxStep::None && !holding) {
            ++_muxPhase;
        }

        uint32_t phase = std::min(_muxPhase, interval - 1);

        // freeze: curve phase stops, output holds its current value
        if (!holding) {
            if (muxStep == MuxStep::None) {
                updateRecording(phase, interval);
            }
            updateOutput(phase, interval);
        }

        _linkData.divisor = interval;
        _linkData.relativeTick = _muxCounter;
        _linkData.sequenceState = &_sequenceState;
    } else {
        uint32_t divisor = sequence.divisor() * (CONFIG_PPQN / CONFIG_SEQUENCE_PPQN);
        uint32_t resetDivisor = sequence.resetMeasure() * _engine.measureDivisor();
        uint32_t relativeTick = resetDivisor == 0 ? ownTick(tick) : ownTick(tick) % resetDivisor;


        if (int(_model.project().stepsToStop()) != 0 && int(relativeTick / divisor) == int(_model.project().stepsToStop())) {
            _engine.clockStop();
        }

        // handle reset measure
        if (relativeTick == 0) {
            // the last steps played are kept for loops
            auto loop = _loop;
            reset();
            _loop = loop;
            muxLoopStop();
        }

        // freeze (doc/PATTERN_SYNC_SPEC.md, 5): counted in the track's own steps, like on the mux clock
        bool atStep = relativeTick % divisor == 0;
        bool held = muxFrozen() && _sequenceState.step() >= 0;
        if (atStep && held) {
            holdStep(tick, divisor);
            _loop.held += freezeJumpAhead() ? 0 : 1;
        }
        // a loop of 2+ plays its curves, loop 1 holds flat
        bool holding = held && !muxMultiLoop();

        if (!holding && !(atStep && held)) {
            updateRecording(relativeTick, divisor);
        }

        if (atStep && !held) {
            // advance sequence
            muxLoopEnd(_sequenceState);
            _muxPhase = 0;
            switch (_curveTrack.playMode()) {
            case Types::PlayMode::Aligned:
                _sequenceState.advanceAligned(std::max(0, int(relativeTick / divisor) - _loop.held), sequence.runMode(), sequence.firstStep(), sequence.lastStep(), rng);
                muxLoopPush(_sequenceState.step());
                triggerStep(tick, divisor);
                break;
            case Types::PlayMode::Free:
                _sequenceState.advanceFree(sequence.runMode(), sequence.firstStep(), sequence.lastStep(), rng);
                muxLoopPush(_sequenceState.step());
                triggerStep(tick, divisor);
                break;
            case Types::PlayMode::Last:
                break;
            }
        } else if (!atStep && !holding) {
            ++_muxPhase;
        }

        if (!holding) {
            updateOutput(std::min(_muxPhase, divisor - 1), divisor);
        }

        _linkData.divisor = divisor;
        _linkData.relativeTick = relativeTick;
        _linkData.sequenceState = &_sequenceState;
    }

    TickResult result = TickResult::NoUpdate;

    while (!_gateQueue.empty() && tick >= _gateQueue.front().tick) {
        result |= TickResult::GateUpdate;
        _activity = _gateQueue.front().gate;
        _gateOutput = (!mute() || fill()) && _activity;
        _gateQueue.pop();

        _engine.midiOutputEngine().sendGate(_track.trackIndex(), _gateOutput);
    }

    return result;
}

void CurveTrackEngine::holdStep(uint32_t tick, uint32_t interval) {
    const auto &sequence = *_sequence;
    _sequenceState.clearNextStep();
    if (muxHoldAhead(_sequenceState, 1)) {
        _loop.returnState.advanceFree(sequence.runMode(), sequence.firstStep(), sequence.lastStep(), rng);
    }
    if (muxLoopHold(_sequenceState, muxLoopLength(), true, 1) == LoopStep::Play) {
        // loop of 2+: the looped step plays its curve from the start
        _muxPhase = 0;
        triggerStep(tick, interval);
    } else {
        // freeze: retrigger the held step's gates
        triggerStep(tick, interval, true);
    }
}

void CurveTrackEngine::update(float dt) {
    bool running = _engine.state().running();
    bool recording = isRecording();

    const auto &sequence = *_sequence;
    const auto &range = Types::voltageRangeInfo(_sequence->range());

    // override due to monitoring or recording
    if (CONFIG_NOTE_MONITORING && !running && !recording && _monitorStepIndex >= 0) {
        // step monitoring (first priority)
        const auto &step = sequence.step(_monitorStepIndex);
        float min = float(step.min()) / CurveSequence::Min::Max;
        float max = float(step.max()) / CurveSequence::Max::Max;
        _cvOutput = _cvOutputTarget = range.denormalize(_monitorStepLevel == MonitorLevel::Min ? min : max);
        // pass through to midi engine
        auto &midiOutputEngine = _engine.midiOutputEngine();
        midiOutputEngine.sendCv(_track.trackIndex(), _cvOutput);
    } else if (recording) {
        updateRecordValue();
        _cvOutput = _cvOutputTarget = range.denormalize(_recordValue);
    }

    float offset = mute() ? 0.f : _curveTrack.offsetVolts();

    if (_curveTrack.slideTime() > 0) {
        _cvOutput = Slide::applySlide(_cvOutput, _cvOutputTarget + offset, _curveTrack.slideTime(), dt);
    } else {
        _cvOutput = _cvOutputTarget + offset;
    }
}

void CurveTrackEngine::changePattern() {
    _sequence = &_curveTrack.sequence(pattern());
    _fillSequence = &_curveTrack.sequence(std::min(pattern() + 1, CONFIG_PATTERN_COUNT - 1));
}

void CurveTrackEngine::triggerStep(uint32_t tick, uint32_t divisor, bool gateOnly) {
    int rotate = _curveTrack.rotate();
    int shapeProbabilityBias = _curveTrack.shapeProbabilityBias();
    int gateProbabilityBias = _curveTrack.gateProbabilityBias();

    const auto &sequence = *_sequence;
    if (!gateOnly) {
        _currentStep = SequenceUtils::rotateStep(_sequenceState.step(), sequence.firstStep(), sequence.lastStep(), rotate);
    }
    const auto &step = sequence.step(_currentStep);

    if (!gateOnly) {
        _shapeVariation = evalShapeVariation(step, shapeProbabilityBias);

        bool fillStep = fill() && (rng.nextRange(100) < uint32_t(fillAmount()));
        _fillMode = fillStep ? _curveTrack.fillMode() : CurveTrack::FillMode::None;
    }

    // Trigger gate pattern
    int gate = step.gate();
    for (int i = 0; i < 4; ++i) {
        if (gate & (1 << i) && evalGate(step, gateProbabilityBias)) {
            uint32_t gateStart = (divisor * i) / 4;
            uint32_t gateLength = divisor / 8;
            _gateQueue.pushReplace({ Groove::applySwing(tick + gateStart, swing()), true });
            _gateQueue.pushReplace({ Groove::applySwing(tick + gateStart + gateLength, swing()), false });
        }
    }
}

void CurveTrackEngine::updateOutput(uint32_t relativeTick, uint32_t divisor) {
    if (_sequenceState.step() < 0) {
        return;
    }

    const auto &sequence = *_sequence;
    const auto &range = Types::voltageRangeInfo(sequence.range());

    _currentStepFraction = float(relativeTick % divisor) / divisor;

    if (mute()) {
        switch (_curveTrack.muteMode()) {
        case CurveTrack::MuteMode::LastValue:
            // keep value
            break;
        case CurveTrack::MuteMode::Zero:
            _cvOutputTarget = 0.f;
            break;
        case CurveTrack::MuteMode::Min:
            _cvOutputTarget = range.lo;
            break;
        case CurveTrack::MuteMode::Max:
            _cvOutputTarget = range.hi;
            break;
        case CurveTrack::MuteMode::Last:
            break;
        }
    } else {
        bool fillVariation = _fillMode == CurveTrack::FillMode::Variation;
        bool fillNextPattern = _fillMode == CurveTrack::FillMode::NextPattern;
        bool fillInvert = _fillMode == CurveTrack::FillMode::Invert;

        const auto &evalSequence = fillNextPattern ? *_fillSequence : *_sequence;
        const auto &step = evalSequence.step(_currentStep);

        float value = evalStepShape(step, _shapeVariation || fillVariation, fillInvert, _currentStepFraction, _sequenceState.direction());
        value = range.denormalize(value);

        float min = float(_curveTrack.min()) / CurveSequence::Min::Max;
        float max = float(_curveTrack.max()) / CurveSequence::Max::Max;


        _cvOutputTarget = min + value * (max - min);
    }

    _engine.midiOutputEngine().sendCv(_track.trackIndex(), _cvOutputTarget);
}

bool CurveTrackEngine::isRecording() const {
    bool val =
        _engine.state().recording() &&
        _curveTrack.curveCvInput() != Types::CurveCvInput::Off;

    if (!_model.project().useMultiCvRec()) {
        return val && _model.project().selectedTrackIndex() == _track.trackIndex();
    }
    return val;
}

void CurveTrackEngine::updateRecordValue() {
    auto &sequence = *_sequence;
    const auto &range = Types::voltageRangeInfo(sequence.range());
    auto curveCvInput = _curveTrack.curveCvInput();

    switch (curveCvInput) {
    case Types::CurveCvInput::Cv1:
    case Types::CurveCvInput::Cv2:
    case Types::CurveCvInput::Cv3:
    case Types::CurveCvInput::Cv4:
        _recordValue = range.normalize(_engine.cvInput().channel(int(curveCvInput) - int(Types::CurveCvInput::Cv1)));
        break;
    default:
        _recordValue = 0.f;
        break;
    }
}

void CurveTrackEngine::updateRecording(uint32_t relativeTick, uint32_t divisor) {
    if (!isRecording()) {
        _recorder.reset();
        return;
    }

    updateRecordValue();

    if (_recorder.write(relativeTick, divisor, _recordValue) && _sequenceState.step() >= 0) {
        auto &sequence = *_sequence;
        int rotate = _curveTrack.rotate();
        auto &step = sequence.step(SequenceUtils::rotateStep(_sequenceState.step(), sequence.firstStep(), sequence.lastStep(), rotate));
        auto match = _recorder.matchCurve();
        step.setShape(match.type);
        step.setMinNormalized(match.min);
        step.setMaxNormalized(match.max);
    }
}
