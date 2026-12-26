#include "MuxSection.h"
#include "ProjectVersion.h"

//----------------------------------------
// MuxSequence
//----------------------------------------

void MuxSequence::clearSettings() {
    // set last step first, setFirstStep() clamps to it
    _firstStep = 0;
    _lastStep = 15;
    setDivisor(12);
    setResetMeasure(0);
    setRunMode(Types::RunMode::Forward);
}

void MuxSequence::writeSettings(VersionedSerializedWriter &writer) const {
    writer.write(_divisor);
    writer.write(_resetMeasure);
    writer.write(_runMode);
    writer.write(_firstStep);
    writer.write(_lastStep);
}

void MuxSequence::readSettings(VersionedSerializedReader &reader) {
    reader.read(_divisor);
    reader.read(_resetMeasure);
    reader.read(_runMode);
    reader.read(_firstStep);
    reader.read(_lastStep);

    // sanitize
    setDivisor(_divisor);
    setResetMeasure(_resetMeasure);
    setRunMode(_runMode);
    _firstStep = clamp(int(_firstStep), 0, CONFIG_STEP_COUNT - 1);
    _lastStep = clamp(int(_lastStep), int(_firstStep), CONFIG_STEP_COUNT - 1);
}

//----------------------------------------
// MuxClockSequence
//----------------------------------------

const char *MuxClockSequence::valueName(int value) {
    switch (value) {
    case 3:  return "1/32";
    case 4:  return "1/16T";
    case 6:  return "1/16";
    case 8:  return "1/8T";
    case 9:  return "1/16.";
    case 12: return "1/8";
    case 16: return "1/4T";
    case 18: return "1/8.";
    case 24: return "1/4";
    case 32: return "1/2T";
    case 36: return "1/4.";
    case 48: return "1/2";
    case 72: return "1/2.";
    case 96: return "1/1";
    default: return nullptr;
    }
}

void MuxClockSequence::printValue(StringBuilder &str, int value) {
    const char *name = valueName(value);
    if (name) {
        str("%d %s", value, name);
    } else {
        str("%d", value);
    }
}

void MuxClockSequence::editStep(int index, int value, bool shift) {
    if (shift) {
        // jump between values that have a musical name
        int current = step(index);
        int dir = value > 0 ? 1 : -1;
        for (int v = current + dir; v >= MinValue && v <= MaxValue; v += dir) {
            if (valueName(v)) {
                setStep(index, v);
                return;
            }
        }
    } else {
        setStep(index, step(index) + value);
    }
}

void MuxClockSequence::clear() {
    clearSettings();
    clearSteps();
    _freezeMuxClk = false;
}

void MuxClockSequence::clearSteps() {
    _steps.fill(DefaultValue);
}

void MuxClockSequence::write(VersionedSerializedWriter &writer) const {
    writeSettings(writer);
    writeArray(writer, _steps);
    writer.write(_freezeMuxClk);
}

void MuxClockSequence::read(VersionedSerializedReader &reader) {
    readSettings(reader);
    readArray(reader, _steps);
    for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
        setStep(i, _steps[i]);
    }
    // added in Version43, older projects load with Off
    _freezeMuxClk = false;
    reader.read(_freezeMuxClk, ProjectVersion::Version43);
}

//----------------------------------------
// MuxFreezeSequence
//----------------------------------------

void MuxFreezeSequence::clear() {
    clearSettings();
    clearSteps();
}

void MuxFreezeSequence::clearSteps() {
    _steps = 0;
    for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
        setProbability(i, Probability::Max);
    }
    _loopRepeats.fill(0);
}

void MuxFreezeSequence::write(VersionedSerializedWriter &writer) const {
    writeSettings(writer);
    writer.write(_steps);
    writeArray(writer, _probabilities);
    writeArray(writer, _loopRepeats);
}

void MuxFreezeSequence::read(VersionedSerializedReader &reader) {
    readSettings(reader);
    reader.read(_steps);
    // added in Version42, older projects load with 100% on every step
    if (reader.dataVersion() >= ProjectVersion::Version42) {
        readArray(reader, _probabilities);
    } else {
        for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
            setProbability(i, Probability::Max);
        }
    }
    // added in Version49, older projects load as loop 1, repeats infinite (the classic freeze)
    if (reader.dataVersion() >= ProjectVersion::Version49) {
        readArray(reader, _loopRepeats);
    } else {
        _loopRepeats.fill(0);
    }
}

//----------------------------------------
// MuxMidiConfig
//----------------------------------------

constexpr int MuxMidiConfig::DefaultNotes[MuxMidiConfig::ControlCount];
constexpr int MuxMidiConfig::OldRepeatNote;
constexpr int MuxMidiConfig::OctaCC;
constexpr int MuxMidiConfig::DefaultLoopBaseNote;
constexpr int MuxMidiConfig::LoopNoteCount;
constexpr int MuxMidiConfig::DefaultOctaChannel;
constexpr int MuxMidiConfig::DefaultOctaThreshold;
constexpr int MuxMidiConfig::DefaultOctaOutValue;
constexpr int MuxMidiConfig::DefaultOctaOutRelease;
constexpr int MuxMidiConfig::OctaReleaseOff;

void MuxMidiConfig::clear() {
    _sendEnabled = DefaultSendEnabled;
    _outPort = Port::Midi;
    _outChannel = DefaultChannel;
    _inPort = Port::Midi;
    _inChannel = DefaultChannel;
    for (int i = 0; i < ControlCount; ++i) {
        _outNotes[i] = DefaultNotes[i];
        _inNotes[i] = DefaultNotes[i];
    }
    _outLoopBaseNote = DefaultLoopBaseNote;
    _inLoopBaseNote = DefaultLoopBaseNote;
    _extMuxIn = true;
    _busScope = BusScope::AllTracks;
    _outSource = OutSource::Auto;
    setFrz2Send(Frz2Send::ClkStopKeys);
    clearOcta();
    clearPatternSync();
}

void MuxMidiConfig::clearPatternSync() {
    _patternNote = DefaultPatternNote;
    setPatternIn(PatternPort::Midi);
    _patternInAsPage = false;
    _songPatternChange = true;
    setHermodOut(PatternPort::Off);
    _hermodChannel = DefaultHermodChannel;
}

void MuxMidiConfig::clearOcta() {
    _octaInEnabled = false;
    _octaInPort = Port::Midi;
    _octaInChannel = DefaultOctaChannel;
    _octaThreshold = DefaultOctaThreshold;
    _octaOutEnabled = false;
    _octaOutPort = Port::Midi;
    _octaOutChannel = DefaultOctaChannel;
    _octaOutValue = DefaultOctaOutValue;
    _octaOutRelease = DefaultOctaOutRelease;
}

// clock, reset and freeze note (the repeat and frz2 notes came later and are stored at the end)
static void writeNotes(VersionedSerializedWriter &writer, const uint8_t *notes) {
    for (int i = 0; i < MuxMidiConfig::Repeat; ++i) {
        writer.write(notes[i]);
    }
}

static void readNotes(VersionedSerializedReader &reader, uint8_t *notes) {
    for (int i = 0; i < MuxMidiConfig::Repeat; ++i) {
        reader.read(notes[i]);
    }
}

void MuxMidiConfig::write(VersionedSerializedWriter &writer) const {
    writer.write(_sendEnabled);
    writer.write(_outPort);
    writer.write(_outChannel);
    writeNotes(writer, _outNotes);
    writer.write(_inPort);
    writer.write(_inChannel);
    writeNotes(writer, _inNotes);
    writer.write(uint8_t(_octaInEnabled));
    writer.write(_octaInPort);
    writer.write(_octaInChannel);
    writer.write(_octaThreshold);
    writer.write(uint8_t(_octaOutEnabled));
    writer.write(_octaOutPort);
    writer.write(_octaOutChannel);
    writer.write(_octaOutValue);
    writer.write(_octaOutRelease);
    writer.write(_outLoopBaseNote);
    writer.write(_inLoopBaseNote);
    writer.write(_extMuxIn);
    writer.write(_busScope);
    writer.write(_outSource);
    writer.write(_outNotes[Repeat]);
    writer.write(_inNotes[Repeat]);
    writer.write(_patternNote);
    writer.write(uint8_t(_patternIn));
    writer.write(uint8_t(_patternInAsPage));
    writer.write(uint8_t(_songPatternChange));
    writer.write(uint8_t(_hermodOut));
    writer.write(uint8_t(_hermodChannel));
    writer.write(_outNotes[Freeze2]);
    writer.write(_inNotes[Freeze2]);
    writer.write(uint8_t(_frz2Send));
}

void MuxMidiConfig::read(VersionedSerializedReader &reader) {
    reader.read(_sendEnabled);
    reader.read(_outPort);
    reader.read(_outChannel);
    readNotes(reader, _outNotes);
    reader.read(_inPort);
    reader.read(_inChannel);
    readNotes(reader, _inNotes);
    // octa freeze added in Version47, older projects load the defaults (both off)
    if (reader.dataVersion() >= ProjectVersion::Version47) {
        uint8_t enabled;
        reader.read(enabled);
        _octaInEnabled = enabled != 0;
        reader.read(_octaInPort);
        reader.read(_octaInChannel);
        reader.read(_octaThreshold);
        reader.read(enabled);
        _octaOutEnabled = enabled != 0;
        reader.read(_octaOutPort);
        reader.read(_octaOutChannel);
        reader.read(_octaOutValue);
        reader.read(_octaOutRelease);
        setOctaInPort(_octaInPort);
        setOctaInChannel(_octaInChannel);
        setOctaThreshold(_octaThreshold);
        setOctaOutPort(_octaOutPort);
        setOctaOutChannel(_octaOutChannel);
        setOctaOutValue(_octaOutValue);
        setOctaOutRelease(_octaOutRelease);
    } else {
        clearOcta();
    }
    // loop notes added in Version50, older projects get the default (C1)
    if (reader.dataVersion() >= ProjectVersion::Version50) {
        reader.read(_outLoopBaseNote);
        reader.read(_inLoopBaseNote);
        setOutLoopBaseNote(_outLoopBaseNote);
        setInLoopBaseNote(_inLoopBaseNote);
    } else {
        _outLoopBaseNote = DefaultLoopBaseNote;
        _inLoopBaseNote = DefaultLoopBaseNote;
    }
    // ext mux in added in Version52, older projects load both off
    if (reader.dataVersion() >= ProjectVersion::Version52) {
        reader.read(_extMuxIn);
        // before Version59 this was ext freeze to mux tracks (off / on)
        reader.read(_busScope);
        setBusScope(_busScope);
    } else {
        _extMuxIn = false;
        _busScope = BusScope::MuxExt;
    }
    // out source added in Version56, older projects keep sending what they sent (a mux slave: nothing)
    if (reader.dataVersion() >= ProjectVersion::Version56) {
        reader.read(_outSource);
        setOutSource(_outSource);
    } else {
        _outSource = OutSource::Internal;
    }
    // repeat notes added in Version57, older projects get the default
    if (reader.dataVersion() >= ProjectVersion::Version57) {
        reader.read(_outNotes[Repeat]);
        reader.read(_inNotes[Repeat]);
    } else {
        _outNotes[Repeat] = DefaultNotes[Repeat];
        _inNotes[Repeat] = DefaultNotes[Repeat];
    }
    // pattern sync added in Version59, older projects get the defaults
    clearPatternSync();
    if (reader.dataVersion() >= ProjectVersion::Version59) {
        reader.read(_patternNote);
        setPatternNote(_patternNote);
        uint8_t value;
        reader.read(value);
        setPatternIn(PatternPort(value));
        reader.read(value);
        _patternInAsPage = value;
        reader.read(value);
        _songPatternChange = value;
        reader.read(value);
        setHermodOut(PatternPort(value));
        reader.read(value);
        setHermodChannel(value);
    }
    // frz2 added in Version60. It took the old default note of repeat, which moves to its new default
    if (reader.dataVersion() >= ProjectVersion::Version60) {
        reader.read(_outNotes[Freeze2]);
        reader.read(_inNotes[Freeze2]);
        uint8_t value;
        reader.read(value);
        setFrz2Send(Frz2Send(value));
    } else {
        for (uint8_t *notes : { _outNotes, _inNotes }) {
            notes[Freeze2] = DefaultNotes[Freeze2];
            if (notes[Repeat] == OldRepeatNote) {
                notes[Repeat] = DefaultNotes[Repeat];
            }
        }
        setFrz2Send(Frz2Send::ClkStopKeys);
    }

    // sanitize
    setOutPort(_outPort);
    setOutChannel(_outChannel);
    setInPort(_inPort);
    setInChannel(_inChannel);
    for (int i = 0; i < ControlCount; ++i) {
        setOutNote(Control(i), _outNotes[i]);
        setInNote(Control(i), _inNotes[i]);
    }
}

//----------------------------------------
// MuxSection
//----------------------------------------

void MuxSection::clear() {
    _resetMeasure = 0;
    _freezeClockRun = false;
    _resetOnPatternChange = true;
    _freezeJumpAhead = true;
    _midi.clear();
    for (int i = 0; i < SequenceCount; ++i) {
        clearPattern(i);
    }
}

void MuxSection::clearPattern(int patternIndex) {
    _clockSequences[patternIndex].clear();
    _freezeSequences[patternIndex].clear();
}

void MuxSection::copyPattern(int src, int dst) {
    _clockSequences[dst] = _clockSequences[src];
    _freezeSequences[dst] = _freezeSequences[src];
}

void MuxSection::write(VersionedSerializedWriter &writer) const {
    writeArray(writer, _clockSequences);
    writeArray(writer, _freezeSequences);
    writer.write(_resetMeasure);
    _midi.write(writer);
    writer.write(bool(_freezeClockRun));
    writer.write(bool(_resetOnPatternChange));
    writer.write(bool(_freezeJumpAhead));
}

void MuxSection::read(VersionedSerializedReader &reader) {
    readArray(reader, _clockSequences);
    readArray(reader, _freezeSequences);
    // added in Version41, older projects keep the cleared defaults
    if (reader.dataVersion() >= ProjectVersion::Version41) {
        reader.read(_resetMeasure);
        setResetMeasure(_resetMeasure);
        _midi.read(reader);
    }
    // added in Version57, older projects load with Stop
    bool value = false;
    reader.read(value, ProjectVersion::Version57);
    _freezeClockRun = value;
    // added in Version59: reset on pattern change is on in older projects too, they keep resuming after a freeze
    value = true;
    reader.read(value, ProjectVersion::Version59);
    _resetOnPatternChange = value;
    value = false;
    reader.read(value, ProjectVersion::Version59);
    _freezeJumpAhead = value;
}
