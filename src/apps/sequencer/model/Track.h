#pragma once

#include "Config.h"
#include "Types.h"
#include "Serialize.h"
#include "ModelUtils.h"
#include "NoteTrack.h"
#include "CurveTrack.h"
#include "MidiCvTrack.h"
#include "StochasticTrack.h"
#include "LogicTrack.h"
#include "ArpTrack.h"

#include "core/Debug.h"
#include "core/math/Math.h"
#include "core/utils/StringUtils.h"
#include "core/utils/Container.h"

#include <cstdint>
#include <cstring>

#if CONFIG_ENABLE_SANITIZE
# define SANITIZE_TRACK_MODE(_actual_, _expected_) ASSERT(_actual_ == _expected_, "invalid track mode");
#else // CONFIG_ENABLE_SANITIZE
# define SANITIZE_TRACK_MODE(_actual_, _expected_) {}
#endif // CONFIG_ENABLE_SANITIZE

class Project;

class Track {
public:
    //----------------------------------------
    // Types
    //----------------------------------------
    static constexpr size_t NameLength = FileHeader::NameLength; 

    enum class TrackMode : uint8_t {
        Note,
        Curve,
        MidiCv,
        Stochastic,
        Arp,
        Logic,
        Last,
        Default = Note
    };

    static const char *trackModeName(TrackMode trackMode) {
        switch (trackMode) {
        case TrackMode::Note:   return "Note";
        case TrackMode::Curve:  return "Curve";
        case TrackMode::MidiCv: return "MIDI/CV";
        case TrackMode::Stochastic: return "Stochastic";
        case TrackMode::Logic:  return "Logic";
        case TrackMode::Arp:    return "Arp";
        case TrackMode::Last:   break;
        }
        return nullptr;
    }

    // MuxExt (doc/STUTTER_LOOP_SPEC.md, 7): the clock, freeze, loop and reset notes received from another unit's mux
    // section (Mux MIDI -> Ext Mux In), in Master / Slave mode. In MuxSlave, Mux and MuxExt tracks both follow them.
    enum class ClockSource : uint8_t {
        Mux,
        Track,
        MuxExt,
        Last
    };

    static const char *clockSourceName(ClockSource clockSource) {
        switch (clockSource) {
        case ClockSource::Mux:   return "Mux";
        case ClockSource::Track: return "Track";
        case ClockSource::MuxExt:return "Mux Ext";
        case ClockSource::Last:  break;
        }
        return nullptr;
    }

    // freezes this track lets through (doc/FRZ2_NORST_SPEC.md, 2). They only affect the track's own playback, linked
    // tracks use the settings of the track they link to.
    enum class FreezeSource : uint8_t {
        Int,        // freeze sequence, Mux Freeze route
        Manual,     // live stutter, beat repeat, manual freeze
        Ext,        // received freeze and repeat notes, octa freeze in
        Ext2,       // received frz2 notes
        Last
    };

    static constexpr uint8_t freezeBit(FreezeSource source) { return 1 << int(source); }
    static constexpr uint8_t AllFreezeSources = (1 << int(FreezeSource::Last)) - 1;

    static const char *freezeSourceName(FreezeSource source) {
        switch (source) {
        case FreezeSource::Int:     return "Int Frz";
        case FreezeSource::Manual:  return "Manual Frz";
        case FreezeSource::Ext:     return "Ext Frz";
        case FreezeSource::Ext2:    return "Ext Frz2";
        case FreezeSource::Last:    break;
        }
        return nullptr;
    }

    static constexpr int MuxDivMin = 1;
    static constexpr int MuxDivMax = 16;

    static uint8_t trackModeSerialize(TrackMode trackMode) {
        switch (trackMode) {
        case TrackMode::Note:   return 0;
        case TrackMode::Curve:  return 1;
        case TrackMode::MidiCv: return 2;
        case TrackMode::Stochastic: return 3;
        case TrackMode::Logic:  return 4;
        case TrackMode::Arp:   return 5;
        case TrackMode::Last:   break;
        }
        return 0;
    }


    //----------------------------------------
    // Properties
    //----------------------------------------

    // trackIndex

    int trackIndex() const { return _trackIndex; }

    // trackMode

    TrackMode trackMode() const { return _trackMode; }

    void printTrackMode(StringBuilder &str) const {
        str(trackModeName(trackMode()));
    }

    // linkTrack

    int linkTrack() const { return _linkTrack; }
    void setLinkTrack(int linkTrack) {
        _linkTrack = clamp(linkTrack, -1, _trackIndex - 1);
    }

    void editLinkTrack(int value, bool shift) {
        setLinkTrack(linkTrack() + value);
    }

    void printLinkTrack(StringBuilder &str) const {
        if (linkTrack() == -1) {
            str("None");
        } else {
            str("Track%d", linkTrack() + 1);
        }
    }

    // clockSource (Mux = follow the mux section, Track = use the track's own divisor)

    ClockSource clockSource() const { return _clockSource; }
    void setClockSource(ClockSource clockSource) {
        _clockSource = ModelUtils::clampedEnum(clockSource);
    }

    void editClockSource(int value, bool shift) {
        setClockSource(ModelUtils::adjustedEnum(clockSource(), value));
    }

    void printClockSource(StringBuilder &str) const {
        str(clockSourceName(clockSource()));
    }

    // follows the mux section (MIDI/CV tracks are not step based and never follow)
    bool followsMux() const {
        return (_clockSource == ClockSource::Mux || _clockSource == ClockSource::MuxExt) && _trackMode != TrackMode::MidiCv;
    }
    // follows the received mux notes (Mux Ext) instead of the unit's own mux section (outside MuxSlave)
    bool followsMuxExt() const {
        return _clockSource == ClockSource::MuxExt && _trackMode != TrackMode::MidiCv;
    }

    // muxDiv (multiplier applied to the mux clock value)

    // a Mux Div route (doc/STUTTER_LOOP_SPEC.md, 6) overrides it while it exists, the stored value is kept
    int muxDiv() const { return _muxDiv.get(Routing::isRouted(Routing::Target::MuxDiv, _trackIndex)); }
    void setMuxDiv(int muxDiv, bool routed = false) {
        _muxDiv.set(clamp(muxDiv, MuxDivMin, MuxDivMax), routed);
    }

    void editMuxDiv(int value, bool shift) {
        if (!Routing::isRouted(Routing::Target::MuxDiv, _trackIndex)) {
            setMuxDiv(muxDiv() + value);
        }
    }

    void printMuxDiv(StringBuilder &str) const {
        Routing::printRouted(str, Routing::Target::MuxDiv, _trackIndex);
        str("%d", muxDiv());
    }

    // freezeSources (bit mask)

    uint8_t freezeSources() const { return _freezeSources; }
    bool freezeSource(FreezeSource source) const { return _freezeSources & freezeBit(source); }
    void setFreezeSource(FreezeSource source, bool on) {
        _freezeSources = on ? (_freezeSources | freezeBit(source)) : (_freezeSources & ~freezeBit(source));
    }

    // freezeJumpAhead (doc/FREEZE_RETURN_PER_TRACK_SPEC.md): where the track continues after a freeze. Jump ahead: where
    // it would be without it, resume: where it started. Linked tracks use the setting of the track they link to.

    bool freezeJumpAhead() const { return !_freezeResume; }
    void setFreezeJumpAhead(bool on) { _freezeResume = !on; }
    static const char *freezeReturnName(bool jumpAhead) { return jumpAhead ? "Jump Ahead" : "Resume"; }

    // noteTrack

    const NoteTrack &noteTrack() const { SANITIZE_TRACK_MODE(_trackMode, TrackMode::Note); return *_track.note; }
          NoteTrack &noteTrack()       { SANITIZE_TRACK_MODE(_trackMode, TrackMode::Note); return *_track.note; }

    // curveTrack

    const CurveTrack &curveTrack() const { SANITIZE_TRACK_MODE(_trackMode, TrackMode::Curve); return *_track.curve; }
          CurveTrack &curveTrack()       { SANITIZE_TRACK_MODE(_trackMode, TrackMode::Curve); return *_track.curve; }

    // midiCvTrack

    const MidiCvTrack &midiCvTrack() const { SANITIZE_TRACK_MODE(_trackMode, TrackMode::MidiCv); return *_track.midiCv; }
          MidiCvTrack &midiCvTrack()       { SANITIZE_TRACK_MODE(_trackMode, TrackMode::MidiCv); return *_track.midiCv; }

    const StochasticTrack &stochasticTrack() const { SANITIZE_TRACK_MODE(_trackMode, TrackMode::Stochastic); return *_track.stochastic; }
          StochasticTrack &stochasticTrack()       { SANITIZE_TRACK_MODE(_trackMode, TrackMode::Stochastic); return *_track.stochastic; }

    const LogicTrack &logicTrack() const { SANITIZE_TRACK_MODE(_trackMode, TrackMode::Logic); return *_track.logic; }
          LogicTrack &logicTrack()       { SANITIZE_TRACK_MODE(_trackMode, TrackMode::Logic); return *_track.logic; }

    const ArpTrack &arpTrack() const { SANITIZE_TRACK_MODE(_trackMode, TrackMode::Arp); return *_track.arp; }
          ArpTrack &arpTrack()       { SANITIZE_TRACK_MODE(_trackMode, TrackMode::Arp); return *_track.arp; }          

    //----------------------------------------
    // Methods
    //----------------------------------------

    Track() {
        clearFreeze();
        initContainer();
    }

    void clear();
    void clearPattern(int patternIndex);
    void copyPattern(int src, int dst);
    bool duplicatePattern(int patternIndex);

    void gateOutputName(int index, StringBuilder &str) const;
    void cvOutputName(int index, StringBuilder &str) const;

    void write(VersionedSerializedWriter &writer) const;
    void read(VersionedSerializedReader &reader);

    Track &operator=(const Track &other) {
        ASSERT(_trackMode == other._trackMode, "invalid track mode");
        _linkTrack = other._linkTrack;
        _clockSource = other._clockSource;
        _muxDiv = other._muxDiv;
        _freezeSources = other._freezeSources;
        _freezeResume = other._freezeResume;
        _container = other._container;
        setContainerTrackIndex(_trackIndex);
        return *this;
    }

private:
    void clearFreeze() {
        _freezeSources = AllFreezeSources;
        _freezeResume = false;
    }

    void setTrackIndex(int trackIndex);
    void setContainerTrackIndex(int trackIndex);

    // Note: always call through Project::setTrackMode
    void setTrackMode(TrackMode trackMode) {
        trackMode = ModelUtils::clampedEnum(trackMode);
        if (trackMode != _trackMode) {
            _trackMode = trackMode;
            initContainer();
        }
    }

    void initContainer();

    uint8_t _trackIndex = -1;
    TrackMode _trackMode;
    int8_t _linkTrack;
    ClockSource _clockSource;
    Routable<uint8_t> _muxDiv;
    uint8_t _freezeSources : 4;
    uint8_t _freezeResume : 1;

    Container<NoteTrack, CurveTrack, MidiCvTrack, StochasticTrack, LogicTrack, ArpTrack> _container;
    union {
        NoteTrack *note;
        CurveTrack *curve;
        MidiCvTrack *midiCv;
        StochasticTrack *stochastic;
        LogicTrack *logic;
        ArpTrack *arp;
    } _track;

    friend class Project;
    friend class ClipBoard;
};

#undef SANITIZE_TRACK_MODE
