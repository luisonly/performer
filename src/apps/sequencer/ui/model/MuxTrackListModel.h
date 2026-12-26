#pragma once

#include "Config.h"

#include "RoutableListModel.h"

#include "model/Track.h"
#include "model/VelModSection.h"
#include "model/MuxSection.h"
#include "model/ClockSetup.h"

// Wraps a track mode specific list model and appends the mux section rows
// (Clock Source, Mux Div), which belong to Track and are shared by all step based track modes.
// Note tracks 1-4 also get Midi CC (the CC number of their MOD curve, stored in the VelModSection) below Mux Div.
// The last rows switch the freeze sources of the track on and off (doc/FRZ2_NORST_SPEC.md, 2) and set its freeze return.
// The rows are appended so the row indices of the wrapped model stay unchanged.
class MuxTrackListModel : public RoutableListModel {
public:
    enum MuxItem {
        ClockSource,
        MuxDiv,
        MidiCc,
        // freezes the track lets through, same order as Track::FreezeSource
        IntFreeze,
        ManualFreeze,
        ExtFreeze,
        ExtFreeze2,
        FreezeReturn,
        MuxLast
    };

    // muxMidi / clockSetup (optional): a Mux Ext track shows "(off)" while Ext Mux In is off outside MuxSlave
    void set(RoutableListModel &base, Track &track, VelModSection &velMod,
             const MuxMidiConfig *muxMidi = nullptr, const ClockSetup *clockSetup = nullptr) {
        _base = &base;
        _track = &track;
        _velMod = &velMod;
        _muxMidi = muxMidi;
        _clockSetup = clockSetup;
    }

    virtual int rows() const override {
        return _base->rows() + muxRows();
    }

    virtual int columns() const override {
        return 2;
    }

    virtual void cell(int row, int column, StringBuilder &str) const override {
        if (row < _base->rows()) {
            _base->cell(row, column, str);
            return;
        }
        auto item = muxItem(row);
        if (column == 0) {
            str(itemName(item));
        } else if (column == 1) {
            switch (item) {
            case ClockSource:
                _track->printClockSource(str);
                if (_track->clockSource() == Track::ClockSource::MuxExt && _muxMidi && _clockSetup &&
                    !_muxMidi->extMuxIn() && _clockSetup->mode() != ClockSetup::Mode::MuxSlave) {
                    // Mux Ext tracks don't step without Ext Mux In
                    str(" (off)");
                }
                break;
            case MuxDiv:
                _track->printMuxDiv(str);
                break;
            case MidiCc:
                str("%d", _velMod->midiCc(_track->trackIndex()));
                break;
            case IntFreeze:
            case ManualFreeze:
            case ExtFreeze:
            case ExtFreeze2:
                str(_track->freezeSource(freezeSource(item)) ? "On" : "Off");
                break;
            case FreezeReturn:
                str(Track::freezeReturnName(_track->freezeJumpAhead()));
                break;
            case MuxLast:
                break;
            }
        }
    }

    virtual void edit(int row, int column, int value, bool shift) override {
        if (row < _base->rows()) {
            _base->edit(row, column, value, shift);
            return;
        }
        if (column != 1) {
            return;
        }
        switch (muxItem(row)) {
        case ClockSource:
            _track->editClockSource(value, shift);
            break;
        case MuxDiv:
            _track->editMuxDiv(value, shift);
            break;
        case MidiCc:
            _velMod->editMidiCc(_track->trackIndex(), value, shift);
            break;
        case IntFreeze:
        case ManualFreeze:
        case ExtFreeze:
        case ExtFreeze2:
            _track->setFreezeSource(freezeSource(muxItem(row)), value > 0);
            break;
        case FreezeReturn:
            _track->setFreezeJumpAhead(value < 0);
            break;
        case MuxLast:
            break;
        }
    }

    virtual int indexedCount(int row) const override {
        if (row < _base->rows()) {
            return _base->indexedCount(row);
        }
        switch (muxItem(row)) {
        case ClockSource:
            return int(Track::ClockSource::Last);
        case MuxDiv:
            return Track::MuxDivMax;
        case MidiCc:
            return 128;
        case IntFreeze:
        case ManualFreeze:
        case ExtFreeze:
        case ExtFreeze2:
        case FreezeReturn:
            return 2;
        case MuxLast:
            break;
        }
        return -1;
    }

    virtual int indexed(int row) const override {
        if (row < _base->rows()) {
            return _base->indexed(row);
        }
        switch (muxItem(row)) {
        case ClockSource:
            return int(_track->clockSource());
        case MuxDiv:
            return _track->muxDiv() - 1;
        case MidiCc:
            return _velMod->midiCc(_track->trackIndex());
        case IntFreeze:
        case ManualFreeze:
        case ExtFreeze:
        case ExtFreeze2:
            return _track->freezeSource(freezeSource(muxItem(row))) ? 1 : 0;
        case FreezeReturn:
            return _track->freezeJumpAhead() ? 0 : 1;
        case MuxLast:
            break;
        }
        return -1;
    }

    virtual void setIndexed(int row, int index) override {
        if (row < _base->rows()) {
            _base->setIndexed(row, index);
            return;
        }
        if (index < 0 || index >= indexedCount(row)) {
            return;
        }
        switch (muxItem(row)) {
        case ClockSource:
            _track->setClockSource(Track::ClockSource(index));
            break;
        case MuxDiv:
            _track->setMuxDiv(index + 1);
            break;
        case MidiCc:
            _velMod->setMidiCc(_track->trackIndex(), index);
            break;
        case IntFreeze:
        case ManualFreeze:
        case ExtFreeze:
        case ExtFreeze2:
            _track->setFreezeSource(freezeSource(muxItem(row)), index == 1);
            break;
        case FreezeReturn:
            _track->setFreezeJumpAhead(index == 0);
            break;
        case MuxLast:
            break;
        }
    }

    virtual Routing::Target routingTarget(int row) const override {
        if (row < _base->rows()) {
            return _base->routingTarget(row);
        }
        return Routing::Target::None;
    }

    virtual void setSelectedScale(int defaultScale, bool force = false) override {
        _base->setSelectedScale(defaultScale, force);
    }

private:
    static const char *itemName(MuxItem item) {
        switch (item) {
        case ClockSource:   return "Clock Source";
        case MuxDiv:        return "Mux Div";
        case MidiCc:        return "Midi CC";
        case IntFreeze:
        case ManualFreeze:
        case ExtFreeze:
        case ExtFreeze2:
            return Track::freezeSourceName(freezeSource(item));
        case FreezeReturn:  return "Frz Return";
        case MuxLast:       break;
        }
        return nullptr;
    }

    // MIDI/CV tracks are not step based and do not follow the mux section
    int muxRows() const {
        if (_track->trackMode() == Track::TrackMode::MidiCv) {
            return 0;
        }
        return hasMidiCc() ? int(MuxLast) : int(MuxLast) - 1;
    }

    bool hasMidiCc() const {
        return _track->trackMode() == Track::TrackMode::Note && VelModSection::hasTrack(_track->trackIndex());
    }

    MuxItem muxItem(int row) const {
        int index = row - _base->rows();
        return MuxItem(index >= MidiCc && !hasMidiCc() ? index + 1 : index);
    }

    static Track::FreezeSource freezeSource(MuxItem item) {
        return Track::FreezeSource(int(item) - int(IntFreeze));
    }

    RoutableListModel *_base = nullptr;
    Track *_track = nullptr;
    VelModSection *_velMod = nullptr;
    const MuxMidiConfig *_muxMidi = nullptr;
    const ClockSetup *_clockSetup = nullptr;
};
