#pragma once

#include "Config.h"

#include "Types.h"
#include "MidiConfig.h"
#include "Serialize.h"
#include "ModelUtils.h"

#include "core/math/Math.h"
#include "core/utils/StringBuilder.h"

#include <array>

#include <cstdint>
#include <cstring>

class Project;
class NoteSequence;
class CurveSequence;

class MidiOutput {
public:
    //----------------------------------------
    // Types
    //----------------------------------------

    class Output {
    public:
        enum class Event : uint8_t {
            None,
            Note,
            ControlChange,
            Last,
        };

        static const char *eventName(Event event) {
            switch (event) {
            case Event::None:           return "None";
            case Event::Note:           return "Note";
            case Event::ControlChange:  return "CC";
            case Event::Last:           break;
            }
            return nullptr;
        }

        enum class GateSource : uint8_t {
            FirstTrack,
            LastTrack = FirstTrack + 7,
            Last,
        };

        enum class NoteSource : uint8_t {
            FirstTrack,
            LastTrack = FirstTrack + 7,
            FirstNote,
            LastNote = FirstNote + 127,
            Last,
        };

        // VEL Track 1-4 / MOD Track 1-4: the VEL / MOD curves of note tracks 1-4 (VelModSection), appended so
        // saved values keep their meaning
        enum class VelocitySource : uint8_t {
            FirstTrack,
            LastTrack = FirstTrack + 7,
            FirstVelocity,
            LastVelocity = FirstVelocity + 127,
            FirstVelTrack,
            LastVelTrack = FirstVelTrack + 3,
            Last,
        };

        enum class ControlSource : uint8_t {
            FirstTrack,
            LastTrack = FirstTrack + 7,
            FirstModTrack,
            LastModTrack = FirstModTrack + 3,
            Last,
        };

        // target

        const MidiTargetConfig &target() const { return _target; };
              MidiTargetConfig &target()       { return _target; };

        // event

        Event event() const { return _event; }
        void setEvent(Event event, bool force = false) {
            if (force || event != _event) {
                _event = ModelUtils::clampedEnum(event);
                std::memset(&_data, 0, sizeof(_data));
                switch (event) {
                case Event::None:
                    break;
                case Event::Note:
                    _data.note.velocitySource = VelocitySource(int(VelocitySource::FirstVelocity) + 100);
                    break;
                case Event::ControlChange:
                    break;
                case Event::Last:
                    break;
                }
            }
        }

        void editEvent(int value, bool shift) {
            setEvent(ModelUtils::adjustedEnum(event(), value));
        }

        void printEvent(StringBuilder &str) const {
            str(eventName(event()));
        }

        // gateSource

        GateSource gateSource() const { return _data.note.gateSource; }
        void setGateSource(GateSource gateSource) {
            _data.note.gateSource = ModelUtils::clampedEnum(gateSource);
        }

        void editGateSource(int value, bool shift) {
            setGateSource(ModelUtils::adjustedEnum(gateSource(), value));
        }

        void printGateSource(StringBuilder &str) const {
            printTrackSource(str, gateSource());
        }

        // noteSource

        NoteSource noteSource() const { return _data.note.noteSource; }
        void setNoteSource(NoteSource noteSource) {
            _data.note.noteSource = ModelUtils::clampedEnum(noteSource);
        }

        void editNoteSource(int value, bool shift) {
            setNoteSource(ModelUtils::adjustedEnum(noteSource(), value));
        }

        void printNoteSource(StringBuilder &str) const {
            if (!printTrackSource(str, noteSource())) {
                Types::printMidiNote(str, int(noteSource()) - int(NoteSource::FirstNote));
            }
        }

        // velocitySource

        VelocitySource velocitySource() const { return _data.note.velocitySource; }
        void setVelocitySource(VelocitySource velocitySource) {
            _data.note.velocitySource = ModelUtils::clampedEnum(velocitySource);
        }

        // edit order: Track 1-8, VEL Track 1-4, then the fixed velocities 0-127 (shift: steps of 10)
        static int velocitySourceEditIndex(VelocitySource source) {
            int v = int(source);
            if (v <= int(VelocitySource::LastTrack)) return v;
            if (v >= int(VelocitySource::FirstVelTrack)) return 8 + v - int(VelocitySource::FirstVelTrack);
            return 12 + v - int(VelocitySource::FirstVelocity);
        }
        static VelocitySource velocitySourceAtEditIndex(int index) {
            index = clamp(index, 0, int(VelocitySource::Last) - 1);
            if (index < 8) return VelocitySource(index);
            if (index < 12) return VelocitySource(int(VelocitySource::FirstVelTrack) + index - 8);
            return VelocitySource(int(VelocitySource::FirstVelocity) + index - 12);
        }
        void editVelocitySource(int value, bool shift) {
            int index = velocitySourceEditIndex(velocitySource());
            setVelocitySource(velocitySourceAtEditIndex(index + value * (shift && index >= 12 ? 10 : 1)));
        }

        void printVelocitySource(StringBuilder &str) const {
            if (velTrack() >= 0) {
                str("VEL Track %d", velTrack() + 1);
            } else if (!printTrackSource(str, velocitySource())) {
                str("%d", int(velocitySource()) - int(VelocitySource::FirstVelocity));
            }
        }

        // note track (0-3) whose VEL curve sets the velocity, -1 if the source is something else
        int velTrack() const {
            int v = int(velocitySource());
            return isNoteEvent() && v >= int(VelocitySource::FirstVelTrack) && v <= int(VelocitySource::LastVelTrack) ?
                v - int(VelocitySource::FirstVelTrack) : -1;
        }

        // controlNumber

        int controlNumber() const { return _data.controlChange.controlNumber; }
        void setControlNumber(int controlNumber) {
            _data.controlChange.controlNumber = clamp(controlNumber, 0, 127);
        }

        void editControlNumber(int value, bool shift) {
            setControlNumber(controlNumber() + value);
        }

        void printControlNumber(StringBuilder &str) const {
            str("%d", controlNumber());
        }

        // controlSource

        ControlSource controlSource() const { return _data.controlChange.controlSource; }
        void setControlSource(ControlSource controlSource) {
            _data.controlChange.controlSource = ModelUtils::clampedEnum(controlSource);
        }

        void editControlSource(int value, bool shift) {
            setControlSource(ModelUtils::adjustedEnum(controlSource(), value));
        }

        void printControlSource(StringBuilder &str) const {
            if (modTrack() >= 0) {
                str("MOD(P) Track %d", modTrack() + 1);
            } else if (!printTrackSource(str, controlSource())) {
            }
        }

        // note track (0-3) whose MOD curve this output sends (CC number: that track's Midi CC), -1 otherwise
        int modTrack() const {
            int v = int(controlSource());
            return isControlChangeEvent() && v >= int(ControlSource::FirstModTrack) && v <= int(ControlSource::LastModTrack) ?
                v - int(ControlSource::FirstModTrack) : -1;
        }

        bool isNoteEvent() const {
            return event() == MidiOutput::Output::Event::Note;
        }

        bool isControlChangeEvent() const {
            return event() == MidiOutput::Output::Event::ControlChange;
        }

        bool takesGateFromTrack(int trackIndex) const {
            return isNoteEvent() && int(gateSource()) == trackIndex;
        }

        bool takesNoteFromTrack(int trackIndex) const {
            return isNoteEvent() && int(noteSource()) == trackIndex;
        }

        bool takesVelocityFromTrack(int trackIndex) const {
            return isNoteEvent() && int(velocitySource()) == trackIndex;
        }

        bool takesControlFromTrack(int trackIndex) const {
            return isControlChangeEvent() && int(controlSource()) == trackIndex;
        }


        void clear();

        void write(VersionedSerializedWriter &writer) const;
        void read(VersionedSerializedReader &reader);

        bool operator==(const Output &other) const;
        bool operator!=(const Output &other) const {
            return !(*this == other);
        }

    private:
        template<typename Enum>
        static bool printTrackSource(StringBuilder &str, Enum value) {
            if (int(value) >= int(Enum::FirstTrack) && int(value) <= int(Enum::LastTrack)) {
                str("Track %d", int(value) - int(Enum::FirstTrack) + 1);
                return true;
            }
            return false;
        }

        MidiTargetConfig _target;
        Event _event;
        union {
            struct Note {
                GateSource gateSource;
                NoteSource noteSource;
                VelocitySource velocitySource;
                bool operator==(const Note &other) const {
                    return gateSource == other.gateSource && noteSource == other.noteSource && velocitySource == other.velocitySource;
                }
            } note;
            struct ControlChange {
                uint8_t controlNumber;
                ControlSource controlSource;
                bool operator==(const ControlChange &other) const {
                    return controlNumber == other.controlNumber && controlSource == other.controlSource;
                }
            } controlChange;
        } _data;
    };

    typedef std::array<Output, CONFIG_MIDI_OUTPUT_COUNT> OutputArray;

    //----------------------------------------
    // Properties
    //----------------------------------------

    // outputs

    const OutputArray &outputs() const { return _outputs; }
          OutputArray &outputs()       { return _outputs; }

    const Output &output(int index) const { return _outputs[index]; }
          Output &output(int index)       { return _outputs[index]; }

    //----------------------------------------
    // Methods
    //----------------------------------------

    MidiOutput();

    void clear();

    void write(VersionedSerializedWriter &writer) const;
    void read(VersionedSerializedReader &reader);

    bool isDirty() const { return _dirty; }
    void clearDirty() { _dirty = false; }

private:
    OutputArray _outputs;
    bool _dirty;
};
