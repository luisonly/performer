#pragma once

#include "Config.h"
#include "Bitfield.h"
#include "Types.h"
#include "Serialize.h"
#include "ModelUtils.h"

#include "core/math/Math.h"
#include "core/utils/StringBuilder.h"

#include <array>
#include <cstdint>

// The Mux Section holds a master sequencer made of two independent sequences:
// - Clock Speed: each step holds a clock value (in 1/96 notes) that sets how fast following tracks advance
// - Freeze: each step is on/off; when on, following tracks hold their position but keep retriggering gates
// Both sequences are stored per pattern. See doc/mux section spec.md.

// Settings shared by both mux sequences (they control how fast the mux sequence itself steps).
class MuxSequence {
public:
    // divisor (in CONFIG_SEQUENCE_PPQN units, like track sequences)

    int divisor() const { return _divisor; }
    void setDivisor(int divisor) {
        _divisor = ModelUtils::clampDivisor(divisor);
    }

    int indexedDivisor() const { return ModelUtils::divisorToIndex(divisor()); }
    void setIndexedDivisor(int index) {
        int divisor = ModelUtils::indexToDivisor(index);
        if (divisor > 0) {
            setDivisor(divisor);
        }
    }

    void editDivisor(int value, bool shift) {
        setDivisor(ModelUtils::adjustedByDivisor(divisor(), value, shift));
    }

    void printDivisor(StringBuilder &str) const {
        ModelUtils::printDivisor(str, divisor());
    }

    // resetMeasure

    int resetMeasure() const { return _resetMeasure; }
    void setResetMeasure(int resetMeasure) {
        _resetMeasure = clamp(resetMeasure, 0, 128);
    }

    void editResetMeasure(int value, bool shift) {
        setResetMeasure(ModelUtils::adjustedByPowerOfTwo(resetMeasure(), value, shift));
    }

    void printResetMeasure(StringBuilder &str) const {
        if (resetMeasure() == 0) {
            str("off");
        } else {
            str("%d %s", resetMeasure(), resetMeasure() > 1 ? "bars" : "bar");
        }
    }

    // runMode

    Types::RunMode runMode() const { return _runMode; }
    void setRunMode(Types::RunMode runMode) {
        _runMode = ModelUtils::clampedEnum(runMode);
    }

    void editRunMode(int value, bool shift) {
        setRunMode(ModelUtils::adjustedEnum(runMode(), value));
    }

    void printRunMode(StringBuilder &str) const {
        str(Types::runModeName(runMode()));
    }

    // firstStep

    int firstStep() const { return _firstStep; }
    void setFirstStep(int firstStep) {
        _firstStep = clamp(firstStep, 0, lastStep());
    }

    void editFirstStep(int value, bool shift) {
        if (shift) {
            offsetFirstAndLastStep(value);
        } else {
            setFirstStep(firstStep() + value);
        }
    }

    void printFirstStep(StringBuilder &str) const {
        str("%d", firstStep() + 1);
    }

    // lastStep

    int lastStep() const { return std::max(int(_firstStep), int(_lastStep)); }
    void setLastStep(int lastStep) {
        _lastStep = clamp(lastStep, firstStep(), CONFIG_STEP_COUNT - 1);
    }

    void editLastStep(int value, bool shift) {
        if (shift) {
            offsetFirstAndLastStep(value);
        } else {
            setLastStep(lastStep() + value);
        }
    }

    void printLastStep(StringBuilder &str) const {
        str("%d", lastStep() + 1);
    }

protected:
    void clearSettings();
    void writeSettings(VersionedSerializedWriter &writer) const;
    void readSettings(VersionedSerializedReader &reader);

private:
    void offsetFirstAndLastStep(int value) {
        value = clamp(value, -firstStep(), CONFIG_STEP_COUNT - 1 - lastStep());
        if (value > 0) {
            setLastStep(lastStep() + value);
            setFirstStep(firstStep() + value);
        } else {
            setFirstStep(firstStep() + value);
            setLastStep(lastStep() + value);
        }
    }

    uint16_t _divisor;
    uint8_t _resetMeasure;
    Types::RunMode _runMode;
    uint8_t _firstStep;
    uint8_t _lastStep;
};

class MuxClockSequence : public MuxSequence {
public:
    // clock values are in mux units: 1 unit = 1/96 note = 24 PPQN
    static constexpr int MinValue = 1;
    static constexpr int MaxValue = 96;
    static constexpr int DefaultValue = 6; // 1/16

    // number of engine ticks per mux unit (192 / 24)
    static constexpr int TicksPerUnit = CONFIG_PPQN / 24;

    // musical name of a clock value, or nullptr if it has none
    static const char *valueName(int value);
    static void printValue(StringBuilder &str, int value);

    int step(int index) const { return _steps[index]; }
    void setStep(int index, int value) {
        _steps[index] = clamp(value, MinValue, MaxValue);
    }

    void editStep(int index, int value, bool shift);

    // freezeMuxClk (doc/GATE_FREEZE_SPEC.md, 5): while the mux section is frozen, the clock speed
    // sequence holds its position (its own step timing keeps running)
    bool freezeMuxClk() const { return _freezeMuxClk; }
    void setFreezeMuxClk(bool freezeMuxClk) { _freezeMuxClk = freezeMuxClk; }
    void editFreezeMuxClk(int value, bool shift) { setFreezeMuxClk(value > 0); }
    void printFreezeMuxClk(StringBuilder &str) const { str(_freezeMuxClk ? "On" : "Off"); }

    void clear();
    void clearSteps();

    void write(VersionedSerializedWriter &writer) const;
    void read(VersionedSerializedReader &reader);

private:
    std::array<uint8_t, CONFIG_STEP_COUNT> _steps;
    bool _freezeMuxClk = false;
};

class MuxFreezeSequence : public MuxSequence {
public:
    static_assert(CONFIG_STEP_COUNT <= 64, "freeze steps are stored in a 64-bit mask");

    // per step probability, same range and roll as NoteSequence::GateProbability (doc/GATE_FREEZE_SPEC.md, 2):
    // freezes if rng.nextRange(Probability::Range) <= probability, Max = 100%
    typedef UnsignedValue<4> Probability;

    bool step(int index) const { return (_steps >> index) & 1; }
    void setStep(int index, bool on) {
        if (on) {
            _steps |= (uint64_t(1) << index);
        } else {
            _steps &= ~(uint64_t(1) << index);
        }
    }
    void toggleStep(int index) { setStep(index, !step(index)); }

    // probability (two steps per byte)
    int probability(int index) const { return (_probabilities[index / 2] >> ((index % 2) * 4)) & 0xf; }
    void setProbability(int index, int probability) {
        int shift = (index % 2) * 4;
        uint8_t &byte = _probabilities[index / 2];
        byte = (byte & ~(0xf << shift)) | (Probability::clamp(probability) << shift);
    }
    void editProbability(int index, int value) { setProbability(index, probability(index) + value); }
    static void printProbability(StringBuilder &str, int probability) {
        str("%.1f%%", 100.f * probability / Probability::Max);
    }

    // loop (doc/STUTTER_LOOP_SPEC.md, 4): while a freeze step is on, the tracks loop their last 1-8 steps
    static constexpr int LoopMin = 1;
    static constexpr int LoopMax = 8;
    int loop(int index) const { return (_loopRepeats[index] & 0x7) + 1; }
    void setLoop(int index, int loop) {
        _loopRepeats[index] = (_loopRepeats[index] & ~0x7) | (clamp(loop, LoopMin, LoopMax) - 1);
    }
    void editLoop(int index, int value) { setLoop(index, loop(index) + value); }

    // repeats: the loop ends after this many passes even if the freeze step is still on (0 = infinite)
    static constexpr int RepeatsInfinite = 0;
    static constexpr int RepeatsMax = 16;
    int repeats(int index) const { return _loopRepeats[index] >> 3; }
    void setRepeats(int index, int repeats) {
        _loopRepeats[index] = (_loopRepeats[index] & 0x7) | (clamp(repeats, 0, RepeatsMax) << 3);
    }
    // edit order: 1, 2, ... 16, infinite
    void editRepeats(int index, int value) {
        int order = repeats(index) == RepeatsInfinite ? RepeatsMax + 1 : repeats(index);
        order = clamp(order + value, 1, RepeatsMax + 1);
        setRepeats(index, order > RepeatsMax ? RepeatsInfinite : order);
    }
    static void printRepeats(StringBuilder &str, int repeats) {
        if (repeats == RepeatsInfinite) {
            str("INF");
        } else {
            str("%d", repeats);
        }
    }

    void clear();
    void clearSteps();

    void write(VersionedSerializedWriter &writer) const;
    void read(VersionedSerializedReader &reader);

private:
    uint64_t _steps;
    std::array<uint8_t, CONFIG_STEP_COUNT / 2> _probabilities;
    // bits 0-2: loop - 1, bits 3-7: repeats (0 = infinite). 0 = loop 1, infinite (the classic freeze)
    std::array<uint8_t, CONFIG_STEP_COUNT> _loopRepeats;
};

// MIDI sync of the mux section (doc/MUX_MIDI_SYNC_SPEC.md): a master broadcasts clock pulse, reset and freeze
// as control notes, a unit in MuxSlave clock mode follows them. Stored per project.
class MuxMidiConfig {
public:
    enum class Port : uint8_t {
        Midi,
        Usb,
        Both,
        Last
    };

    static const char *portName(Port port) {
        switch (port) {
        case Port::Midi:    return "MIDI";
        case Port::Usb:     return "USB";
        case Port::Both:    return "Both";
        case Port::Last:    break;
        }
        return nullptr;
    }

    static bool portMatches(Port port, bool usb) {
        return port == Port::Both || (usb ? port == Port::Usb : port == Port::Midi);
    }

    enum Control {
        Clock,
        Reset,
        Freeze,
        Repeat,     // a freeze that keeps CLK OUT running (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 7)
        Freeze2,    // sent on top of freeze / repeat for freezes made with keys (doc/FRZ2_NORST_SPEC.md, 1)
        ControlCount
    };

    static const char *controlName(Control control) {
        switch (control) {
        case Clock:         return "Clock";
        case Reset:         return "Reset";
        case Freeze:        return "Freeze";
        case Repeat:        return "Repeat";
        case Freeze2:       return "Frz2";
        case ControlCount:  break;
        }
        return nullptr;
    }

    // defaults (doc/GATE_FREEZE_SPEC.md, 4): mux midi out on, channel 15, C#0 / D0 / D#0, repeat C3, frz2 E0
    // (MIDI notes 13 / 14 / 15 / 48 / 16 with the firmware's octave convention, C4 = 60)
    static constexpr bool DefaultSendEnabled = true;
    static constexpr int DefaultChannel = 14; // 0-based
    static constexpr int DefaultNotes[ControlCount] = { 13, 14, 15, 48, 16 };
    static constexpr int OldRepeatNote = 16;    // default before Version60

    static void printChannel(StringBuilder &str, int channel) { str("%d", channel + 1); }
    static void printNote(StringBuilder &str, int note) {
        Types::printMidiNote(str, note);
        str(" (%d)", note);
    }

    // what is sent (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 6): the unit's own mux section, or the received mux notes passed on
    enum class OutSource : uint8_t {
        Auto,       // MuxSlave: the received notes, else the own mux section
        Internal,   // the own mux section (nothing in MuxSlave)
        ExtMirror,  // the received notes (MuxSlave, or Ext Mux In on)
        Last
    };

    static const char *outSourceName(OutSource source) {
        switch (source) {
        case OutSource::Auto:       return "Auto";
        case OutSource::Internal:   return "Internal";
        case OutSource::ExtMirror:  return "Ext Mirror";
        case OutSource::Last:       break;
        }
        return nullptr;
    }

    // send

    OutSource outSource() const { return _outSource; }
    void setOutSource(OutSource source) { _outSource = ModelUtils::clampedEnum(source); }
    void editOutSource(int value, bool shift) { setOutSource(ModelUtils::adjustedEnum(outSource(), value)); }
    void printOutSource(StringBuilder &str) const { str(outSourceName(outSource())); }

    // the unit's own mux section is sent / the received mux notes are passed on (never both)
    bool sendsInternal(bool muxSlave) const { return _sendEnabled && !muxSlave && _outSource != OutSource::ExtMirror; }
    bool sendsMirror(bool muxSlave) const {
        return _sendEnabled && (muxSlave ? _outSource != OutSource::Internal : (_outSource == OutSource::ExtMirror && _extMuxIn));
    }

    bool sendEnabled() const { return _sendEnabled; }
    void setSendEnabled(bool enabled) { _sendEnabled = enabled; }
    void editSendEnabled(int value, bool shift) { setSendEnabled(value > 0); }
    void printSendEnabled(StringBuilder &str) const { str(_sendEnabled ? "On" : "Off"); }

    Port outPort() const { return _outPort; }
    void setOutPort(Port port) { _outPort = ModelUtils::clampedEnum(port); }
    void editOutPort(int value, bool shift) { setOutPort(ModelUtils::adjustedEnum(outPort(), value)); }
    void printOutPort(StringBuilder &str) const { str(portName(outPort())); }

    int outChannel() const { return _outChannel; }
    void setOutChannel(int channel) { _outChannel = clamp(channel, 0, 15); }
    void editOutChannel(int value, bool shift) { setOutChannel(outChannel() + value); }
    void printOutChannel(StringBuilder &str) const { printChannel(str, outChannel()); }

    int outNote(Control control) const { return _outNotes[control]; }
    void setOutNote(Control control, int note) { _outNotes[control] = clamp(note, 0, 127); }
    void editOutNote(Control control, int value, bool shift) { setOutNote(control, outNote(control) + value * (shift ? 12 : 1)); }
    void printOutNote(Control control, StringBuilder &str) const { printNote(str, outNote(control)); }

    // receive

    Port inPort() const { return _inPort; }
    void setInPort(Port port) { _inPort = ModelUtils::clampedEnum(port); }
    void editInPort(int value, bool shift) { setInPort(ModelUtils::adjustedEnum(inPort(), value)); }
    void printInPort(StringBuilder &str) const { str(portName(inPort())); }

    int inChannel() const { return _inChannel; }
    void setInChannel(int channel) { _inChannel = clamp(channel, 0, 15); }
    void editInChannel(int value, bool shift) { setInChannel(inChannel() + value); }
    void printInChannel(StringBuilder &str) const { printChannel(str, inChannel()); }

    int inNote(Control control) const { return _inNotes[control]; }
    void setInNote(Control control, int note) { _inNotes[control] = clamp(note, 0, 127); }
    void editInNote(Control control, int value, bool shift) { setInNote(control, inNote(control) + value * (shift ? 12 : 1)); }
    void printInNote(Control control, StringBuilder &str) const { printNote(str, inNote(control)); }

    // which of the unit's own freezes also send the frz2 note, always together with freeze / repeat
    enum class Frz2Send : uint8_t {
        Off,
        ClkStopKeys,    // live stutter and manual freeze while they stop CLK OUT
        AllKeys,        // live stutter, beat repeat and manual freeze
        Last
    };

    static const char *frz2SendName(Frz2Send send) {
        switch (send) {
        case Frz2Send::Off:         return "Off";
        case Frz2Send::ClkStopKeys: return "Clk Stop Keys";
        case Frz2Send::AllKeys:     return "All Keys";
        case Frz2Send::Last:        break;
        }
        return nullptr;
    }

    Frz2Send frz2Send() const { return Frz2Send(_frz2Send); }
    void setFrz2Send(Frz2Send send) { _frz2Send = int(ModelUtils::clampedEnum(send)); }
    void editFrz2Send(int value, bool shift) { setFrz2Send(ModelUtils::adjustedEnum(frz2Send(), value)); }
    void printFrz2Send(StringBuilder &str) const { str(frz2SendName(frz2Send())); }

    // loop length notes (doc/STUTTER_LOOP_SPEC.md, 5): base + 0 .. base + 7 = loop of 1 .. 8 steps, sent before the
    // freeze note on (and on every new loop while frozen), on the send channel / port; received on the receive ones
    static constexpr int DefaultLoopBaseNote = 24;  // C1
    static constexpr int LoopNoteCount = 8;
    static constexpr int LoopBaseNoteMax = 127 - (LoopNoteCount - 1);

    int outLoopBaseNote() const { return _outLoopBaseNote; }
    void setOutLoopBaseNote(int note) { _outLoopBaseNote = clamp(note, 0, LoopBaseNoteMax); }
    void editOutLoopBaseNote(int value, bool shift) { setOutLoopBaseNote(outLoopBaseNote() + value * (shift ? 12 : 1)); }
    void printOutLoopBaseNote(StringBuilder &str) const { printNote(str, outLoopBaseNote()); }

    int inLoopBaseNote() const { return _inLoopBaseNote; }
    void setInLoopBaseNote(int note) { _inLoopBaseNote = clamp(note, 0, LoopBaseNoteMax); }
    void editInLoopBaseNote(int value, bool shift) { setInLoopBaseNote(inLoopBaseNote() + value * (shift ? 12 : 1)); }
    void printInLoopBaseNote(StringBuilder &str) const { printNote(str, inLoopBaseNote()); }

    // ext mux in (doc/STUTTER_LOOP_SPEC.md, 7): in Master / Slave mode the received notes drive the Mux Ext tracks
    bool extMuxIn() const { return _extMuxIn; }
    void setExtMuxIn(bool on) { _extMuxIn = on; }
    void editExtMuxIn(int value, bool shift) { setExtMuxIn(value > 0); }
    void printExtMuxIn(StringBuilder &str) const { str(_extMuxIn ? "On" : "Off"); }

    // tracks the received freeze / repeat, loop length and reset reach (doc/PATTERN_SYNC_SPEC.md, 5). In MuxSlave the
    // Mux and Mux Ext tracks always follow them, only All Tracks adds the tracks on their own clock.
    enum class BusScope : uint8_t {
        MuxExt,     // Mux Ext tracks only
        MuxTracks,  // Mux tracks and the clock speed / freeze sequences too
        AllTracks,  // tracks on their own clock too
        Last
    };

    static const char *busScopeName(BusScope scope) {
        switch (scope) {
        case BusScope::MuxExt:      return "Mux Ext";
        case BusScope::MuxTracks:   return "Mux Tracks";
        case BusScope::AllTracks:   return "All Tracks";
        case BusScope::Last:        break;
        }
        return nullptr;
    }

    BusScope busScope() const { return _busScope; }
    void setBusScope(BusScope scope) { _busScope = ModelUtils::clampedEnum(scope); }
    void editBusScope(int value, bool shift) { setBusScope(ModelUtils::adjustedEnum(busScope(), value)); }
    void printBusScope(StringBuilder &str) const { str(busScopeName(busScope())); }

    // pattern change (doc/PATTERN_SYNC_SPEC.md, 1 - 3)

    enum class PatternPort : uint8_t {
        Off,
        Midi,
        Usb,
        Last
    };

    static const char *patternPortName(PatternPort port) {
        switch (port) {
        case PatternPort::Off:  return "Off";
        case PatternPort::Midi: return "MIDI";
        case PatternPort::Usb:  return "USB";
        case PatternPort::Last: break;
        }
        return nullptr;
    }

    // pattern notes: base + 0 .. base + 15 = pattern 1 .. 16, received on the receive channel and sent on the send
    // port and channel
    static constexpr int DefaultPatternNote = 32;   // G#1
    static constexpr int PatternNoteCount = CONFIG_PATTERN_COUNT;
    static constexpr int PatternNoteMax = 127 - (PatternNoteCount - 1);

    int patternNote() const { return _patternNote; }
    void setPatternNote(int note) { _patternNote = clamp(note, 0, PatternNoteMax); }
    void editPatternNote(int value, bool shift) { setPatternNote(patternNote() + value * (shift ? 12 : 1)); }
    void printPatternNote(StringBuilder &str) const { printNote(str, patternNote()); }

    PatternPort patternIn() const { return PatternPort(_patternIn); }
    void setPatternIn(PatternPort port) { _patternIn = int(ModelUtils::clampedEnum(port)); }
    void editPatternIn(int value, bool shift) { setPatternIn(ModelUtils::adjustedEnum(patternIn(), value)); }
    void printPatternIn(StringBuilder &str) const { str(patternPortName(patternIn())); }

    bool patternInMatches(bool usb) const { return patternIn() == (usb ? PatternPort::Usb : PatternPort::Midi); }

    // received changes: immediate, or like the Pattern page (Pattern Change user setting)
    bool patternInAsPage() const { return _patternInAsPage; }
    void setPatternInAsPage(bool on) { _patternInAsPage = on; }
    void editPatternInAsPage(int value, bool shift) { setPatternInAsPage(value > 0); }
    void printPatternInAsPage(StringBuilder &str) const { str(_patternInAsPage ? "As Pat Page" : "Immediate"); }

    // a new song slot counts as a pattern change (pattern note, hermod+ program change, reset on pattern change)
    bool songPatternChange() const { return _songPatternChange; }
    void setSongPatternChange(bool on) { _songPatternChange = on; }
    void editSongPatternChange(int value, bool shift) { setSongPatternChange(value > 0); }
    void printSongPatternChange(StringBuilder &str) const { str(_songPatternChange ? "On" : "Off"); }

    // Squarp Hermod+: a program change selects its sequence. Its manual doesn't say whether program 0 or 1 is SE1.
    static constexpr int HermodFirstProgram = 0;
    static constexpr int DefaultHermodChannel = 15; // 0-based

    PatternPort hermodOut() const { return PatternPort(_hermodOut); }
    void setHermodOut(PatternPort port) { _hermodOut = int(ModelUtils::clampedEnum(port)); }
    void editHermodOut(int value, bool shift) { setHermodOut(ModelUtils::adjustedEnum(hermodOut(), value)); }
    void printHermodOut(StringBuilder &str) const { str(patternPortName(hermodOut())); }

    int hermodChannel() const { return _hermodChannel; }
    void setHermodChannel(int channel) { _hermodChannel = clamp(channel, 0, 15); }
    void editHermodChannel(int value, bool shift) { setHermodChannel(hermodChannel() + value); }
    void printHermodChannel(StringBuilder &str) const { printChannel(str, hermodChannel()); }

    // pattern (0-15) of a received note, -1 if it is not a pattern note (control and loop notes win)
    int inPattern(int note) const {
        int pattern = note - _patternNote;
        return pattern >= 0 && pattern < PatternNoteCount && inControl(note) == ControlCount && inLoopLength(note) == 0 ? pattern : -1;
    }

    // a control or loop note inside the pattern note range: that pattern can't be sent / received
    bool patternNoteOverlap() const {
        auto inRange = [this] (int note) { return note >= _patternNote && note < _patternNote + PatternNoteCount; };
        for (int i = 0; i < ControlCount; ++i) {
            if (inRange(_inNotes[i]) || inRange(_outNotes[i])) {
                return true;
            }
        }
        return inRange(_inLoopBaseNote) || inRange(_inLoopBaseNote + LoopNoteCount - 1) ||
               inRange(_outLoopBaseNote) || inRange(_outLoopBaseNote + LoopNoteCount - 1);
    }

    // ext mux in and mux midi out on the USB port and the same channel: the unit could hear its own notes (DIN in and
    // out are separate jacks, and both are on by default)
    bool extEchoRisk(bool muxSlave) const {
        return !muxSlave && _extMuxIn && sendsInternal(false) && _inChannel == _outChannel && portMatches(_inPort, true) && portMatches(_outPort, true);
    }

    // received notes passed on to the USB port and channel they come from (DIN in and out are separate jacks)
    bool mirrorEchoRisk(bool muxSlave) const {
        return sendsMirror(muxSlave) && _inChannel == _outChannel && portMatches(_inPort, true) && portMatches(_outPort, true);
    }

    // loop length (1-8) of a received note on the receive channel, 0 if it is not a loop note (control notes win)
    int inLoopLength(int note) const {
        if (inControl(note) != ControlCount) {
            return 0;
        }
        int length = note - _inLoopBaseNote + 1;
        return (length >= 1 && length <= LoopNoteCount) ? length : 0;
    }

    // two control notes on the same note (in or out): only the first one works
    bool controlNoteOverlap() const {
        for (int i = 0; i < ControlCount; ++i) {
            for (int j = i + 1; j < ControlCount; ++j) {
                if (_inNotes[i] == _inNotes[j] || _outNotes[i] == _outNotes[j]) {
                    return true;
                }
            }
        }
        return false;
    }

    // a control note inside the loop note range (in or out): that loop length can't be sent / received
    bool loopNoteOverlap() const {
        for (int i = 0; i < ControlCount; ++i) {
            if ((_inNotes[i] >= _inLoopBaseNote && _inNotes[i] < _inLoopBaseNote + LoopNoteCount) ||
                (_outNotes[i] >= _outLoopBaseNote && _outNotes[i] < _outLoopBaseNote + LoopNoteCount)) {
                return true;
            }
        }
        return false;
    }

    // octa freeze (doc/OCTA_FREEZE_SPEC.md): CC 48 (Octatrack crossfader) in forces freeze, out follows freeze

    static constexpr int OctaCC = 48;
    static constexpr int DefaultOctaChannel = 10; // 0-based, channel 11
    static constexpr int DefaultOctaThreshold = 64;
    static constexpr int DefaultOctaOutValue = 127;
    static constexpr int DefaultOctaOutRelease = 0;
    static constexpr int OctaReleaseOff = -1;

    static bool portsOverlap(Port a, Port b) { return a == Port::Both || b == Port::Both || a == b; }

    bool octaInEnabled() const { return _octaInEnabled; }
    void setOctaInEnabled(bool enabled) { _octaInEnabled = enabled; }
    void editOctaInEnabled(int value, bool shift) { setOctaInEnabled(value > 0); }
    void printOctaInEnabled(StringBuilder &str) const { str(_octaInEnabled ? "On" : "Off"); }

    Port octaInPort() const { return _octaInPort; }
    void setOctaInPort(Port port) { _octaInPort = ModelUtils::clampedEnum(port); }
    void editOctaInPort(int value, bool shift) { setOctaInPort(ModelUtils::adjustedEnum(octaInPort(), value)); }
    void printOctaInPort(StringBuilder &str) const { str(portName(octaInPort())); }

    int octaInChannel() const { return _octaInChannel; }
    void setOctaInChannel(int channel) { _octaInChannel = clamp(channel, 0, 15); }
    void editOctaInChannel(int value, bool shift) { setOctaInChannel(octaInChannel() + value); }
    void printOctaInChannel(StringBuilder &str) const { printChannel(str, octaInChannel()); }

    // CC value >= threshold: octa freeze active
    int octaThreshold() const { return _octaThreshold; }
    void setOctaThreshold(int threshold) { _octaThreshold = clamp(threshold, 1, 127); }
    void editOctaThreshold(int value, bool shift) { setOctaThreshold(octaThreshold() + value * (shift ? 10 : 1)); }
    void printOctaThreshold(StringBuilder &str) const { str("%d", octaThreshold()); }

    bool octaOutEnabled() const { return _octaOutEnabled; }
    void setOctaOutEnabled(bool enabled) { _octaOutEnabled = enabled; }
    void editOctaOutEnabled(int value, bool shift) { setOctaOutEnabled(value > 0); }
    void printOctaOutEnabled(StringBuilder &str) const { str(_octaOutEnabled ? "On" : "Off"); }

    Port octaOutPort() const { return _octaOutPort; }
    void setOctaOutPort(Port port) { _octaOutPort = ModelUtils::clampedEnum(port); }
    void editOctaOutPort(int value, bool shift) { setOctaOutPort(ModelUtils::adjustedEnum(octaOutPort(), value)); }
    void printOctaOutPort(StringBuilder &str) const { str(portName(octaOutPort())); }

    int octaOutChannel() const { return _octaOutChannel; }
    void setOctaOutChannel(int channel) { _octaOutChannel = clamp(channel, 0, 15); }
    void editOctaOutChannel(int value, bool shift) { setOctaOutChannel(octaOutChannel() + value); }
    void printOctaOutChannel(StringBuilder &str) const { printChannel(str, octaOutChannel()); }

    // CC value sent when freeze starts
    int octaOutValue() const { return _octaOutValue; }
    void setOctaOutValue(int value) { _octaOutValue = clamp(value, 1, 127); }
    void editOctaOutValue(int value, bool shift) { setOctaOutValue(octaOutValue() + value * (shift ? 10 : 1)); }
    void printOctaOutValue(StringBuilder &str) const { str("%d", octaOutValue()); }

    // CC value sent when freeze ends, OctaReleaseOff: nothing is sent
    int octaOutRelease() const { return _octaOutRelease; }
    void setOctaOutRelease(int value) { _octaOutRelease = clamp(value, int(OctaReleaseOff), 127); }
    void editOctaOutRelease(int value, bool shift) { setOctaOutRelease(octaOutRelease() + value * (shift ? 10 : 1)); }
    void printOctaOutRelease(StringBuilder &str) const {
        if (_octaOutRelease == OctaReleaseOff) {
            str("Off");
        } else {
            str("%d", int(_octaOutRelease));
        }
    }

    // in and out both on, same channel, overlapping ports: CC48 sent back could trigger freeze again
    bool octaLoopRisk() const {
        return _octaInEnabled && _octaOutEnabled && _octaInChannel == _octaOutChannel && portsOverlap(_octaInPort, _octaOutPort);
    }

    // control receiving the given note on the receive channel, or ControlCount
    Control inControl(int note) const {
        for (int i = 0; i < ControlCount; ++i) {
            if (_inNotes[i] == note) {
                return Control(i);
            }
        }
        return ControlCount;
    }

    void clear();

    void write(VersionedSerializedWriter &writer) const;
    void read(VersionedSerializedReader &reader);

private:
    void clearOcta();
    void clearPatternSync();

    uint8_t _outLoopBaseNote;
    uint8_t _inLoopBaseNote;
    bool _extMuxIn;
    BusScope _busScope;
    OutSource _outSource;

    bool _sendEnabled;
    Port _outPort;
    uint8_t _outChannel;
    uint8_t _outNotes[ControlCount];
    Port _inPort;
    uint8_t _inChannel;
    uint8_t _inNotes[ControlCount];
    Port _octaInPort;
    uint8_t _octaInChannel;
    uint8_t _octaThreshold;
    Port _octaOutPort;
    uint8_t _octaOutChannel;
    uint8_t _octaOutValue;
    int8_t _octaOutRelease;

    uint8_t _patternNote;
    uint8_t _patternIn : 2;
    uint8_t _patternInAsPage : 1;
    uint8_t _songPatternChange : 1;
    uint8_t _hermodOut : 2;
    uint8_t _hermodChannel : 4;
    uint8_t _frz2Send : 2;
    uint8_t _octaInEnabled : 1;
    uint8_t _octaOutEnabled : 1;
};

class MuxSection {
public:
    static constexpr int SequenceCount = CONFIG_PATTERN_COUNT + CONFIG_SNAPSHOT_COUNT;

    // the mux section follows the pattern of this track
    static constexpr int PatternTrackIndex = 0;

    const MuxClockSequence &clockSequence(int patternIndex) const { return _clockSequences[patternIndex]; }
          MuxClockSequence &clockSequence(int patternIndex)       { return _clockSequences[patternIndex]; }

    const MuxFreezeSequence &freezeSequence(int patternIndex) const { return _freezeSequences[patternIndex]; }
          MuxFreezeSequence &freezeSequence(int patternIndex)       { return _freezeSequences[patternIndex]; }

    // resetMeasure (per project): when it fires, mux following tracks and both mux sequences restart at their first step

    int resetMeasure() const { return _resetMeasure; }
    void setResetMeasure(int resetMeasure) {
        _resetMeasure = clamp(resetMeasure, 0, 128);
    }

    void editResetMeasure(int value, bool shift) {
        setResetMeasure(ModelUtils::adjustedByPowerOfTwo(resetMeasure(), value, shift));
    }

    void printResetMeasure(StringBuilder &str) const {
        if (resetMeasure() == 0) {
            str("off");
        } else {
            str("%d %s", resetMeasure(), resetMeasure() > 1 ? "bars" : "bar");
        }
    }

    // freeze clk out (per project, doc/VEL_MOD_SHAPES_DIV_SPEC.md, 7): what the unit's own freeze sources do to CLK OUT.
    // Stop: silent while frozen (freeze), Run: keeps pulsing (repeat). Beat repeat always keeps it running.

    bool freezeClockRun() const { return _freezeClockRun; }
    void setFreezeClockRun(bool run) { _freezeClockRun = run; }
    void editFreezeClockRun(int value, bool shift) { setFreezeClockRun(value > 0); }
    void printFreezeClockRun(StringBuilder &str) const { str(_freezeClockRun ? "Run" : "Stop"); }

    // reset on pattern change (per project, doc/PATTERN_SYNC_SPEC.md, 4): a pattern change restarts every track, both mux
    // sequences and the VEL / MOD curves, and sends the reset note and RST OUT

    bool resetOnPatternChange() const { return _resetOnPatternChange; }
    void setResetOnPatternChange(bool on) { _resetOnPatternChange = on; }
    void editResetOnPatternChange(int value, bool shift) { setResetOnPatternChange(value > 0); }
    void printResetOnPatternChange(StringBuilder &str) const { str(_resetOnPatternChange ? "On" : "Off"); }

    // freeze return (per project, doc/PATTERN_SYNC_SPEC.md, 5): where tracks continue after a freeze. Jump ahead: where they
    // would be without it, resume: where it started

    bool freezeJumpAhead() const { return _freezeJumpAhead; }
    void setFreezeJumpAhead(bool on) { _freezeJumpAhead = on; }
    void editFreezeJumpAhead(int value, bool shift) { setFreezeJumpAhead(value < 0); }
    void printFreezeJumpAhead(StringBuilder &str) const { str(_freezeJumpAhead ? "Jump Ahead" : "Resume"); }

    // MIDI sync settings (per project)

    const MuxMidiConfig &midi() const { return _midi; }
          MuxMidiConfig &midi()       { return _midi; }

    void clear();
    void clearPattern(int patternIndex);
    void copyPattern(int src, int dst);

    void write(VersionedSerializedWriter &writer) const;
    void read(VersionedSerializedReader &reader);

private:
    uint8_t _resetMeasure = 0;
    bool _freezeClockRun : 1;
    bool _resetOnPatternChange : 1;
    bool _freezeJumpAhead : 1;
    MuxMidiConfig _midi;
    std::array<MuxClockSequence, SequenceCount> _clockSequences;
    std::array<MuxFreezeSequence, SequenceCount> _freezeSequences;
};
