#include "MuxEngine.h"

#include "Engine.h"

#include <algorithm>

MuxEngine::MuxEngine(Engine &engine, Model &model) :
    _engine(engine),
    _model(model)
{
    reset();
}

void MuxEngine::reset() {
    _clockState.reset();
    _freezeState.reset();
    _freezeRollPassed = false;
    _seqRun.active = false;
    _seqRun.spent = false;
    _pulseCounter = 0;
    _pulseStarted = false;
    _patternResetPending = false;
    _trackReset = false;
    _muxOrigin = 0;
    _trackOrigin = 0;
    allNotesOff();
    resetRemote();
    _octaFrozen = false;
    _octaLastFrozen = false;
    // transport start: RST OUT pulses on the first tick
    _startPending = true;
    _clockOutputTicks = 0;
    _resetOutputTicks = 0;
}

void MuxEngine::stop() {
    _stoppedTime = 0.f;
    _manualFreeze = false;
    _patternResetPending = false;
    _octaFrozen = false;
    // stopped while frozen: the octatrack gets its release value
    releaseOctaOut();
    _octaLastFrozen = false;
    allNotesOff();
    _startPending = false;
    _clockOutputTicks = 0;
    _resetOutputTicks = 0;
    if (receiving()) {
        releaseRemote();
    }
}

void MuxEngine::patternChanged(int pattern, bool different, bool canReset) {
    bool received = pattern == _receivedPattern;
    _receivedPattern = -1;

    const auto &section = _model.project().muxSection();
    const auto &midi = section.midi();
    bool reset = canReset && section.resetOnPatternChange();
    if (!different && !reset) {
        return;
    }

    if (!received && midi.sendEnabled()) {
        sendPatternNote(pattern, PatternNoteLength);
    }
    if (midi.hermodOut() != MuxMidiConfig::PatternPort::Off) {
        send(midi.hermodOut() == MuxMidiConfig::PatternPort::Usb ? PortUsb : PortMidi,
             MidiMessage::makeProgramChange(midi.hermodChannel(), MuxMidiConfig::HermodFirstProgram + pattern));
    }
    // received: the reset note follows on its own. Stopped: transport start begins at step 1 anyway
    if (!received && reset && _engine.state().running()) {
        _patternResetPending = true;
    }
}

bool MuxEngine::receivePattern(MidiPort port, const MidiMessage &message) {
    const auto &midi = _model.project().muxSection().midi();
    if (!(message.isNoteOn() || message.isNoteOff()) || port == MidiPort::CvGate ||
        !midi.patternInMatches(port == MidiPort::UsbMidi) || message.channel() != midi.inChannel()) {
        return false;
    }
    int pattern = midi.inPattern(message.note());
    if (pattern < 0) {
        return false;
    }

    updateMirror();
    if (message.isNoteOn()) {
        if (_mirroring) {
            sendPatternNote(pattern, 0.f);
        }
        // like selecting it on the pattern page: not while a snapshot is active
        auto &playState = _model.project().playState();
        if (!playState.snapshotActive()) {
            bool synced = midi.patternInAsPage() &&
                _model.settings().userSettings().get<PatternChange>(SettingPatternChange)->getValue() == 1;
            _receivedPattern = pattern;
            playState.selectPattern(pattern, synced ? PlayState::Synced : PlayState::Immediate);
        }
    } else if (_mirroring && _patternNoteTime <= 0.f && _soundingPattern.note == midi.patternNote() + pattern) {
        patternNoteOff();
    }
    return true;
}

void MuxEngine::sendPatternNote(int pattern, float length) {
    patternNoteOff();
    const auto &midi = _model.project().muxSection().midi();
    _soundingPattern.ports = outPorts();
    _soundingPattern.channel = midi.outChannel();
    _soundingPattern.note = midi.patternNote() + pattern;
    _patternNoteTime = length;
    send(_soundingPattern.ports, MidiMessage::makeNoteOn(_soundingPattern.channel, _soundingPattern.note, 127));
}

void MuxEngine::patternNoteOff() {
    if (_soundingPattern.ports) {
        send(_soundingPattern.ports, MidiMessage::makeNoteOff(_soundingPattern.channel, _soundingPattern.note));
        _soundingPattern.ports = 0;
    }
    _patternNoteTime = 0.f;
}

bool MuxEngine::tick(uint32_t tick) {
    bool patternReset = _patternResetPending;
    _patternResetPending = false;

    if (remote()) {
        // local mux section bypassed, only received notes are sent (mux midi mirror), and the unit's own pattern resets
        updateMirror();
        if (!_mirroring) {
            allNotesOff();
        }
        releaseShortNotes();
        bool received = tickRemote(tick);
        bool reset = received || patternReset;
        _extReset = reset;
        updateTrackReset(tick, patternReset || (received && busAllTracks()));
        if (patternReset) {
            sendReset(_remotePeriod / 2);
        }
        updateLoopGenerations();
        // clock outputs follow the received notes, pulse width capped by the time between the last two clock notes
        bool start = _startPending;
        _startPending = false;
        tickOutputs(reset || start, _remotePulse, clockStopped(), _remoteLastPulseValid ? _remotePeriod : 0);
        tickOctaOut(frozen());
        return reset;
    }

    // ext mux in: the received notes, for the Mux Ext tracks and, depending on Bus Frz/Reset, the other tracks
    bool received = false;
    if (extIn()) {
        received = tickRemote(tick);
    } else {
        _remotePulse = false;
    }
    _extReset = received || patternReset;
    updateTrackReset(tick, patternReset || (received && busAllTracks()));

    // mux reset measure: sequences count ticks from the last mux reset, the measures from the last pattern reset or
    // received reset
    bool restart = patternReset || (received && busScope() != MuxMidiConfig::BusScope::MuxExt);
    if (restart) {
        _muxOrigin = tick;
    }
    uint32_t muxResetDivisor = _model.project().muxSection().resetMeasure() * _engine.measureDivisor();
    uint32_t sequenceTick = muxResetDivisor == 0 ? tick - _muxOrigin : (tick - _muxOrigin) % muxResetDivisor;
    bool measureReset = muxResetDivisor != 0 && sequenceTick == 0;
    bool muxReset = restart || measureReset;

    // freeze first, so the clock speed sequence sees this tick's freeze state (freeze mux clk)
    if (tickSequence(_freezeState, freezeSequence(), sequenceTick)) {
        // roll once on arrival, the result holds for the whole step (doc/GATE_FREEZE_SPEC.md, 2)
        const auto &sequence = freezeSequence();
        int step = _freezeState.step();
        int probability = (step >= 0 && step < CONFIG_STEP_COUNT) ? sequence.probability(step) : MuxFreezeSequence::Probability::Max;
        _freezeRollPassed = int(_rng.nextRange(MuxFreezeSequence::Probability::Range)) <= probability;
        updateSequenceRun();
    }
    if (clockSequence().freezeMuxClk()) {
        tickClockSequenceHeld(sequenceTick);
    } else {
        tickSequence(_clockState, clockSequence(), sequenceTick);
    }

    if (muxReset) {
        _pulseStarted = false;
    }

    updateLoopGenerations();
    // a received reset is only passed on by the mirror, like the received freeze
    tickMidi(patternReset || (measureReset && !restart), patternReset);

    bool start = _startPending;
    _startPending = false;
    if (_model.project().clockSetup().clockOutputSource() == ClockSetup::ClockOutputSource::MuxExt) {
        // CLK OUT / RST OUT follow the received notes
        tickOutputs(_extReset || start, _remotePulse, extClockStopped(), _remoteLastPulseValid ? _remotePeriod : 0);
    } else {
        tickOutputs(muxReset || start, _pulse, clockStopped(), uint32_t(clockValue()) * MuxClockSequence::TicksPerUnit);
    }
    tickOctaOut(frozen());

    return muxReset;
}

void MuxEngine::updateTrackReset(uint32_t tick, bool reset) {
    _trackReset = reset;
    if (reset) {
        _trackOrigin = tick;
    }
}

// same stepping as an aligned track sequence: own divisor, run mode and reset measure
template<typename Sequence>
bool MuxEngine::tickSequence(SequenceState &state, const Sequence &sequence, uint32_t tick) {
    uint32_t divisor = sequence.divisor() * (CONFIG_PPQN / CONFIG_SEQUENCE_PPQN);
    uint32_t resetDivisor = sequence.resetMeasure() * _engine.measureDivisor();
    uint32_t relativeTick = resetDivisor == 0 ? tick : tick % resetDivisor;

    if (relativeTick == 0) {
        state.reset();
    }

    if (relativeTick % divisor == 0) {
        state.advanceAligned(relativeTick / divisor, sequence.runMode(), sequence.firstStep(), sequence.lastStep(), _rng);
        return true;
    }
    return false;
}

// Freeze mux clk (doc/GATE_FREEZE_SPEC.md, 5): same step timing (divisor, reset measure) as tickSequence, but the
// position advances one step per step boundary and only while not frozen, so after freeze ends the sequence
// continues from the held step at its next own step boundary. A reset (own reset measure, mux reset measure,
// transport start) always moves it to the first step, even while frozen.
void MuxEngine::tickClockSequenceHeld(uint32_t tick) {
    const auto &sequence = clockSequence();
    uint32_t divisor = sequence.divisor() * (CONFIG_PPQN / CONFIG_SEQUENCE_PPQN);
    uint32_t resetDivisor = sequence.resetMeasure() * _engine.measureDivisor();
    uint32_t relativeTick = resetDivisor == 0 ? tick : tick % resetDivisor;

    if (relativeTick == 0) {
        _clockState.reset();
        _clockState.advanceFree(sequence.runMode(), sequence.firstStep(), sequence.lastStep(), _rng);
    } else if (relativeTick % divisor == 0 && !frozen()) {
        _clockState.advanceFree(sequence.runMode(), sequence.firstStep(), sequence.lastStep(), _rng);
    }
}

// live stutter / beat repeat first, then the freeze sequence, then the received loop. The other sources (Mux Freeze route,
// manual freeze, octa freeze) hold one step.
int MuxEngine::freezeLoop(Follow follow, uint8_t sources) const {
    auto lets = [sources] (Track::FreezeSource source) { return (sources & Track::freezeBit(source)) != 0; };
    // Mux Ext tracks only follow the received notes; in MuxSlave manual and octa freeze work on top of them
    bool own = follow != Follow::Received || remote();

    if (own && lets(Track::FreezeSource::Manual) && liveLoopLength() > 0) {
        return liveLoopLength();
    }
    if (own && lets(Track::FreezeSource::Int) && sequenceFrozen()) {
        return _seqRun.loop;
    }
    if (receivedFrozen(follow, sources)) {
        return _remoteLoopLength;
    }
    if (own && ((lets(Track::FreezeSource::Int) && !remote() && _routeFreeze) ||
                (lets(Track::FreezeSource::Manual) && _manualFreeze) ||
                (lets(Track::FreezeSource::Ext) && octaFreezeIn()))) {
        return 1;
    }
    return 0;
}

bool MuxEngine::receivedFrozen(Follow follow, uint8_t sources) const {
    if (!extFrozen() || !remoteFrozen(sources)) {
        return false;
    }
    switch (follow) {
    case Follow::Received:  return true;
    case Follow::Own:       return busAllTracks();
    default:                return remote() || busScope() != MuxMidiConfig::BusScope::MuxExt;
    }
}

uint8_t MuxEngine::freezeId(Follow follow, uint8_t sources) const {
    // a new freeze sequence run or a received loop note starts a new loop only where that freeze applies
    bool sequence = follow != Follow::Received && (sources & Track::freezeBit(Track::FreezeSource::Int));
    return (sequence ? _seqRun.id : 0) + (receivedFrozen(follow, sources) ? _remoteLoopId : 0);
}

uint8_t MuxEngine::trackLoopGeneration(int trackIndex, Follow follow, uint8_t sources) const {
    auto &state = _loopGenerations[trackIndex];
    state.update(freezeLoop(follow, sources), freezeId(follow, sources));
    return state.generation;
}

void MuxEngine::updateLoopGenerations() {
    _loopGeneration.update(freezeLoop(Follow::Internal, Track::AllFreezeSources), freezeId(Follow::Internal, Track::AllFreezeSources));
    for (int i = 0; i < CONFIG_TRACK_COUNT; ++i) {
        _engine.trackEngine(i).muxLoopGeneration();
    }
}

bool MuxEngine::sequenceStepLit() const {
    int step = _freezeState.step();
    if (step < 0 || step >= CONFIG_STEP_COUNT) {
        return false;
    }
    return freezeSequence().step(step) && _freezeRollPassed;
}

bool MuxEngine::sequenceFrozen() const {
    return !remote() && sequenceStepLit() && !_seqRun.spent;
}

// on every freeze step arrival
void MuxEngine::updateSequenceRun() {
    if (!sequenceStepLit()) {
        _seqRun.active = false;
        _seqRun.spent = false;
        return;
    }
    const auto &sequence = freezeSequence();
    int step = _freezeState.step();
    int loop = sequence.loop(step);
    int repeats = sequence.repeats(step);
    if (_seqRun.active && _seqRun.loop == loop && _seqRun.repeats == repeats) {
        // same values as the lit step before: the same loop continues (spent stays spent)
        return;
    }
    _seqRun.active = true;
    _seqRun.spent = false;
    _seqRun.loop = loop;
    _seqRun.repeats = repeats;
    _seqRun.pulses = 0;
    ++_seqRun.id;
}

// on every mux pulse (mux div 1), before the tracks see it: the pulse after loop x repeats pulses advances
void MuxEngine::countSequenceRunPulse() {
    if (!_seqRun.active || _seqRun.spent || _seqRun.repeats == MuxFreezeSequence::RepeatsInfinite) {
        return;
    }
    if (++_seqRun.pulses > uint32_t(_seqRun.loop) * _seqRun.repeats) {
        _seqRun.spent = true;
    }
}

int MuxEngine::clockValue() const {
    // a Mux Clock route overrides the clock speed sequence (which keeps running in the background)
    if (_routeClockValue > 0) {
        return _routeClockValue;
    }
    const auto &sequence = clockSequence();
    int step = _clockState.step();
    // before the first step (or after pattern edits moved the range), use the first step
    if (step < 0 || step >= CONFIG_STEP_COUNT) {
        step = sequence.firstStep();
    }
    return sequence.step(step);
}

bool MuxEngine::frozen() const {
    return freezeLoop(Follow::Internal, Track::AllFreezeSources) > 0;
}

bool MuxEngine::ownFrozen(bool includeOcta) const {
    // a Mux Freeze route above its threshold, manual freeze, live stutter, beat repeat or octa freeze in force freeze,
    // ignoring the freeze probability
    return _manualFreeze || (includeOcta && octaFreezeIn()) ||
           (!remote() && (_routeFreeze || _stutter > 0 || _beatRepeat > 0 || sequenceFrozen()));
}

bool MuxEngine::sendsFreeze2() const {
    const auto &section = _model.project().muxSection();
    bool stopKeys = _manualFreeze || _stutter > 0;
    switch (section.midi().frz2Send()) {
    case MuxMidiConfig::Frz2Send::ClkStopKeys:  return stopKeys && !section.freezeClockRun();
    case MuxMidiConfig::Frz2Send::AllKeys:      return stopKeys || _beatRepeat > 0;
    default:                                    return false;
    }
}

bool MuxEngine::ownFreezeStopsClock() const {
    if (_model.project().muxSection().freezeClockRun()) {
        return false;
    }
    // every own source except beat repeat
    if (_manualFreeze || octaFreezeIn()) {
        return true;
    }
    return !remote() && (_routeFreeze || _stutter > 0 || sequenceFrozen());
}

// stopped as soon as one active source is a freeze, all of them have to be repeats to keep it running
bool MuxEngine::clockStopped() const {
    return ownFreezeStopsClock() || ((remote() || extFreezeToMuxActive()) && extClockStopped());
}

//----------------------------------------
// mux midi out
//----------------------------------------

// release clock / reset / loop notes after half a pulse interval
void MuxEngine::releaseShortNotes() {
    for (int i = 0; i < MuxMidiConfig::ControlCount; ++i) {
        auto &sounding = _sounding[i];
        if (sounding.ports && sounding.offCountdown > 0 && --sounding.offCountdown == 0) {
            noteOff(MuxMidiConfig::Control(i));
        }
    }
    if (_soundingLoop.ports && _soundingLoop.offCountdown > 0 && --_soundingLoop.offCountdown == 0) {
        loopNoteOff();
    }
}

// the unit's own reset: also sent while mirroring and in MuxSlave (a pattern change by hand on a unit inside a chain)
void MuxEngine::sendReset(uint32_t offTicks) {
    if (_model.project().muxSection().midi().sendEnabled()) {
        noteOn(MuxMidiConfig::Reset);
        _sounding[MuxMidiConfig::Reset].offCountdown = std::max(uint32_t(1), offTicks);
    }
}

void MuxEngine::tickMidi(bool muxReset, bool patternReset) {
    updateMirror();
    releaseShortNotes();

    // pulse clock (mux div 1), stepped even when not sending so it is in phase when sending is enabled
    uint32_t interval = uint32_t(clockValue()) * MuxClockSequence::TicksPerUnit;
    bool pulse = !_pulseStarted || ++_pulseCounter >= interval;
    if (pulse) {
        _pulseCounter = 0;
        _pulseStarted = true;
        countSequenceRunPulse();
    }
    _pulse = pulse;

    // only the unit's own freeze is sent, never the received one (ext freeze to mux tracks)
    bool frozen = ownFrozen(true);

    if (!sendEnabled()) {
        // release whatever is still sounding, e.g. when sending was turned off while freeze was held
        if (!_mirroring) {
            allNotesOff();
        }
        if (patternReset) {
            sendReset(interval / 2);
        }
        return;
    }

    uint32_t offTicks = std::max(uint32_t(1), interval / 2);

    // reset goes out before the clock pulse of the same tick
    if (muxReset) {
        sendReset(offTicks);
    }
    if (pulse) {
        noteOn(MuxMidiConfig::Clock);
        _sounding[MuxMidiConfig::Clock].offCountdown = offTicks;
    }
    // frz2 goes off first, so a track following only frz2 doesn't take the loop note of a freeze that goes on
    if (!sendsFreeze2()) {
        noteOff(MuxMidiConfig::Freeze2);
    }
    // loop note first: on freeze on, and on every new loop (length change, new freeze step values) while frozen
    if (frozen) {
        uint8_t generation = _loopGeneration.generation;
        bool sounding = _sounding[MuxMidiConfig::Freeze].ports || _sounding[MuxMidiConfig::Repeat].ports;
        if (generation != _loopNoteGeneration || !sounding) {
            _loopNoteGeneration = generation;
            sendLoopNote(loopLength(), offTicks);
        }
    }
    // freeze note while CLK OUT is stopped, repeat note while it runs. On a change of kind the new note goes on before
    // the old one goes off, so a receiver never sees a gap
    bool stops = ownFreezeStopsClock();
    auto held = stops ? MuxMidiConfig::Freeze : MuxMidiConfig::Repeat;
    auto other = stops ? MuxMidiConfig::Repeat : MuxMidiConfig::Freeze;
    if (frozen && !_sounding[held].ports) {
        noteOn(held);
        _sounding[held].offCountdown = 0;
    }
    if (sendsFreeze2() && !_sounding[MuxMidiConfig::Freeze2].ports) {
        noteOn(MuxMidiConfig::Freeze2);
        _sounding[MuxMidiConfig::Freeze2].offCountdown = 0;
    }
    noteOff(other);
    if (!frozen) {
        noteOff(held);
    }
}

void MuxEngine::tickOutputs(bool reset, bool pulse, bool stopped, uint32_t interval) {
    // pulses already high run their full width, also when freeze starts
    if (_clockOutputTicks > 0) {
        --_clockOutputTicks;
    }
    if (_resetOutputTicks > 0) {
        --_resetOutputTicks;
    }

    // output pulse setting (ms) in ticks, at least one tick, like the master clock output
    float ms = _model.project().clockSetup().clockOutputPulse();
    uint32_t width = std::max(uint32_t(1), uint32_t(_engine.tempo() * CONFIG_PPQN * ms / (60.f * 1000.f)));
    // capped at half the interval, so fast rates never merge into one long high
    if (interval > 0) {
        width = std::min(width, std::max(uint32_t(1), interval / 2));
    }

    // freeze never blocks the reset
    if (reset) {
        _resetOutputTicks = width;
    }
    if (pulse && !stopped) {
        _clockOutputTicks = width;
    }
}

uint8_t MuxEngine::outPorts() const {
    switch (_model.project().muxSection().midi().outPort()) {
    case MuxMidiConfig::Port::Midi: return PortMidi;
    case MuxMidiConfig::Port::Usb:  return PortUsb;
    default:                        return PortMidi | PortUsb;
    }
}

void MuxEngine::noteOn(MuxMidiConfig::Control control) {
    if (control == MuxMidiConfig::Clock) {
        ++_stats.sentClockOns;
        if (_sounding[control].ports) {
            ++_stats.sentOnWhileOn;
        }
    }
    // a note still sounding (interval shortened below the note length) is released first
    noteOff(control);

    const auto &midi = _model.project().muxSection().midi();
    auto &sounding = _sounding[control];
    sounding.ports = outPorts();
    sounding.channel = midi.outChannel();
    sounding.note = midi.outNote(control);
    send(sounding.ports, MidiMessage::makeNoteOn(sounding.channel, sounding.note, 127));
}

void MuxEngine::noteOff(MuxMidiConfig::Control control) {
    auto &sounding = _sounding[control];
    if (sounding.ports) {
        if (control == MuxMidiConfig::Clock) {
            ++_stats.sentClockOffs;
        }
        send(sounding.ports, MidiMessage::makeNoteOff(sounding.channel, sounding.note));
        sounding.ports = 0;
        sounding.offCountdown = 0;
    }
}

void MuxEngine::allNotesOff() {
    for (int i = 0; i < MuxMidiConfig::ControlCount; ++i) {
        noteOff(MuxMidiConfig::Control(i));
    }
    loopNoteOff();
    patternNoteOff();
}

void MuxEngine::sendLoopNote(int length, uint32_t offTicks) {
    loopNoteOff();
    const auto &midi = _model.project().muxSection().midi();
    _soundingLoop.ports = outPorts();
    _soundingLoop.loopLength = length;
    _soundingLoop.channel = midi.outChannel();
    _soundingLoop.note = midi.outLoopBaseNote() + clamp(length, 1, int(MuxMidiConfig::LoopNoteCount)) - 1;
    _soundingLoop.offCountdown = offTicks;
    send(_soundingLoop.ports, MidiMessage::makeNoteOn(_soundingLoop.channel, _soundingLoop.note, 127));
}

void MuxEngine::loopNoteOff() {
    if (_soundingLoop.ports) {
        send(_soundingLoop.ports, MidiMessage::makeNoteOff(_soundingLoop.channel, _soundingLoop.note));
        _soundingLoop.ports = 0;
        _soundingLoop.offCountdown = 0;
    }
}

void MuxEngine::send(uint8_t ports, const MidiMessage &message) {
    if (ports & PortMidi) {
        _engine.sendMidi(MidiPort::Midi, 0, message);
    }
    if (ports & PortUsb) {
        _engine.sendMidi(MidiPort::UsbMidi, 0, message);
    }
}

//----------------------------------------
// mux midi mirror
//----------------------------------------

// The sounding notes belong to the own mux section or to the mirror, on a switch they are released.
void MuxEngine::updateMirror() {
    bool mirroring = _model.project().muxSection().midi().sendsMirror(remote());
    if (mirroring == _mirroring) {
        return;
    }
    _mirroring = mirroring;
    allNotesOff();
    if (_mirroring && !_remoteTimedOut) {
        mirrorHeldFreeze();
    }
}

void MuxEngine::mirrorControl(MuxMidiConfig::Control control, bool on) {
    if (!_mirroring) {
        return;
    }
    if (on) {
        noteOn(control);
        _sounding[control].offCountdown = 0;    // until its note off is received
    } else {
        noteOff(control);
    }
}

void MuxEngine::mirrorLoopNote(int length, bool on) {
    if (!_mirroring) {
        return;
    }
    if (on) {
        sendLoopNote(length, 0);
    } else if (_soundingLoop.loopLength == length) {
        loopNoteOff();
    }
}

// The received freeze is still held but was released downstream (clock notes were missing, or the mirror was just
// switched on): it is sent again, with its loop note first.
void MuxEngine::mirrorHeldFreeze() {
    bool freeze = _remoteFreezeNote && !_sounding[MuxMidiConfig::Freeze].ports;
    bool repeat = _remoteRepeatNote && !_sounding[MuxMidiConfig::Repeat].ports;
    bool freeze2 = _remoteFreeze2Note && !_sounding[MuxMidiConfig::Freeze2].ports;
    if (freeze || repeat || freeze2) {
        mirrorLoopNote(_remoteLoopLength, true);
        mirrorLoopNote(_remoteLoopLength, false);
    }
    if (freeze) {
        mirrorControl(MuxMidiConfig::Freeze, true);
    }
    if (repeat) {
        mirrorControl(MuxMidiConfig::Repeat, true);
    }
    if (freeze2) {
        mirrorControl(MuxMidiConfig::Freeze2, true);
    }
}

//----------------------------------------
// MuxSlave
//----------------------------------------

void MuxEngine::tickOctaOut(bool frozen) {
    const auto &midi = _model.project().muxSection().midi();
    bool wasFrozen = _octaLastFrozen;
    _octaLastFrozen = frozen;

    if (!midi.octaOutEnabled()) {
        // switched off while the out value is out: release it
        releaseOctaOut();
        return;
    }

    if (frozen && !wasFrozen) {
        // a freeze started by octa freeze in alone is not sent back
        if (ownFrozen(false) || receivedFrozen(Follow::Internal, Track::AllFreezeSources)) {
            uint8_t ports = midi.octaOutPort() == MuxMidiConfig::Port::Midi ? PortMidi :
                            midi.octaOutPort() == MuxMidiConfig::Port::Usb ? PortUsb : (PortMidi | PortUsb);
            _octaOutSentPorts = ports;
            _octaOutSentChannel = midi.octaOutChannel();
            _octaOutSent = true;
            sendOcta(ports, midi.octaOutChannel(), midi.octaOutValue());
        }
    } else if (!frozen && wasFrozen) {
        releaseOctaOut();
    }
}

void MuxEngine::releaseOctaOut() {
    if (!_octaOutSent) {
        return;
    }
    _octaOutSent = false;
    int release = _model.project().muxSection().midi().octaOutRelease();
    if (release != MuxMidiConfig::OctaReleaseOff) {
        sendOcta(_octaOutSentPorts, _octaOutSentChannel, release);
    }
}

void MuxEngine::sendOcta(uint8_t ports, int channel, int value) {
    send(ports, MidiMessage::makeControlChange(channel, MuxMidiConfig::OctaCC, value));
    // a CC 48 coming back (octatrack or MIDI thru) is ignored for a moment
    _octaIgnoreTime = OctaIgnoreTime;
}

bool MuxEngine::octaFreezeIn() const {
    return _octaFrozen && _model.project().muxSection().midi().octaInEnabled();
}

// octa freeze in: CC 48 on the octa in port and channel, consumed (also while stopped or ignored), so routes,
// tracks and recording never see it
bool MuxEngine::receiveOcta(MidiPort port, const MidiMessage &message) {
    const auto &midi = _model.project().muxSection().midi();
    if (!midi.octaInEnabled() || !message.isControlChange() || message.controlNumber() != MuxMidiConfig::OctaCC) {
        return false;
    }
    if (port == MidiPort::CvGate || !MuxMidiConfig::portMatches(midi.octaInPort(), port == MidiPort::UsbMidi)) {
        return false;
    }
    if (message.channel() != midi.octaInChannel()) {
        return false;
    }
    // stopped: ignored (stop clears the state); just sent one: possibly our own CC coming back
    if (_engine.state().running() && _octaIgnoreTime <= 0.f) {
        _octaFrozen = message.controlValue() >= midi.octaThreshold();
    }
    return true;
}

bool MuxEngine::receiveMidi(MidiPort port, const MidiMessage &message) {
    if (receiveOcta(port, message) || receivePattern(port, message)) {
        return true;
    }
    if (!receiving() || !(message.isNoteOn() || message.isNoteOff())) {
        return false;
    }

    const auto &midi = _model.project().muxSection().midi();
    if (port == MidiPort::CvGate || !MuxMidiConfig::portMatches(midi.inPort(), port == MidiPort::UsbMidi)) {
        return false;
    }
    if (message.channel() != midi.inChannel()) {
        return false;
    }
    updateMirror();
    auto control = midi.inControl(message.note());
    if (control == MuxMidiConfig::ControlCount) {
        // loop length note: used by the next freeze, or starts a new loop now if already frozen
        int length = midi.inLoopLength(message.note());
        if (length == 0) {
            return false;
        }
        if (message.isNoteOn()) {
            _remoteLoopLength = length;
            ++_remoteLoopId;
        }
        mirrorLoopNote(length, message.isNoteOn());
        return true;
    }

    bool running = _engine.state().running();

    // passed on first, whatever this unit does with it
    if (message.isNoteOn() && control == MuxMidiConfig::Clock && _remoteTimedOut) {
        mirrorHeldFreeze();
    }
    mirrorControl(control, message.isNoteOn());

    if (message.isNoteOn()) {
        switch (control) {
        case MuxMidiConfig::Clock:
            ++_stats.clockOns;
            // time between clock notes sets the timeout, so slow clock speeds never time out
            if (_remoteHaveClock) {
                _remoteGap = std::min(_remoteSilence, float(MaxRemoteGap));
            }
            _remoteHaveClock = true;
            _remoteSilence = 0.f;
            _remoteTimedOut = false;
            // pulses only count while the local transport runs (started by MIDI start)
            if (!running) {
                // ext mux in (Master / Slave mode): the unit's own transport decides, nothing resumes it
                if (!remote()) {
                    ++_stats.clockOnsStopped;
                    break;
                }
                // stopped (a lost start, a stray or damaged stop byte) while the master is still sending clock
                // notes: continue, so the slave can never stay stopped. Positions are kept, the next mux reset
                // lines the tracks up with the master again.
                if (_stoppedTime < ResumeDelay) {
                    ++_stats.clockOnsStopped;
                    break;
                }
                ++_stats.resumes;
                _engine.clock().muxSlaveResume();
            }
            if (_remotePendingPulses < MaxPendingPulses) {
                ++_remotePendingPulses;
            } else {
                ++_stats.clockOnsDropped;
            }
            break;
        case MuxMidiConfig::Reset:
            ++_stats.resetOns;
            if (running) {
                _remoteResetPending = true;
            }
            break;
        case MuxMidiConfig::Freeze:
            ++_stats.freezeOns;
            _remoteFreezeNote = true;
            break;
        case MuxMidiConfig::Repeat:
            ++_stats.freezeOns;
            _remoteRepeatNote = true;
            break;
        case MuxMidiConfig::Freeze2:
            ++_stats.freezeOns;
            _remoteFreeze2Note = true;
            break;
        default:
            break;
        }
    } else if (control == MuxMidiConfig::Freeze) {
        ++_stats.freezeOffs;
        _remoteFreezeNote = false;
    } else if (control == MuxMidiConfig::Repeat) {
        ++_stats.freezeOffs;
        _remoteRepeatNote = false;
    } else if (control == MuxMidiConfig::Freeze2) {
        ++_stats.freezeOffs;
        _remoteFreeze2Note = false;
    } else if (control == MuxMidiConfig::Clock) {
        ++_stats.clockOffs;
    }

    // note on and note off of a control note are always consumed, so they never reach tracks, routing or recording
    return true;
}

bool MuxEngine::tickRemote(uint32_t tick) {
    // reset before the pulse of the same tick: restarted tracks play their first step on this pulse
    bool reset = _remoteResetPending;
    _remoteResetPending = false;
    if (reset) {
        ++_stats.resets;
    }

    // one received pulse per engine tick
    _remotePulse = _remotePendingPulses > 0;
    if (_remotePulse) {
        ++_stats.pulses;
        --_remotePendingPulses;
        if (_remoteLastPulseValid && tick > _remoteLastPulseTick) {
            _remotePeriod = tick - _remoteLastPulseTick;
        }
        _remoteLastPulseTick = tick;
        _remoteLastPulseValid = true;
    }

    return reset;
}

void MuxEngine::update(float dt) {
    updateMirror();

    if (_patternNoteTime > 0.f && (_patternNoteTime -= dt) <= 0.f) {
        patternNoteOff();
    }

    // octa freeze in switched off: the state is cleared
    if (!_model.project().muxSection().midi().octaInEnabled()) {
        _octaFrozen = false;
    }
    _octaIgnoreTime = std::max(0.f, _octaIgnoreTime - dt);

    if (!receiving()) {
        if (!_remoteTimedOut || remoteFrozen()) {
            // left MuxSlave mode / ext mux in switched off: drop the remote state
            releaseRemote();
            resetRemote();
        }
        return;
    }

    _stoppedTime = _engine.state().running() ? 0.f : std::min(_stoppedTime + dt, 10.f);

    // keeps counting after a timeout, so the gap to the next clock note is still measured
    _remoteSilence = std::min(_remoteSilence + dt, 2.f * MaxRemoteGap);
    if (!_remoteTimedOut && _remoteSilence >= remoteTimeout()) {
        // clock notes stopped arriving (e.g. cable unplugged): nothing may hang. The received
        // freeze state is kept and applies again when clock notes come back, because the master
        // sends freeze only when it changes.
        ++_stats.timeouts;
        if (_mirroring) {
            // the units further down the chain let go too
            allNotesOff();
        }
        releaseRemote(true);
    }
}

float MuxEngine::remoteTimeout() const {
    float gap = _remoteGap;
    if (gap <= 0.f) {
        // gap not measured yet (fewer than two clock notes): allow the slowest clock speed at the local tempo
        float tempo = std::max(1.f, _engine.tempo());
        gap = MuxClockSequence::MaxValue * MuxClockSequence::TicksPerUnit * 60.f / (tempo * CONFIG_PPQN);
    }
    return std::max(float(RemoteTimeout), 2.f * gap);
}

void MuxEngine::resetRemote() {
    _remoteLoopLength = 1;
    _remotePendingPulses = 0;
    _remoteResetPending = false;
    _remotePulse = false;
    _remoteFreezeNote = false;
    _remoteRepeatNote = false;
    _remoteFreeze2Note = false;
    _remoteLastPulseValid = false;
    _remotePeriod = DefaultRemotePeriod;
    _remoteSilence = 0.f;
    _remoteTimedOut = true;
    _remoteHaveClock = false;
    _remoteGap = 0.f;
}

void MuxEngine::releaseRemote(bool keepFreeze) {
    if (!keepFreeze) {
        _remoteFreezeNote = false;
        _remoteRepeatNote = false;
        _remoteFreeze2Note = false;
    }
    _remotePendingPulses = 0;
    _remotePulse = false;
    _remoteTimedOut = true;
    _engine.releaseMuxGates();
}
