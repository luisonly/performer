#pragma once

#include "Config.h"

#include "ListModel.h"

#include "model/Project.h"

// Settings of the mux MIDI sync (doc/MUX_MIDI_SYNC_SPEC.md, 5): a send group, a receive group and a read-only
// conflict report as the last row.
class MuxMidiListModel : public ListModel {
public:
    enum Item {
        // send
        SendEnabled,
        OutPort,
        OutChannel,
        OutClockNote,
        OutResetNote,
        OutFreezeNote,
        // receive
        InPort,
        InChannel,
        InClockNote,
        InResetNote,
        InFreezeNote,
        // report
        Conflicts,
        Last
    };

    static bool isSendItem(int row) { return row <= OutFreezeNote; }
    static bool isReceiveItem(int row) { return row >= InPort && row <= InFreezeNote; }

    // Conflicts with other MIDI users:
    // - receive: MIDI-sourced routes and MIDI/CV tracks listening to a control note on the receive port and
    //   channel (in MuxSlave those notes are consumed by the mux section and never reach them)
    // - send (when enabled): MIDI outputs on the send port and channel (their notes mix with the control notes)
    struct ConflictReport {
        int count = 0;
        FixedStringBuilder<16> first;

        void add(const char *what, int index) {
            if (count++ == 0) {
                first("%s %d", what, index + 1);
            }
        }
    };

    static ConflictReport conflicts(const Project &project) {
        ConflictReport report;
        const auto &midi = project.muxSection().midi();

        auto portMatches = [] (MuxMidiConfig::Port port, Types::MidiPort midiPort) {
            return MuxMidiConfig::portMatches(port, midiPort == Types::MidiPort::UsbMidi);
        };
        auto listensToControlNote = [&] (int low, int high) {
            for (int i = 0; i < MuxMidiConfig::ControlCount; ++i) {
                int note = midi.inNote(MuxMidiConfig::Control(i));
                if (note >= low && note <= high) {
                    return true;
                }
            }
            return false;
        };
        auto sourceMatches = [&] (const MidiSourceConfig &source) {
            return portMatches(midi.inPort(), source.port()) && (source.isOmni() || source.channel() == midi.inChannel());
        };

        // receive: routes
        const auto &routing = project.routing();
        for (int i = 0; i < CONFIG_ROUTE_COUNT; ++i) {
            const auto &route = routing.route(i);
            if (!route.active() || route.source() != Routing::Source::Midi) {
                continue;
            }
            const auto &midiSource = route.midiSource();
            if (!sourceMatches(midiSource.source())) {
                continue;
            }
            switch (midiSource.event()) {
            case Routing::MidiSource::Event::NoteMomentary:
            case Routing::MidiSource::Event::NoteToggle:
            case Routing::MidiSource::Event::NoteVelocity:
                if (listensToControlNote(midiSource.note(), midiSource.note())) {
                    report.add("Route", i);
                }
                break;
            case Routing::MidiSource::Event::NoteRange:
                if (listensToControlNote(midiSource.note(), midiSource.note() + midiSource.noteRange() - 1)) {
                    report.add("Route", i);
                }
                break;
            default:
                break;
            }
        }

        // receive: MIDI/CV tracks
        for (int i = 0; i < CONFIG_TRACK_COUNT; ++i) {
            const auto &track = project.track(i);
            if (track.trackMode() != Track::TrackMode::MidiCv) {
                continue;
            }
            const auto &midiCvTrack = track.midiCvTrack();
            if (sourceMatches(midiCvTrack.source()) && listensToControlNote(midiCvTrack.lowNote(), midiCvTrack.highNote())) {
                report.add("Track", i);
            }
        }

        // send: MIDI outputs on the same port and channel
        if (midi.sendEnabled()) {
            const auto &midiOutput = project.midiOutput();
            for (int i = 0; i < CONFIG_MIDI_OUTPUT_COUNT; ++i) {
                const auto &output = midiOutput.output(i);
                if (output.event() == MidiOutput::Output::Event::None) {
                    continue;
                }
                const auto &target = output.target();
                if (portMatches(midi.outPort(), target.port()) && target.channel() == midi.outChannel()) {
                    report.add("MidiOut", i);
                }
            }
        }

        return report;
    }

    MuxMidiListModel(Project &project) :
        _project(project)
    {}

    virtual int rows() const override {
        return Last;
    }

    virtual int columns() const override {
        return 2;
    }

    virtual void cell(int row, int column, StringBuilder &str) const override {
        if (column == 0) {
            str(itemName(Item(row)));
        } else if (column == 1) {
            formatValue(Item(row), str);
        }
    }

    virtual void edit(int row, int column, int value, bool shift) override {
        if (column != 1) {
            return;
        }
        auto &midi = this->midi();
        switch (Item(row)) {
        case SendEnabled:   midi.editSendEnabled(value, shift); break;
        case OutPort:       midi.editOutPort(value, shift); break;
        case OutChannel:    midi.editOutChannel(value, shift); break;
        case OutClockNote:  midi.editOutNote(MuxMidiConfig::Clock, value, shift); break;
        case OutResetNote:  midi.editOutNote(MuxMidiConfig::Reset, value, shift); break;
        case OutFreezeNote: midi.editOutNote(MuxMidiConfig::Freeze, value, shift); break;
        case InPort:        midi.editInPort(value, shift); break;
        case InChannel:     midi.editInChannel(value, shift); break;
        case InClockNote:   midi.editInNote(MuxMidiConfig::Clock, value, shift); break;
        case InResetNote:   midi.editInNote(MuxMidiConfig::Reset, value, shift); break;
        case InFreezeNote:  midi.editInNote(MuxMidiConfig::Freeze, value, shift); break;
        case Conflicts:
        case Last:          break;
        }
    }

    virtual int indexedCount(int row) const override {
        switch (Item(row)) {
        case SendEnabled:   return 2;
        case OutPort:
        case InPort:        return int(MuxMidiConfig::Port::Last);
        case OutChannel:
        case InChannel:     return 16;
        default:            break;
        }
        return -1;
    }

    virtual int indexed(int row) const override {
        const auto &midi = this->midi();
        switch (Item(row)) {
        case SendEnabled:   return midi.sendEnabled() ? 1 : 0;
        case OutPort:       return int(midi.outPort());
        case InPort:        return int(midi.inPort());
        case OutChannel:    return midi.outChannel();
        case InChannel:     return midi.inChannel();
        default:            break;
        }
        return -1;
    }

    virtual void setIndexed(int row, int index) override {
        if (index < 0 || index >= indexedCount(row)) {
            return;
        }
        auto &midi = this->midi();
        switch (Item(row)) {
        case SendEnabled:   midi.setSendEnabled(index == 1); break;
        case OutPort:       midi.setOutPort(MuxMidiConfig::Port(index)); break;
        case InPort:        midi.setInPort(MuxMidiConfig::Port(index)); break;
        case OutChannel:    midi.setOutChannel(index); break;
        case InChannel:     midi.setInChannel(index); break;
        default:            break;
        }
    }

    virtual void setSelectedScale(int defaultScale, bool force = false) override {}

private:
    MuxMidiConfig &midi() const { return _project.muxSection().midi(); }

    static const char *itemName(Item item) {
        switch (item) {
        case SendEnabled:   return "Mux MIDI Out";
        case OutPort:       return "Out Port";
        case OutChannel:    return "Out Channel";
        case OutClockNote:  return "Out Clock";
        case OutResetNote:  return "Out Reset";
        case OutFreezeNote: return "Out Freeze";
        case InPort:        return "In Port";
        case InChannel:     return "In Channel";
        case InClockNote:   return "In Clock";
        case InResetNote:   return "In Reset";
        case InFreezeNote:  return "In Freeze";
        case Conflicts:     return "Conflicts";
        case Last:          break;
        }
        return nullptr;
    }

    void formatValue(Item item, StringBuilder &str) const {
        const auto &midi = this->midi();
        switch (item) {
        case SendEnabled:   midi.printSendEnabled(str); break;
        case OutPort:       midi.printOutPort(str); break;
        case OutChannel:    midi.printOutChannel(str); break;
        case OutClockNote:  midi.printOutNote(MuxMidiConfig::Clock, str); break;
        case OutResetNote:  midi.printOutNote(MuxMidiConfig::Reset, str); break;
        case OutFreezeNote: midi.printOutNote(MuxMidiConfig::Freeze, str); break;
        case InPort:        midi.printInPort(str); break;
        case InChannel:     midi.printInChannel(str); break;
        case InClockNote:   midi.printInNote(MuxMidiConfig::Clock, str); break;
        case InResetNote:   midi.printInNote(MuxMidiConfig::Reset, str); break;
        case InFreezeNote:  midi.printInNote(MuxMidiConfig::Freeze, str); break;
        case Conflicts: {
            auto report = conflicts(_project);
            if (report.count == 0) {
                str("none");
            } else if (report.count == 1) {
                str("%s", (const char *)report.first);
            } else {
                str("%s +%d", (const char *)report.first, report.count - 1);
            }
            break;
        }
        case Last:          break;
        }
    }

    Project &_project;
};
