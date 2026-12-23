#pragma once

#include "Config.h"

#include "ListModel.h"

#include "model/VelModSection.h"

// Settings of a VEL / MOD curve (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 3), used for quick edit on the VEL / MOD pages.
class VelModListModel : public ListModel {
public:
    enum Item {
        Length,
        MuxDiv,
        Last
    };

    void setSettings(VelModSection::Settings *settings) { _settings = settings; }

    virtual int rows() const override { return _settings ? int(Last) : 0; }
    virtual int columns() const override { return 2; }

    virtual void cell(int row, int column, StringBuilder &str) const override {
        if (column == 0) {
            str(Item(row) == Length ? "Length" : "Mux Div");
        } else if (column == 1) {
            str("%d", Item(row) == Length ? _settings->length() : _settings->muxDiv());
        }
    }

    virtual void edit(int row, int column, int value, bool shift) override {
        if (column != 1) {
            return;
        }
        if (Item(row) == Length) {
            _settings->setLength(_settings->length() + value * (shift ? 16 : 1));
        } else {
            _settings->setMuxDiv(_settings->muxDiv() + value);
        }
    }

    // step buttons 1-16 set the value directly
    virtual int indexedCount(int row) const override { return 16; }
    virtual int indexed(int row) const override { return (Item(row) == Length ? _settings->length() : _settings->muxDiv()) - 1; }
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
