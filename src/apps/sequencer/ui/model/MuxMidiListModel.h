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
        OutSource,
        OutPort,
        OutChannel,
        OutClockNote,
        OutResetNote,
        OutFreezeNote,
        OutRepeatNote,
        OutFrz2Note,
        Frz2Send,
        OutLoopNote,
        // receive
        InPort,
        InChannel,
        InClockNote,
        InResetNote,
        InFreezeNote,
        InRepeatNote,
        InFrz2Note,
        InLoopNote,
        ExtMuxIn,
        BusScope,
        // pattern change (doc/PATTERN_SYNC_SPEC.md)
        PatternIn,
        PatternInSync,
        PatternNote,
        SongPatternChange,
        HermodOut,
        HermodChannel,
        // octa freeze (doc/OCTA_FREEZE_SPEC.md), CC 48 shown in the header
        OctaInEnabled,
        OctaInPort,
        OctaInChannel,
        OctaThreshold,
        OctaOutEnabled,
        OctaOutPort,
        OctaOutChannel,
        OctaOutValue,
        OctaOutRelease,
        // report
        Conflicts,
        Last
    };

    static bool isSendItem(int row) { return row <= OutLoopNote; }
    static bool isReceiveItem(int row) { return row >= InPort && row <= BusScope; }
    static bool isPatternItem(int row) { return row >= PatternIn && row <= HermodChannel; }
    static bool isOctaItem(int row) { return row >= OctaInEnabled && row <= OctaOutRelease; }

    // Conflicts with other MIDI users:
    // - receive: MIDI-sourced routes and MIDI/CV tracks listening to a control note on the receive port and
    //   channel (in MuxSlave those notes are consumed by the mux section and never reach them)
    // - send (when enabled): MIDI outputs on the send port and channel (their notes mix with the control notes)
    // - octa in (when on): MIDI-sourced CC routes on CC 48, port and channel (octa freeze consumes those CCs)
    // - octa out (when on): MIDI outputs sending CC 48 on the octa out port and channel
    // - octa in and out on the same channel and port: a CC sent back could loop
    // - a control note inside the loop note range (base .. base + 7), or two of them the same
    // - ext mux in and mux midi out on the same channel and port: the unit would hear its own notes
    // - pattern notes: listened to by routes and MIDI/CV tracks like the control notes (Pattern In port), or overlapping
    //   the control or loop notes
    // - hermod+ pattern out on the channel of the unit's own program changes
    // - received notes passed on to the USB port and channel they come from
    struct ConflictReport {
        int count = 0;
        FixedStringBuilder<16> first;

        void add(const char *what, int index) {
            if (count++ == 0) {
                if (index < 0) {
                    first("%s", what);
                } else {
                    first("%s %d", what, index + 1);
                }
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
            // loop notes
            int base = midi.inLoopBaseNote();
            return base <= high && base + MuxMidiConfig::LoopNoteCount - 1 >= low;
        };
        auto channelMatches = [&] (const MidiSourceConfig &source) {
            return source.isOmni() || source.channel() == midi.inChannel();
        };
        // the port and channel match and a control, loop or pattern note is in the range
        auto listens = [&] (const MidiSourceConfig &source, int low, int high) {
            bool usb = source.port() == Types::MidiPort::UsbMidi;
            return channelMatches(source) && (
                (portMatches(midi.inPort(), source.port()) && listensToControlNote(low, high)) ||
                (midi.patternInMatches(usb) && midi.patternNote() <= high && midi.patternNote() + MuxMidiConfig::PatternNoteCount - 1 >= low));
        };

        // receive: routes
        const auto &routing = project.routing();
        for (int i = 0; i < CONFIG_ROUTE_COUNT; ++i) {
            const auto &route = routing.route(i);
            if (!route.active() || route.source() != Routing::Source::Midi) {
                continue;
            }
            const auto &midiSource = route.midiSource();
            switch (midiSource.event()) {
            case Routing::MidiSource::Event::NoteMomentary:
            case Routing::MidiSource::Event::NoteToggle:
            case Routing::MidiSource::Event::NoteVelocity:
                if (listens(midiSource.source(), midiSource.note(), midiSource.note())) {
                    report.add("Route", i);
                }
                break;
            case Routing::MidiSource::Event::NoteRange:
                if (listens(midiSource.source(), midiSource.note(), midiSource.note() + midiSource.noteRange() - 1)) {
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
            if (listens(midiCvTrack.source(), midiCvTrack.lowNote(), midiCvTrack.highNote())) {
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

        // octa in: CC routes on CC 48
        if (midi.octaInEnabled()) {
            for (int i = 0; i < CONFIG_ROUTE_COUNT; ++i) {
                const auto &route = routing.route(i);
                if (!route.active() || route.source() != Routing::Source::Midi) {
                    continue;
                }
                const auto &midiSource = route.midiSource();
                const auto &source = midiSource.source();
                bool isCC = midiSource.event() == Routing::MidiSource::Event::ControlAbsolute ||
                            midiSource.event() == Routing::MidiSource::Event::ControlRelative;
                if (isCC && midiSource.controlNumber() == MuxMidiConfig::OctaCC &&
                    portMatches(midi.octaInPort(), source.port()) && (source.isOmni() || source.channel() == midi.octaInChannel())) {
                    report.add("Route", i);
                }
            }
        }

        // octa out: MIDI outputs sending CC 48
        if (midi.octaOutEnabled()) {
            const auto &midiOutput = project.midiOutput();
            for (int i = 0; i < CONFIG_MIDI_OUTPUT_COUNT; ++i) {
                const auto &output = midiOutput.output(i);
                if (output.event() != MidiOutput::Output::Event::ControlChange || output.controlNumber() != MuxMidiConfig::OctaCC) {
                    continue;
                }
                const auto &target = output.target();
                if (portMatches(midi.octaOutPort(), target.port()) && target.channel() == midi.octaOutChannel()) {
                    report.add("MidiOut", i);
                }
            }
        }

        if (midi.octaLoopRisk()) {
            report.add("OctaLoop", -1);
        }

        if (midi.loopNoteOverlap()) {
            report.add("LoopNote", -1);
        }

        if (midi.controlNoteOverlap()) {
            report.add("SameNote", -1);
        }

        if (midi.patternNoteOverlap()) {
            report.add("PatNote", -1);
        }

        // hermod+: the unit's own program changes go out on channel 1 of both ports
        if (midi.hermodOut() != MuxMidiConfig::PatternPort::Off && midi.hermodChannel() == 0 &&
            project.midiIntegrationProgramChangesEnabled()) {
            report.add("HermodCh", -1);
        }

        if (midi.extEchoRisk(project.clockSetup().mode() == ClockSetup::Mode::MuxSlave)) {
            report.add("ExtEcho", -1);
        }

        if (midi.mirrorEchoRisk(project.clockSetup().mode() == ClockSetup::Mode::MuxSlave)) {
            report.add("Mirror", -1);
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
        case OutSource:     midi.editOutSource(value, shift); break;
        case OutPort:       midi.editOutPort(value, shift); break;
        case OutChannel:    midi.editOutChannel(value, shift); break;
        case OutClockNote:  midi.editOutNote(MuxMidiConfig::Clock, value, shift); break;
        case OutResetNote:  midi.editOutNote(MuxMidiConfig::Reset, value, shift); break;
        case OutFreezeNote: midi.editOutNote(MuxMidiConfig::Freeze, value, shift); break;
        case OutRepeatNote: midi.editOutNote(MuxMidiConfig::Repeat, value, shift); break;
        case OutFrz2Note:   midi.editOutNote(MuxMidiConfig::Freeze2, value, shift); break;
        case Frz2Send:      midi.editFrz2Send(value, shift); break;
        case OutLoopNote:   midi.editOutLoopBaseNote(value, shift); break;
        case InPort:        midi.editInPort(value, shift); break;
        case InChannel:     midi.editInChannel(value, shift); break;
        case InClockNote:   midi.editInNote(MuxMidiConfig::Clock, value, shift); break;
        case InResetNote:   midi.editInNote(MuxMidiConfig::Reset, value, shift); break;
        case InFreezeNote:  midi.editInNote(MuxMidiConfig::Freeze, value, shift); break;
        case InRepeatNote:  midi.editInNote(MuxMidiConfig::Repeat, value, shift); break;
        case InFrz2Note:    midi.editInNote(MuxMidiConfig::Freeze2, value, shift); break;
        case InLoopNote:    midi.editInLoopBaseNote(value, shift); break;
        case ExtMuxIn:      midi.editExtMuxIn(value, shift); break;
        case BusScope:      midi.editBusScope(value, shift); break;
        case PatternIn:     midi.editPatternIn(value, shift); break;
        case PatternInSync: midi.editPatternInAsPage(value, shift); break;
        case PatternNote:   midi.editPatternNote(value, shift); break;
        case SongPatternChange: midi.editSongPatternChange(value, shift); break;
        case HermodOut:     midi.editHermodOut(value, shift); break;
        case HermodChannel: midi.editHermodChannel(value, shift); break;
        case OctaInEnabled: midi.editOctaInEnabled(value, shift); break;
        case OctaInPort:    midi.editOctaInPort(value, shift); break;
        case OctaInChannel: midi.editOctaInChannel(value, shift); break;
        case OctaThreshold: midi.editOctaThreshold(value, shift); break;
        case OctaOutEnabled:midi.editOctaOutEnabled(value, shift); break;
        case OctaOutPort:   midi.editOctaOutPort(value, shift); break;
        case OctaOutChannel:midi.editOctaOutChannel(value, shift); break;
        case OctaOutValue:  midi.editOctaOutValue(value, shift); break;
        case OctaOutRelease:midi.editOctaOutRelease(value, shift); break;
        case Conflicts:
        case Last:          break;
        }
    }

    virtual int indexedCount(int row) const override {
        switch (Item(row)) {
        case SendEnabled:
        case ExtMuxIn:
        case PatternInSync:
        case SongPatternChange:
        case OctaInEnabled:
        case OctaOutEnabled:return 2;
        case OutSource:     return int(MuxMidiConfig::OutSource::Last);
        case BusScope:      return int(MuxMidiConfig::BusScope::Last);
        case Frz2Send:      return int(MuxMidiConfig::Frz2Send::Last);
        case PatternIn:
        case HermodOut:     return int(MuxMidiConfig::PatternPort::Last);
        case OutPort:
        case InPort:
        case OctaInPort:
        case OctaOutPort:   return int(MuxMidiConfig::Port::Last);
        case OutChannel:
        case InChannel:
        case OctaInChannel:
        case HermodChannel:
        case OctaOutChannel:return 16;
        default:            break;
        }
        return -1;
    }

    virtual int indexed(int row) const override {
        const auto &midi = this->midi();
        switch (Item(row)) {
        case SendEnabled:   return midi.sendEnabled() ? 1 : 0;
        case ExtMuxIn:      return midi.extMuxIn() ? 1 : 0;
        case BusScope:      return int(midi.busScope());
        case Frz2Send:      return int(midi.frz2Send());
        case PatternIn:     return int(midi.patternIn());
        case PatternInSync: return midi.patternInAsPage() ? 1 : 0;
        case SongPatternChange: return midi.songPatternChange() ? 1 : 0;
        case HermodOut:     return int(midi.hermodOut());
        case HermodChannel: return midi.hermodChannel();
        case OutSource:     return int(midi.outSource());
        case OutPort:       return int(midi.outPort());
        case InPort:        return int(midi.inPort());
        case OutChannel:    return midi.outChannel();
        case InChannel:     return midi.inChannel();
        case OctaInEnabled: return midi.octaInEnabled() ? 1 : 0;
        case OctaOutEnabled:return midi.octaOutEnabled() ? 1 : 0;
        case OctaInPort:    return int(midi.octaInPort());
        case OctaOutPort:   return int(midi.octaOutPort());
        case OctaInChannel: return midi.octaInChannel();
        case OctaOutChannel:return midi.octaOutChannel();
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
        case ExtMuxIn:      midi.setExtMuxIn(index == 1); break;
        case BusScope:      midi.setBusScope(MuxMidiConfig::BusScope(index)); break;
        case Frz2Send:      midi.setFrz2Send(MuxMidiConfig::Frz2Send(index)); break;
        case PatternIn:     midi.setPatternIn(MuxMidiConfig::PatternPort(index)); break;
        case PatternInSync: midi.setPatternInAsPage(index == 1); break;
        case SongPatternChange: midi.setSongPatternChange(index == 1); break;
        case HermodOut:     midi.setHermodOut(MuxMidiConfig::PatternPort(index)); break;
        case HermodChannel: midi.setHermodChannel(index); break;
        case OutSource:     midi.setOutSource(MuxMidiConfig::OutSource(index)); break;
        case OutPort:       midi.setOutPort(MuxMidiConfig::Port(index)); break;
        case InPort:        midi.setInPort(MuxMidiConfig::Port(index)); break;
        case OutChannel:    midi.setOutChannel(index); break;
        case InChannel:     midi.setInChannel(index); break;
        case OctaInEnabled: midi.setOctaInEnabled(index == 1); break;
        case OctaOutEnabled:midi.setOctaOutEnabled(index == 1); break;
        case OctaInPort:    midi.setOctaInPort(MuxMidiConfig::Port(index)); break;
        case OctaOutPort:   midi.setOctaOutPort(MuxMidiConfig::Port(index)); break;
        case OctaInChannel: midi.setOctaInChannel(index); break;
        case OctaOutChannel:midi.setOctaOutChannel(index); break;
        default:            break;
        }
    }

    virtual void setSelectedScale(int defaultScale, bool force = false) override {}

private:
    MuxMidiConfig &midi() const { return _project.muxSection().midi(); }

    static const char *itemName(Item item) {
        switch (item) {
        case SendEnabled:   return "Mux MIDI Out";
        case OutSource:     return "Mux Out Source";
        case OutPort:       return "Out Port";
        case OutChannel:    return "Out Channel";
        case OutClockNote:  return "Out Clock";
        case OutResetNote:  return "Out Reset";
        case OutFreezeNote: return "Out Freeze";
        case OutRepeatNote: return "Out Repeat";
        case OutFrz2Note:   return "Out Frz2";
        case Frz2Send:      return "Frz2 Send";
        case OutLoopNote:   return "Out Loop Base";
        case InPort:        return "In Port";
        case InChannel:     return "In Channel";
        case InClockNote:   return "In Clock";
        case InResetNote:   return "In Reset";
        case InFreezeNote:  return "In Freeze";
        case InRepeatNote:  return "In Repeat";
        case InFrz2Note:    return "In Frz2";
        case InLoopNote:    return "In Loop Base";
        case ExtMuxIn:      return "Ext Mux In";
        case BusScope:      return "Bus Frz/Reset";
        case PatternIn:     return "Pattern In";
        case PatternInSync: return "Pattern In Sync";
        case PatternNote:   return "Pattern Note";
        case SongPatternChange: return "Song Pat Change";
        case HermodOut:     return "Hermod+ Pat Out";
        case HermodChannel: return "Hermod+ Channel";
        case OctaInEnabled: return "Octa In";
        case OctaInPort:    return "Octa In Port";
        case OctaInChannel: return "Octa In Ch";
        case OctaThreshold: return "Octa Threshold";
        case OctaOutEnabled:return "Octa Out";
        case OctaOutPort:   return "Octa Out Port";
        case OctaOutChannel:return "Octa Out Ch";
        case OctaOutValue:  return "Octa Out Value";
        case OctaOutRelease:return "Octa Release";
        case Conflicts:     return "Conflicts";
        case Last:          break;
        }
        return nullptr;
    }

    void formatValue(Item item, StringBuilder &str) const {
        const auto &midi = this->midi();
        switch (item) {
        case SendEnabled:   midi.printSendEnabled(str); break;
        case OutSource:     midi.printOutSource(str); break;
        case OutPort:       midi.printOutPort(str); break;
        case OutChannel:    midi.printOutChannel(str); break;
        case OutClockNote:  midi.printOutNote(MuxMidiConfig::Clock, str); break;
        case OutResetNote:  midi.printOutNote(MuxMidiConfig::Reset, str); break;
        case OutFreezeNote: midi.printOutNote(MuxMidiConfig::Freeze, str); break;
        case OutRepeatNote: midi.printOutNote(MuxMidiConfig::Repeat, str); break;
        case OutFrz2Note:   midi.printOutNote(MuxMidiConfig::Freeze2, str); break;
        case Frz2Send:      midi.printFrz2Send(str); break;
        case OutLoopNote:   midi.printOutLoopBaseNote(str); break;
        case InPort:        midi.printInPort(str); break;
        case InChannel:     midi.printInChannel(str); break;
        case InClockNote:   midi.printInNote(MuxMidiConfig::Clock, str); break;
        case InResetNote:   midi.printInNote(MuxMidiConfig::Reset, str); break;
        case InFreezeNote:  midi.printInNote(MuxMidiConfig::Freeze, str); break;
        case InRepeatNote:  midi.printInNote(MuxMidiConfig::Repeat, str); break;
        case InFrz2Note:    midi.printInNote(MuxMidiConfig::Freeze2, str); break;
        case InLoopNote:    midi.printInLoopBaseNote(str); break;
        case ExtMuxIn:      midi.printExtMuxIn(str); break;
        case BusScope:      midi.printBusScope(str); break;
        case PatternIn:     midi.printPatternIn(str); break;
        case PatternInSync: midi.printPatternInAsPage(str); break;
        case PatternNote:   midi.printPatternNote(str); break;
        case SongPatternChange: midi.printSongPatternChange(str); break;
        case HermodOut:     midi.printHermodOut(str); break;
        case HermodChannel: midi.printHermodChannel(str); break;
        case OctaInEnabled: midi.printOctaInEnabled(str); break;
        case OctaInPort:    midi.printOctaInPort(str); break;
        case OctaInChannel: midi.printOctaInChannel(str); break;
        case OctaThreshold: midi.printOctaThreshold(str); break;
        case OctaOutEnabled:midi.printOctaOutEnabled(str); break;
        case OctaOutPort:   midi.printOctaOutPort(str); break;
        case OctaOutChannel:midi.printOctaOutChannel(str); break;
        case OctaOutValue:  midi.printOctaOutValue(str); break;
        case OctaOutRelease:midi.printOctaOutRelease(str); break;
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
