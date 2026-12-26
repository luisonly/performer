#pragma once

#include "Config.h"

#include "ListModel.h"

#include "model/SdRandomOptions.h"
#include "model/Types.h"

// SD Random options (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 5): the options of one track, or one of the two shape lists.
class SdRandomListModel : public ListModel {
public:
    enum class View : uint8_t {
        Track,
        VelModShapes,
        CurveShapes,
    };

    enum NoteItem {
        Gates,
        Density,
        Notes,
        BaseNote,
        Spread,
        Vel,
        VelLow,
        VelHigh,
        Mod,
        ModLow,
        ModHigh,
        NoteItemLast
    };

    enum CurveItem {
        Curves,
        CurveLow,
        CurveHigh,
        CurveItemLast
    };

    SdRandomListModel(SdRandomOptions &options) :
        _options(options)
    {}

    View view() const { return _view; }
    void setView(View view) { _view = view; }

    int track() const { return _track; }
    void setTrack(int track) { _track = track; }

    virtual int rows() const override {
        switch (_view) {
        case View::Track:           return isNoteTrack() ? int(NoteItemLast) : int(CurveItemLast);
        case View::VelModShapes:    return VelModSection::ShapeCount;
        case View::CurveShapes:     return SdRandomOptions::CurveShapeCount;
        }
        return 0;
    }

    virtual int columns() const override { return 2; }

    // curve drawn next to a shape row, Curve::Last if the row is no shape
    Curve::Type shapeCurve(int row) const {
        switch (_view) {
        case View::VelModShapes:    return VelModSection::shapeCurve(row);
        case View::CurveShapes:     return Curve::Type(row);
        case View::Track:           break;
        }
        return Curve::Last;
    }

    virtual void cell(int row, int column, StringBuilder &str) const override {
        if (_view != View::Track) {
            if (column == 0) {
                str("%s", _view == View::VelModShapes ? VelModSection::shapeName(row) : curveShapeName(row));
            } else {
                printOnOff(str, _view == View::VelModShapes ? _options.velModShape(row) : _options.curveShape(row));
            }
        } else if (isNoteTrack()) {
            noteCell(NoteItem(row), column, str);
        } else {
            curveCell(CurveItem(row), column, str);
        }
    }

    virtual void edit(int row, int column, int value, bool shift) override {
        if (column != 1) {
            return;
        }
        bool on = value > 0;
        int step = value * (shift ? 10 : 1);
        if (_view == View::VelModShapes) {
            _options.setVelModShape(row, on);
        } else if (_view == View::CurveShapes) {
            _options.setCurveShape(row, on);
        } else if (isNoteTrack()) {
            auto &o = _options.noteTrack(_track);
            const auto vel = VelModSection::Kind::Vel;
            const auto mod = VelModSection::Kind::Mod;
            switch (NoteItem(row)) {
            case Gates:         o.gates = on; break;
            case Density:       o.setDensity(o.density + step); break;
            case Notes:         o.notes = on; break;
            case BaseNote:      o.setBaseNote(o.baseNote + value * (shift ? 12 : 1)); break;
            case Spread:        o.setSpread(o.spread + value * (shift ? 12 : 1)); break;
            case Vel:           o.vel = on; break;
            case VelLow:        o.setLow(vel, o.low[int(vel)] + step); break;
            case VelHigh:       o.setHigh(vel, o.high[int(vel)] + step); break;
            case Mod:           o.mod = on; break;
            case ModLow:        o.setLow(mod, o.low[int(mod)] + step); break;
            case ModHigh:       o.setHigh(mod, o.high[int(mod)] + step); break;
            case NoteItemLast:  break;
            }
        } else {
            auto &o = _options.curveTrack(_track);
            switch (CurveItem(row)) {
            case Curves:        o.curves = on; break;
            case CurveLow:      o.setLow(o.low + step); break;
            case CurveHigh:     o.setHigh(o.high + step); break;
            case CurveItemLast: break;
            }
        }
    }

    virtual void setSelectedScale(int defaultScale, bool force = false) override {}

private:
    bool isNoteTrack() const { return _track < SdRandomOptions::NoteTrackCount; }

    static void printOnOff(StringBuilder &str, bool on) { str(on ? "On" : "Off"); }

    void noteCell(NoteItem item, int column, StringBuilder &str) const {
        static const char *names[] = {
            "Gates", "Gate Density", "Notes", "Base Note", "Note Spread", "VEL", "VEL Low", "VEL High", "MOD(Pitch)", "MOD(Pitch) Low", "MOD(Pitch) High"
        };
        if (column == 0) {
            str("%s", names[item]);
            return;
        }
        const auto &o = _options.noteTrack(_track);
        switch (item) {
        case Gates:         printOnOff(str, o.gates); break;
        case Density:       str("%d%%", o.density); break;
        case Notes:         str(o.notes ? "Range Random" : "Off"); break;
        case BaseNote:      Types::printMidiNote(str, o.baseNote); break;
        case Spread:        str("%d", o.spread); break;
        case Vel:           printOnOff(str, o.vel); break;
        case VelLow:        str("%d", o.low[int(VelModSection::Kind::Vel)]); break;
        case VelHigh:       str("%d", o.high[int(VelModSection::Kind::Vel)]); break;
        case Mod:           printOnOff(str, o.mod); break;
        case ModLow:        str("%d", o.low[int(VelModSection::Kind::Mod)]); break;
        case ModHigh:       str("%d", o.high[int(VelModSection::Kind::Mod)]); break;
        case NoteItemLast:  break;
        }
    }

    void curveCell(CurveItem item, int column, StringBuilder &str) const {
        static const char *names[] = { "Curves", "Curve Low", "Curve High" };
        if (column == 0) {
            str("%s", names[item]);
            return;
        }
        const auto &o = _options.curveTrack(_track);
        switch (item) {
        case Curves:        printOnOff(str, o.curves); break;
        case CurveLow:      str("%d", o.low); break;
        case CurveHigh:     str("%d", o.high); break;
        case CurveItemLast: break;
        }
    }

    // in the order of Curve's function table (the Curve::Type names don't follow it)
    static const char *curveShapeName(int shape) {
        static const char *names[] = {
            "Low", "High", "Step Up", "Step Down",
            "Ramp Up", "Ramp Down", "Ramp Up 1/2", "Ramp Dn 1/2", "2x Ramp Up", "2x Ramp Dn",
            "Exp Up", "Exp Down", "Exp Up 1/2", "Exp Dn 1/2", "2x Exp Up", "2x Exp Dn",
            "Log Up", "Log Down", "Log Up 1/2", "Log Dn 1/2", "2x Log Up", "2x Log Dn",
            "Smooth Up", "Smooth Dn", "Smth Up 1/2", "Smth Dn 1/2", "2x Smth Up", "2x Smth Dn",
            "Triangle", "Rev Tri", "Bell", "Rev Bell",
            "Exp Dn 2x", "Exp Up 2x", "Exp Dn 3x", "Exp Up 3x", "Exp Dn 4x", "Exp Up 4x", "Trigger",
        };
        static_assert(sizeof(names) / sizeof(names[0]) == SdRandomOptions::CurveShapeCount, "a name for every curve shape");
        return names[shape];
    }

    SdRandomOptions &_options;
    View _view = View::Track;
    uint8_t _track = 0;
};
