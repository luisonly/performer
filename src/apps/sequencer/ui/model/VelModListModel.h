#pragma once

#include "Config.h"

#include "ListModel.h"

#include "model/ModelUtils.h"
#include "model/VelModSection.h"

// Settings of a VEL / MOD curve (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 3), used for quick edit on the VEL / MOD pages.
class VelModListModel : public ListModel {
public:
    enum Item {
        Length,
        MuxDiv,
        Smooth,
        Last
    };

    void setSettings(VelModSection::Settings *settings) { _settings = settings; }

    virtual int rows() const override { return _settings ? int(Last) : 0; }
    virtual int columns() const override { return 2; }

    virtual void cell(int row, int column, StringBuilder &str) const override {
        if (column == 0) {
            switch (Item(row)) {
            case Length:    str("Length"); break;
            case MuxDiv:    str("Mux Div"); break;
            case Smooth:    str("Smooth"); break;
            case Last:      break;
            }
        } else if (column == 1) {
            switch (Item(row)) {
            case Length:    str("%d", _settings->length()); break;
            case MuxDiv:    str("%d", _settings->muxDiv()); break;
            case Smooth:    str("%d%%", _settings->smooth()); break;
            case Last:      break;
            }
        }
    }

    virtual void edit(int row, int column, int value, bool shift) override {
        if (column != 1) {
            return;
        }
        switch (Item(row)) {
        case Length:    _settings->setLength(_settings->length() + value * (shift ? 16 : 1)); break;
        case MuxDiv:    _settings->setMuxDiv(_settings->muxDiv() + value); break;
        // 1 % per detent, shift: 5 % (like Slide Time)
        case Smooth:    _settings->setSmooth(ModelUtils::adjustedByStep(_settings->smooth(), value, 5, !shift)); break;
        case Last:      break;
        }
    }

    // step buttons 1-16 set length and mux div directly
    virtual int indexedCount(int row) const override { return Item(row) == Smooth ? 0 : 16; }
    virtual int indexed(int row) const override {
        switch (Item(row)) {
        case Length:    return _settings->length() - 1;
        case MuxDiv:    return _settings->muxDiv() - 1;
        case Smooth:
        case Last:      break;
        }
        return -1;
    }
    virtual void setIndexed(int row, int index) override {
        if (index < 0 || index >= indexedCount(row)) {
            return;
        }
        if (Item(row) == Length) {
            _settings->setLength(index + 1);
        } else {
            _settings->setMuxDiv(index + 1);
        }
    }

    virtual void setSelectedScale(int defaultScale, bool force = false) override {}

private:
    VelModSection::Settings *_settings = nullptr;
};
