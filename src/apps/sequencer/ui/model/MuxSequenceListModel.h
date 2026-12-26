#pragma once

#include "Config.h"

#include "ListModel.h"

#include "model/Project.h"

// Settings of a mux sequence (clock speed or freeze), used for quick edit on the mux edit pages.
// MuxResetMeasure is the mux section's own (per project) reset measure, edited from the clock speed page.
// FreezeClockOut (per project) is edited from the freeze page: CLK OUT stops or keeps running while frozen.
// ResetOnPatternChange (per project) is edited from the clock speed page, FreezeReturn sets
// the freeze return of all tracks at once, from the freeze page (doc/FREEZE_RETURN_PER_TRACK_SPEC.md, 2).
// FreezeMuxClk is a clock speed sequence setting (doc/GATE_FREEZE_SPEC.md, 5), only available on the clock speed page.
class MuxSequenceListModel : public ListModel {
public:
    enum Item {
        FirstStep,
        LastStep,
        RunMode,
        Divisor,
        ResetMeasure,
        MuxResetMeasure,
        FreezeMuxClk,
        FreezeClockOut,
        ResetOnPatternChange,
        FreezeReturn,
        Last
    };

    // clockSequence: the edited clock speed sequence, nullptr on the freeze page
    void setSequence(MuxSequence *sequence, Project *project, MuxClockSequence *clockSequence = nullptr) {
        _sequence = sequence;
        _project = project;
        _clockSequence = clockSequence;
    }

    virtual int rows() const override {
        return _sequence ? Last : 0;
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
        switch (Item(row)) {
        case FirstStep:     _sequence->editFirstStep(value, shift); break;
        case LastStep:      _sequence->editLastStep(value, shift); break;
        case RunMode:       _sequence->editRunMode(value, shift); break;
        case Divisor:       _sequence->editDivisor(value, shift); break;
        case ResetMeasure:  _sequence->editResetMeasure(value, shift); break;
        case MuxResetMeasure: _project->muxSection().editResetMeasure(value, shift); break;
        case FreezeMuxClk:  if (_clockSequence) _clockSequence->editFreezeMuxClk(value, shift); break;
        case FreezeClockOut:_project->muxSection().editFreezeClockRun(value, shift); break;
        case ResetOnPatternChange: _project->muxSection().editResetOnPatternChange(value, shift); break;
        case FreezeReturn:  _project->setFreezeReturnAll(value < 0); break;
        case Last:          break;
        }
    }

    virtual int indexedCount(int row) const override {
        switch (Item(row)) {
        case FirstStep:
        case LastStep:
        case Divisor:
        case ResetMeasure:
        case MuxResetMeasure:
            return 16;
        case RunMode:
            return int(Types::RunMode::Last);
        case FreezeMuxClk:
            return _clockSequence ? 2 : -1;
        case FreezeClockOut:
        case ResetOnPatternChange:
        case FreezeReturn:
            return 2;
        case Last:
            break;
        }
        return -1;
    }

    virtual int indexed(int row) const override {
        switch (Item(row)) {
        case FirstStep:     return _sequence->firstStep();
        case LastStep:      return _sequence->lastStep();
        case RunMode:       return int(_sequence->runMode());
        case Divisor:       return _sequence->indexedDivisor();
        case ResetMeasure:  return _sequence->resetMeasure();
        case MuxResetMeasure: return _project->muxSection().resetMeasure();
        case FreezeMuxClk:  return _clockSequence ? int(_clockSequence->freezeMuxClk()) : -1;
        case FreezeClockOut:return int(_project->muxSection().freezeClockRun());
        case ResetOnPatternChange: return int(_project->muxSection().resetOnPatternChange());
        case FreezeReturn:  return _project->freezeReturnAll() == Project::FreezeReturn::Mixed ? -1 : int(_project->freezeReturnAll());
        case Last:          break;
        }
        return -1;
    }

    virtual void setIndexed(int row, int index) override {
        if (index < 0 || index >= indexedCount(row)) {
            return;
        }
        switch (Item(row)) {
        case FirstStep:     _sequence->setFirstStep(index); break;
        case LastStep:      _sequence->setLastStep(index); break;
        case RunMode:       _sequence->setRunMode(Types::RunMode(index)); break;
        case Divisor:       _sequence->setIndexedDivisor(index); break;
        case ResetMeasure:  _sequence->setResetMeasure(index); break;
        case MuxResetMeasure: _project->muxSection().setResetMeasure(index); break;
        case FreezeMuxClk:  if (_clockSequence) _clockSequence->setFreezeMuxClk(index != 0); break;
        case FreezeClockOut:_project->muxSection().setFreezeClockRun(index != 0); break;
        case ResetOnPatternChange: _project->muxSection().setResetOnPatternChange(index != 0); break;
        case FreezeReturn:  _project->setFreezeReturnAll(index == 0); break;
        case Last:          break;
        }
    }

    virtual void setSelectedScale(int defaultScale, bool force = false) override {}

private:
    static const char *itemName(Item item) {
        switch (item) {
        case FirstStep:     return "First Step";
        case LastStep:      return "Last Step";
        case RunMode:       return "Run Mode";
        case Divisor:       return "Divisor";
        case ResetMeasure:  return "Reset Measure";
        case MuxResetMeasure: return "Mux Reset";
        case FreezeMuxClk:  return "Freeze Mux Clk";
        case FreezeClockOut:return "Frz CLK OUT";
        case ResetOnPatternChange: return "Pat Chg Reset";
        case FreezeReturn:  return "Frz Return All";
        case Last:          break;
        }
        return nullptr;
    }

    void formatValue(Item item, StringBuilder &str) const {
        switch (item) {
        case FirstStep:     _sequence->printFirstStep(str); break;
        case LastStep:      _sequence->printLastStep(str); break;
        case RunMode:       _sequence->printRunMode(str); break;
        case Divisor:       _sequence->printDivisor(str); break;
        case ResetMeasure:  _sequence->printResetMeasure(str); break;
        case MuxResetMeasure: _project->muxSection().printResetMeasure(str); break;
        case FreezeMuxClk:  if (_clockSequence) _clockSequence->printFreezeMuxClk(str); break;
        case FreezeClockOut:_project->muxSection().printFreezeClockRun(str); break;
        case ResetOnPatternChange: _project->muxSection().printResetOnPatternChange(str); break;
        case FreezeReturn: {
            auto freezeReturn = _project->freezeReturnAll();
            str(freezeReturn == Project::FreezeReturn::Mixed ? "Mixed" : Track::freezeReturnName(freezeReturn == Project::FreezeReturn::JumpAhead));
            break;
        }
        case Last:          break;
        }
    }

    MuxSequence *_sequence = nullptr;
    Project *_project = nullptr;
    MuxClockSequence *_clockSequence = nullptr;
};
