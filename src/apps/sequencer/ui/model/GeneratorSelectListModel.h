#pragma once

#include "Config.h"

#include "ListModel.h"

#include "engine/generators/Generator.h"

class GeneratorSelectListModel : public ListModel {
public:
    // Range Random (the last mode) is only listed on note tracks
    void setRangeRandomAvailable(bool available) { _rangeRandomAvailable = available; }

    virtual int rows() const override {
        return int(Generator::Mode::Last) - (_rangeRandomAvailable ? 0 : 1);
    }

    virtual int columns() const override {
        return 1;
    }

    virtual void cell(int row, int column, StringBuilder &str) const override {
        if (column == 0) {
            str(Generator::modeName(Generator::Mode(row)));
        }
    }

    virtual void edit(int row, int column, int value, bool shift) override {
    }

    virtual void setSelectedScale(int defaultScale, bool force = false) override {};

private:
    bool _rangeRandomAvailable = false;
};
