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

    void clear();
    void clearSteps();

    void write(VersionedSerializedWriter &writer) const;
    void read(VersionedSerializedReader &reader);

private:
    uint64_t _steps;
    std::array<uint8_t, CONFIG_STEP_COUNT / 2> _probabilities;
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
        ControlCount
    };

    static const char *controlName(Control control) {
        switch (control) {
        case Clock:         return "Clock";
        case Reset:         return "Reset";
        case Freeze:        return "Freeze";
        case ControlCount:  break;
        }
        return nullptr;
    }

    // defaults (doc/GATE_FREEZE_SPEC.md, 4): mux midi out on, channel 15, C#0 / D0 / D#0
    // (MIDI notes 13 / 14 / 15 with the firmware's octave convention, C4 = 60)
    static constexpr bool DefaultSendEnabled = true;
    static constexpr int DefaultChannel = 14; // 0-based
    static constexpr int DefaultNotes[ControlCount] = { 13, 14, 15 };

    static void printChannel(StringBuilder &str, int channel) { str("%d", channel + 1); }
    static void printNote(StringBuilder &str, int note) {
        Types::printMidiNote(str, note);
        str(" (%d)", note);
    }

    // send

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
    bool _sendEnabled;
    Port _outPort;
    uint8_t _outChannel;
    uint8_t _outNotes[ControlCount];
    Port _inPort;
    uint8_t _inChannel;
    uint8_t _inNotes[ControlCount];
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
    MuxMidiConfig _midi;
    std::array<MuxClockSequence, SequenceCount> _clockSequences;
    std::array<MuxFreezeSequence, SequenceCount> _freezeSequences;
};
