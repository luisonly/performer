#pragma once

#include "ArpTrack.h"
#include "Config.h"

#include "CurveTrack.h"
#include "LogicSequence.h"
#include "LogicTrack.h"
#include "MidiCvTrack.h"
#include "MuxSection.h"
#include "StochasticSequence.h"
#include "StochasticTrack.h"
#include "Track.h"
#include "NoteSequence.h"
#include "CurveSequence.h"
#include "ArpSequence.h"
#include "Project.h"
#include "UserScale.h"

#include "core/utils/Container.h"

#include <bitset>

class ClipBoard {
public:
    typedef std::bitset<CONFIG_STEP_COUNT> SelectedSteps;

    ClipBoard(Project &project);

    void clear();

    void copyTrack(const Track &track);
    void copyNoteSequence(const NoteSequence &noteSequence);
    void copyNoteSequenceSteps(const NoteSequence &noteSequence, const SelectedSteps &selectedSteps);
    void copyNoteSequenceSteps(NoteSequence &noteSequence, const SelectedSteps &selectedSteps);
    void copyCurveSequence(const CurveSequence &curveSequence);
    void copyCurveSequenceSteps(const CurveSequence &curveSequence, const SelectedSteps &selectedSteps);
    void copyStochasticSequence(const StochasticSequence &noteSequence);
    void copyStochasticSequenceSteps(const StochasticSequence &noteSequence, const SelectedSteps &selectedSteps);
    void copyLogicSequence(const LogicSequence &noteSequence);
    void copyLogicSequenceSteps(const LogicSequence &noteSequence, const SelectedSteps &selectedSteps);
    void copyArpSequence(const ArpSequence &noteSequence);
    void copyArpSequenceSteps(const ArpSequence &noteSequence, const SelectedSteps &selectedSteps);
    void copyPattern(int patternIndex);
    void copyVelModSteps(const VelModSection::Sequence &sequence, const SelectedSteps &selectedSteps);
    void copyUserScale(const UserScale &userScale);

    void pasteTrack(Track &track) const;
    void pasteNoteSequence(NoteSequence &noteSequence) const;
    void pasteNoteSequenceSteps(NoteSequence &noteSequence, const SelectedSteps &selectedSteps) const;
    void pasteCurveSequence(CurveSequence &curveSequence) const;
    void pasteCurveSequenceSteps(CurveSequence &curveSequence, const SelectedSteps &selectedSteps) const;
    void pasteStochasticSequence(StochasticSequence &noteSequence) const;
    void pasteStochasticSequenceSteps(StochasticSequence &noteSequence, const SelectedSteps &selectedSteps) const;
    void pasteLogicSequence(LogicSequence &noteSequence) const;
    void pasteLogicSequenceSteps(LogicSequence &noteSequence, const SelectedSteps &selectedSteps) const;
    void pasteArpSequence(ArpSequence &noteSequence) const;
    void pasteArpSequenceSteps(ArpSequence &noteSequence, const SelectedSteps &selectedSteps) const;    
    void pastePattern(int patternIndex) const;
    void pasteVelModSteps(VelModSection::Sequence &sequence, const SelectedSteps &selectedSteps) const;
    void pasteUserScale(UserScale &userScale) const;

    bool canPasteTrack() const;
    bool canPasteNoteSequence() const;
    bool canPasteNoteSequenceSteps() const;
    bool canPasteCurveSequence() const;
    bool canPasteCurveSequenceSteps() const;
    bool canPasteStochasticSequence() const;
    bool canPasteStochasticSequenceSteps() const;
    bool canPasteLogicSequence() const;
    bool canPasteLogicSequenceSteps() const;
    bool canPasteArpSequence() const;
    bool canPasteArpSequenceSteps() const;    
    bool canPastePattern() const;
    bool canPasteVelModSteps() const;
    bool canPasteUserScale() const;

private:
    enum class Type : uint8_t {
        None,
        Track,
        NoteSequence,
        NoteSequenceSteps,
        CurveSequence,
        CurveSequenceSteps,
        StochasticSequence,
        StochasticSequenceSteps,
        LogicSequence,
        LogicSequenceSteps,
        ArpSequence,
        ArpSequenceSteps,        
        Pattern,
        UserScale,
        VelModSteps,
    };

    struct NoteSequenceSteps {
        NoteSequence sequence;
        SelectedSteps selected;
    };

    struct CurveSequenceSteps {
        CurveSequence sequence;
        SelectedSteps selected;
    };

    struct StochasticSequenceSteps {
        StochasticSequence sequence;
        SelectedSteps selected;
    };

    struct LogicSequenceSteps {
        LogicSequence sequence;
        SelectedSteps selected;
    };

    struct ArpSequenceSteps {
        ArpSequence sequence;
        SelectedSteps selected;
    };

    // VEL / MOD steps (raw: pasting VEL steps on MOD keeps the levels, not the values)
    struct VelModSteps {
        VelModSection::Sequence sequence;
        SelectedSteps selected;
    };

    struct Pattern {
        struct {
            Track::TrackMode trackMode;
            union {
                NoteSequence note;
                CurveSequence curve;
                StochasticSequence stochastic;
                LogicSequence logic;
                ArpSequence arp;
            } data;
        } sequences[CONFIG_TRACK_COUNT];
        MuxClockSequence muxClock;
        MuxFreezeSequence muxFreeze;
        // VEL / MOD of note tracks 1-4 (does not grow the clipboard: a track is larger than a pattern)
        VelModSection::Sequence velMod[VelModSection::TrackCount][int(VelModSection::Kind::Last)];
        VelModSection::Settings velModSettings[VelModSection::TrackCount][int(VelModSection::Kind::Last)];
    };

    Project &_project;
    Type _type = Type::None;
    Container<Track, NoteTrack, CurveTrack, MidiCvTrack, StochasticTrack, LogicTrack, ArpTrack, NoteSequence, NoteSequenceSteps, CurveSequence, CurveSequenceSteps, StochasticSequence, StochasticSequenceSteps, LogicSequence, LogicSequenceSteps, ArpSequence, ArpSequenceSteps, Pattern, UserScale, VelModSteps> _container;
};
