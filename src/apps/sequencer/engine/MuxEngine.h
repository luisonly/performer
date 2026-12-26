#pragma once

#include "SequenceState.h"

#include "model/Model.h"

#include "MidiPort.h"

#include "core/midi/MidiMessage.h"

#include "core/utils/Random.h"

#include <cstdint>

class Engine;

// Plays the mux section's two sequences (clock speed and freeze).
// It is ticked by the engine once per engine tick, before the track engines,
// so tracks always see the clock value and freeze state of the current tick.
//
// Mux reset measure (doc/MUX_MIDI_SYNC_SPEC.md, 2): both sequences count ticks from the last mux reset,
// tick() reports a mux reset so the engine restarts the mux following tracks on the same tick.
//
// Mux MIDI out (doc/MUX_MIDI_SYNC_SPEC.md, 3): when enabled, broadcasts the mux section as control notes:
// clock pulse every clockValue * 8 ticks (mux div 1), reset before the clock pulse of a mux reset,
// freeze held while frozen, or repeat while CLK OUT keeps running. Freezes made with keys also send frz2 on top
// (doc/FRZ2_NORST_SPEC.md, 1, see MuxMidiConfig::Frz2Send). Clock and reset notes are released after half a pulse interval.
//
// Mux MIDI mirror (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 6): instead of the own mux section, the received control and loop
// notes are passed on with the unit's own send settings, one message for one, in order and as soon as received (see
// MuxMidiConfig::sendsMirror). Notes still on are released on transport stop and when the clock notes stop arriving.
//
// Pattern sync (doc/PATTERN_SYNC_SPEC.md, 1 - 4): a received pattern note selects that pattern on all tracks, in every
// clock mode. The unit's own pattern changes are sent as a pattern note and, if on, as a program change to a Hermod+,
// and restart every track (reset on pattern change). A received change is only passed on by the mirror, never sent
// again or answered with a reset, so units connected both ways don't keep triggering each other.
//
// MuxSlave clock mode (doc/MUX_MIDI_SYNC_SPEC.md, 4): the local clock speed and freeze sequences are bypassed,
// the received control notes drive the mux following tracks: each clock note is one pulse (applied on the next
// local engine tick), a reset note restarts the tracks, the freeze note holds freeze. The pulse interval used
// for gate lengths is the time between the last two received pulses. On transport stop, or after 2 seconds
// without a clock note, freeze is released and the gates of mux following tracks are turned off.
class MuxEngine {
public:
    MuxEngine(Engine &engine, Model &model);

    // transport start / reset: releases all sounding control notes
    void reset();
    // transport stop: releases all sounding control notes (held freeze included)
    void stop();

    // returns true if a mux reset (reset measure, or received reset note in MuxSlave) happens on this tick
    bool tick(uint32_t tick);

    // a pattern change took effect (doc/PATTERN_SYNC_SPEC.md, 2 - 4), called by the engine before the mux tick.
    // pattern: the new pattern, different: false if the playing pattern was selected again, canReset: false if it was
    // selected with NORST (doc/FRZ2_NORST_SPEC.md, 3)
    void patternChanged(int pattern, bool different, bool canReset);

    // tracks on their own clock go back to step 1 on this tick
    bool trackReset() const { return _trackReset; }
    // tick the tracks on their own clock count from: transport start (0), or the last pattern reset / received reset
    uint32_t trackOrigin() const { return _trackOrigin; }

    // called every engine update with the elapsed time in seconds (MuxSlave timeout)
    void update(float dt);

    // MuxSlave: consumes the received control notes, returns true if consumed
    bool receiveMidi(MidiPort port, const MidiMessage &message);

    // true when following a remote mux section via MIDI (MuxSlave clock mode)
    bool remote() const { return _model.project().clockSetup().mode() == ClockSetup::Mode::MuxSlave; }

    // mixed clock sources (doc/STUTTER_LOOP_SPEC.md, 7): outside MuxSlave, with Ext Mux In on, the received notes
    // drive the Mux Ext tracks while the unit's own mux section keeps running for the Mux tracks
    bool extIn() const { return !remote() && _model.project().muxSection().midi().extMuxIn(); }
    // the received notes are used (MuxSlave or ext mux in)
    bool receiving() const { return remote() || extIn(); }
    // the received freeze, repeat or frz2 note is held (and clock notes arrive)
    bool extFrozen() const { return receiving() && remoteFrozen() && !_remoteTimedOut; }
    // a received reset note or a pattern reset was applied on this tick (MuxSlave: same as tick()'s result)
    bool extReset() const { return _extReset; }

    // per track: what its clock and freeze come from (doc/PATTERN_SYNC_SPEC.md, 5). Every track sees the unit's own freeze
    // sources, except Mux Ext tracks with ext mux in, which only follow the received notes. The received freeze and loop
    // notes reach the other tracks depending on Bus Frz/Reset; in MuxSlave all mux tracks follow them.
    enum class Follow : uint8_t {
        Internal,   // Mux track
        Received,   // Mux Ext track, any mux track in MuxSlave
        Own,        // track on its own clock
    };
    // sources: the freezes the track lets through (Track::freezeSources())
    bool trackFrozen(Follow follow, uint8_t sources) const { return freezeLoop(follow, sources) > 0; }
    int trackLoopLength(Follow follow, uint8_t sources) const { return std::max(1, freezeLoop(follow, sources)); }
    // changes whenever a new loop has to start on the track. Called on every tick for every track, so a freeze that ends
    // and starts again between two steps counts
    uint8_t trackLoopGeneration(int trackIndex, Follow follow, uint8_t sources) const;

    // MuxSlave: true if a received clock pulse is applied on the current tick
    bool remotePulse() const { return _remotePulse; }

    // seconds without a received clock note after which a mux slave releases freeze and gates:
    // at least RemoteTimeout, or twice the measured time between clock notes if that is longer
    static constexpr float RemoteTimeout = 2.f;
    float remoteTimeout() const;

    // current clock speed value in mux units (1/96 note), from a Mux Clock route if there is one
    int clockValue() const;

    // CV routing overrides (doc/GATE_FREEZE_SPEC.md, 6), set by the routing engine on every update:
    // clockValue > 0 replaces the clock speed sequence's value, freeze forces freeze on.
    // Not used in MuxSlave (the local mux section is bypassed).
    void setRouteOverrides(int clockValue, bool freeze) {
        _routeClockValue = clockValue;
        _routeFreeze = freeze;
    }
    int routeClockValue() const { return _routeClockValue; }
    bool routeFreeze() const { return _routeFreeze; }

    // manual freeze (doc/MANUAL_FREEZE_SPEC.md): held encoder on the mux pages, set by the UI.
    // Forces freeze on top of every other source, also in MuxSlave (on top of the received freeze note).
    // Transport stop ends it.
    void setManualFreeze(bool on) { _manualFreeze = on; }
    bool manualFreeze() const { return _manualFreeze; }

    // live stutter (doc/STUTTER_LOOP_SPEC.md, 3): 0 = off, 1-8 = loop length, set by the UI while a track button is
    // held. A freeze source on top of every other one; does nothing in MuxSlave (slaves follow the master's notes).
    void setStutter(int length, bool pressed = true) {
        _stutter = clamp(length, 0, 8);
        if (pressed && length > 0) {
            _repeatPressedLast = false;
        }
    }
    int stutter() const { return _stutter; }

    // beat repeat (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 7.3): like live stutter, but always keeps CLK OUT running. With both
    // held, the one pressed last sets the loop length (pressed = false: a button was released, another is still held)
    void setBeatRepeat(int length, bool pressed = true) {
        _beatRepeat = clamp(length, 0, 8);
        if (pressed && length > 0) {
            _repeatPressedLast = true;
        }
    }
    int beatRepeat() const { return _beatRepeat; }
    bool beatRepeatLeads() const { return _beatRepeat > 0 && (_stutter == 0 || _repeatPressedLast); }

    // loop length of the live stutter or beat repeat, 0 = none
    int liveLoopLength() const { return remote() ? 0 : (beatRepeatLeads() ? int(_beatRepeat) : int(_stutter)); }

    // loops (doc/STUTTER_LOOP_SPEC.md, 2.6): length of the loop played while frozen, from the highest priority active
    // source: live stutter or beat repeat, then the lit freeze step's Loop value, else 1 (classic freeze). Only meaningful while
    // frozen().
    int loopLength() const { return trackLoopLength(Follow::Internal, Track::AllFreezeSources); }

    // freeze sequence loop run (doc/STUTTER_LOOP_SPEC.md, 4): consecutive lit freeze steps with the same loop / repeats
    // are one loop; with repeats N it ends after loop x N mux pulses and that freeze is spent until the run ends
    bool sequenceFrozen() const;
    bool sequenceRunSpent() const { return _seqRun.active && _seqRun.spent; }

    // octa freeze in (doc/OCTA_FREEZE_SPEC.md): last CC 48 >= threshold, while Octa In is on.
    // Forces freeze on top of every other source, also in MuxSlave. CC 48 received while stopped is ignored,
    // transport stop and switching Octa In off clear it.
    bool octaFreezeIn() const;

    // CLK OUT / RST OUT levels when Clock Out Source is Mux (doc/MUX_CLOCK_OUTPUT_SPEC.md), written to the jacks by
    // the engine: CLK OUT pulses on every mux pulse except while stopped by a freeze
    // (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 7: any freeze source that is not a repeat), RST OUT on mux resets and transport start
    bool clockOutput() const { return _clockOutputTicks > 0; }
    bool resetOutput() const { return _resetOutputTicks > 0; }
    // true while the freeze sequence's current step is on and its probability roll succeeded, a Mux Freeze
    // route is above its threshold, or manual freeze is held (MuxSlave: while the freeze note is held, the
    // slave never rolls, or manual freeze is held)
    bool frozen() const;

    // track step interval in engine ticks for the given mux div
    // (received pulses: measured time between the last two of them)
    uint32_t interval(int muxDiv, bool remoteTrack = false) const {
        if (remote() || remoteTrack) {
            return _remotePeriod * muxDiv;
        }
        return uint32_t(clockValue()) * MuxClockSequence::TicksPerUnit * muxDiv;
    }

    // diagnostics for the mux debug page and the tests: what was received (MuxSlave) and sent (master)
    struct Stats {
        // MuxSlave receive
        uint32_t clockOns = 0;          // clock note-ons received
        uint32_t clockOffs = 0;         // clock note-offs received
        uint32_t clockOnsStopped = 0;   // clock note-ons received right after a stop (ignored)
        uint32_t resumes = 0;           // clock note-ons that continued a stopped transport
        uint32_t clockOnsDropped = 0;   // clock note-ons dropped because too many pulses were pending
        uint32_t resetOns = 0;          // reset note-ons received
        uint32_t freezeOns = 0;         // freeze note-ons received
        uint32_t freezeOffs = 0;        // freeze note-offs received
        uint32_t pulses = 0;            // pulses applied to the tracks
        uint32_t resets = 0;            // resets applied to the tracks
        uint32_t timeouts = 0;          // no-clock timeouts fired
        // master send
        uint32_t sentClockOns = 0;
        uint32_t sentClockOffs = 0;
        uint32_t sentOnWhileOn = 0;     // clock note-ons sent while the previous clock note was still on
    };
    const Stats &stats() const { return _stats; }
    void clearStats() { _stats = Stats(); }

    // MuxSlave state for the debug page
    float remoteSilence() const { return _remoteSilence; }
    bool remoteTimedOut() const { return _remoteTimedOut; }
    bool remoteFrozen() const { return remoteFrozen(Track::AllFreezeSources); }
    int remotePendingPulses() const { return _remotePendingPulses; }
    uint32_t remotePeriod() const { return _remotePeriod; }

    // currently playing steps (-1 when not playing)
    int clockStep() const { return _clockState.step(); }
    int freezeStep() const { return _freezeState.step(); }

    // pattern the mux section plays
    int pattern() const { return _model.project().muxPatternIndex(); }

private:
    const MuxClockSequence &clockSequence() const { return _model.project().muxSection().clockSequence(pattern()); }
    const MuxFreezeSequence &freezeSequence() const { return _model.project().muxSection().freezeSequence(pattern()); }

    // returns true if the sequence arrived on a step on this tick
    template<typename Sequence>
    bool tickSequence(SequenceState &state, const Sequence &sequence, uint32_t tick);
    // clock speed sequence with freeze mux clk on: steps one at a time and holds its position while frozen
    void tickClockSequenceHeld(uint32_t tick);

    // mux midi out
    bool sendEnabled() const { return _model.project().muxSection().midi().sendsInternal(remote()); }
    // muxReset: send the reset note, patternReset: also while mirroring
    void tickMidi(bool muxReset, bool patternReset);
    void releaseShortNotes();
    void sendReset(uint32_t offTicks);
    void noteOn(MuxMidiConfig::Control control);
    void noteOff(MuxMidiConfig::Control control);
    void allNotesOff();
    void send(uint8_t ports, const MidiMessage &message);

    // mux midi mirror
    void updateMirror();
    void mirrorControl(MuxMidiConfig::Control control, bool on);
    void mirrorLoopNote(int length, bool on);
    void mirrorHeldFreeze();
    bool _mirroring = false;

    // MuxSlave
    bool tickRemote(uint32_t tick);
    void resetRemote();
    void releaseRemote(bool keepFreeze = false);

    Engine &_engine;
    Model &_model;

    SequenceState _clockState;
    SequenceState _freezeState;
    // probability roll of the current freeze step, made once when the freeze sequence arrives on a step
    bool _freezeRollPassed = false;
    // routing overrides
    int _routeClockValue = 0;
    bool _routeFreeze = false;
    volatile bool _manualFreeze = false;
    volatile uint8_t _stutter = 0;
    volatile uint8_t _beatRepeat = 0;
    volatile bool _repeatPressedLast = false;

    // loop generation: bumped when freeze starts or the loop length changes while frozen (only compared for equality
    // between steps, so one byte is enough)
    struct LoopGenerationState {
        uint8_t generation = 0;
        uint8_t lastLoop = 0;   // 0 = not frozen
        uint8_t lastId = 0;
        void update(int loop, uint8_t id) {
            if (loop > 0 && (loop != lastLoop || id != lastId)) {
                ++generation;
            }
            lastLoop = loop;
            lastId = id;
        }
    };
    bool _extReset = false;

    // loop length (1 = classic freeze) of the highest priority active freeze source, 0 = not frozen
    int freezeLoop(Follow follow, uint8_t sources) const;
    // identifies the loop played: a change starts a new one
    uint8_t freezeId(Follow follow, uint8_t sources) const;
    bool remoteFrozen(uint8_t sources) const {
        return ((sources & Track::freezeBit(Track::FreezeSource::Ext)) && (_remoteFreezeNote || _remoteRepeatNote)) ||
               ((sources & Track::freezeBit(Track::FreezeSource::Ext2)) && _remoteFreeze2Note);
    }
    // the received freeze reaches a track / the mux section
    bool receivedFrozen(Follow follow, uint8_t sources) const;
    // the unit's own freeze sources: includeOcta = octa freeze in counts
    bool ownFrozen(bool includeOcta) const;
    // the frz2 note is sent on top of freeze / repeat
    bool sendsFreeze2() const;
    MuxMidiConfig::BusScope busScope() const { return _model.project().muxSection().midi().busScope(); }
    bool busAllTracks() const { return busScope() == MuxMidiConfig::BusScope::AllTracks; }
    bool extFreezeToMuxActive() const { return !remote() && busScope() != MuxMidiConfig::BusScope::MuxExt && extFrozen(); }

    // CLK OUT: the unit's own freeze sources stop it (freeze clk out: Stop), the received freeze note stops it, and frz2 unless it
    // comes with a repeat note
    bool ownFreezeStopsClock() const;
    bool clockStopped() const;
    bool extClockStopped() const { return extFrozen() && (_remoteFreezeNote || !_remoteRepeatNote); }

    void updateTrackReset(uint32_t tick, bool reset);
    void updateLoopGenerations();
    void updateSequenceRun();
    void countSequenceRunPulse();
    bool sequenceStepLit() const;

    struct SequenceRun {
        bool active = false;
        bool spent = false;
        uint8_t loop = 1;
        uint8_t repeats = 0;
        uint32_t pulses = 0;
        uint32_t id = 0;
    };
    SequenceRun _seqRun;

    mutable LoopGenerationState _loopGenerations[CONFIG_TRACK_COUNT];
    LoopGenerationState _loopGeneration;    // of the mux section itself, for the loop notes sent

    // octa freeze in state, and time (s) incoming CC 48 is ignored after sending one (feedback loop protection)
    bool receiveOcta(MidiPort port, const MidiMessage &message);
    bool _octaFrozen = false;
    float _octaIgnoreTime = 0.f;
    static constexpr float OctaIgnoreTime = 0.05f;

    // octa freeze out: CC 48 = out value when freeze starts, release value when it ends (on changes only).
    // Not sent for a freeze started by Octa Freeze In alone (no echo back to the Octatrack).
    void tickOctaOut(bool frozen);
    void sendOcta(uint8_t ports, int channel, int value);
    void releaseOctaOut();
    bool _octaLastFrozen = false;
    bool _octaOutSent = false;      // out value sent, release pending
    uint8_t _octaOutSentPorts = 0;  // where it was sent, the release goes there too
    uint8_t _octaOutSentChannel = 0;

    // clock outputs: remaining high ticks
    void tickOutputs(bool reset, bool pulse, bool stopped, uint32_t interval);
    uint32_t _clockOutputTicks = 0;
    uint32_t _resetOutputTicks = 0;
    bool _startPending = false;
    bool _pulse = false;
    Random _rng;

    // pulse clock for midi out (mux div 1), restarts on transport start and mux reset
    uint32_t _pulseCounter = 0;
    bool _pulseStarted = false;

    // sounding control notes: where they were sent, so the note off matches even if settings change
    enum PortMask : uint8_t { PortMidi = 1, PortUsb = 2 };
    struct SoundingNote {
        uint8_t ports = 0;  // 0 = not sounding
        uint8_t channel = 0;
        uint8_t note = 0;
        uint8_t loopLength = 0;    // loop length note only
        uint32_t offCountdown = 0; // ticks until note off (clock / reset), 0 = held (freeze)
    };
    SoundingNote _sounding[MuxMidiConfig::ControlCount];
    // loop length note (doc/STUTTER_LOOP_SPEC.md, 5), a short note like the clock note
    SoundingNote _soundingLoop;
    uint8_t _loopNoteGeneration = 0;
    uint8_t outPorts() const;
    void sendLoopNote(int length, uint32_t offTicks);
    void loopNoteOff();

    // pattern notes
    bool receivePattern(MidiPort port, const MidiMessage &message);
    void sendPatternNote(int pattern, float length);
    void patternNoteOff();
    static constexpr float PatternNoteLength = 0.02f;   // seconds: also sent while stopped, without ticks
    SoundingNote _soundingPattern;
    float _patternNoteTime = 0.f;       // until the note off, 0 = held (mirrored: until its note off is received)
    int8_t _receivedPattern = -1;       // selected by a received pattern note, until the change takes effect

    // pattern reset: applied on the next tick. Reset points of the mux sequences and of the tracks on their own clock
    bool _patternResetPending = false;
    bool _trackReset = false;
    uint32_t _muxOrigin = 0;
    uint32_t _trackOrigin = 0;

    // MuxSlave state
    static constexpr uint8_t MaxPendingPulses = 8;
    static constexpr uint32_t DefaultRemotePeriod = 48; // 1/16 until two pulses were received
    uint8_t _remoteLoopLength = 1;     // last loop note received (1 until one arrives after transport start)
    uint32_t _remoteLoopId = 0;         // counts received loop notes: each one starts a new loop while frozen
    uint8_t _remotePendingPulses = 0;
    bool _remoteResetPending = false;
    bool _remotePulse = false;
    bool _remoteFreezeNote = false;     // held notes: all freeze the tracks, only a repeat note keeps CLK OUT running
    bool _remoteRepeatNote = false;
    bool _remoteFreeze2Note = false;
    bool _remoteLastPulseValid = false;
    bool _remoteTimedOut = true;
    uint32_t _remoteLastPulseTick = 0;
    uint32_t _remotePeriod = DefaultRemotePeriod;
    float _remoteSilence = 0.f;
    static constexpr float MaxRemoteGap = 60.f;
    bool _remoteHaveClock = false; // a clock note was received since the last reset
    // seconds the transport has been stopped: a clock note-on continues it, except right after a stop (a clock note
    // sent by the master just before its own stop can arrive after the stop byte)
    float _stoppedTime = 0.f;
    static constexpr float ResumeDelay = 0.1f;
    float _remoteGap = 0.f;        // seconds between the last two clock notes

    Stats _stats;
};
