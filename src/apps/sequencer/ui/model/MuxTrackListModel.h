#pragma once

#include "Config.h"

#include "RoutableListModel.h"

#include "model/Track.h"

// Wraps a track mode specific list model and appends the mux section rows
// (Clock Source, Mux Div), which belong to Track and are shared by all step based track modes.
// The rows are appended so the row indices of the wrapped model stay unchanged.
class MuxTrackListModel : public RoutableListModel {
public:
    enum MuxItem {
        ClockSource,
        MuxDiv,
        MuxLast
    };

    void set(RoutableListModel &base, Track &track) {
        _base = &base;
        _track = &track;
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
        auto item = MuxItem(row - _base->rows());
        if (column == 0) {
            str(itemName(item));
        } else if (column == 1) {
            switch (item) {
            case ClockSource:
                _track->printClockSource(str);
                break;
            case MuxDiv:
                _track->printMuxDiv(str);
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
        switch (MuxItem(row - _base->rows())) {
        case ClockSource:
            _track->editClockSource(value, shift);
            break;
        case MuxDiv:
            _track->editMuxDiv(value, shift);
            break;
        case MuxLast:
            break;
        }
    }

    virtual int indexedCount(int row) const override {
        if (row < _base->rows()) {
            return _base->indexedCount(row);
        }
        switch (MuxItem(row - _base->rows())) {
        case ClockSource:
            return int(Track::ClockSource::Last);
        case MuxDiv:
            return Track::MuxDivMax;
        case MuxLast:
            break;
        }
        return -1;
    }

    virtual int indexed(int row) const override {
        if (row < _base->rows()) {
            return _base->indexed(row);
        }
        switch (MuxItem(row - _base->rows())) {
        case ClockSource:
            return int(_track->clockSource());
        case MuxDiv:
            return _track->muxDiv() - 1;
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
        switch (MuxItem(row - _base->rows())) {
        case ClockSource:
            _track->setClockSource(Track::ClockSource(index));
            break;
        case MuxDiv:
            _track->setMuxDiv(index + 1);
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
        case MuxLast:       break;
        }
        return nullptr;
    }

    // MIDI/CV tracks are not step based and do not follow the mux section
    int muxRows() const {
        return _track->trackMode() == Track::TrackMode::MidiCv ? 0 : int(MuxLast);
    }

    RoutableListModel *_base = nullptr;
    Track *_track = nullptr;
};
