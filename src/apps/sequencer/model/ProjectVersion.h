enum ProjectVersion {
    // added NoteTrack::cvUpdateMode
    Version4 = 4,

    // added storing user scales with project
    // added Project::name
    // added UserScale::name
    Version5 = 5,

    // added Project::cvGateInput
    Version6 = 6,

    // added NoteSequence::Step::gateOffset
    Version7 = 7,

    // added CurveTrack::slideTime
    Version8 = 8,

    // added MidiCvTrack::arpeggiator
    Version9 = 9,

    // expanded divisor to 16 bits
    Version10 = 10,

    // added ClockSetup::clockOutputSwing
    // added Project::curveCvInput
    Version11 = 11,

    // added TrackState::fillAmount
    // added NoteSequence::Step::condition
    Version12 = 12,

    // added Routing::MidiSource::Event::NoteRange
    Version13 = 13,

    // swapped Curve::Type::Low with Curve::Type::High
    Version14 = 14,

    // added MidiCvTrack::lowNote/highNote
    // changed CurveSequence::Step layout
    // added CurveTrack::shapeProbabilityBias
    // added CurveTrack::gateProbabilityBias
    Version15 = 15,

    // added MidiCvTrack::notePriority
    Version16 = 16,

    // changed Arpeggiator::octaves
    Version17 = 17,

    // added Project::timeSignature
    Version18 = 18,

    // expanded Song::slots to 64 entries
    Version19 = 19,

    // added MidiCvTrack::slideTime
    Version20 = 20,

    // added MidiCvTrack::transpose
    Version21 = 21,

    // added CurveTrack::muteMode
    Version22 = 22,

    // added Route::Target::Scale and Route::Target::RootNote
    Version23 = 23,

    // expanded MidiOutput::outputs to 16 entries
    Version24 = 24,

    // added Song::Slot::mutes
    Version25 = 25,

    // added NoteTrack::fillMuted
    Version26 = 26,

    // expanded NoteSequence::Step to 64 bits, expanded NoteSequence::Step::Condition to 7 bits
    Version27 = 27,

    // added CurveTrack::offset
    Version28 = 28,

    // added Project::midiInput
    Version29 = 29,

    // added Project::monitorMode
    Version30 = 30,

    // changed MidiCvTrack::VoiceConfig to 8-bit value
    Version31 = 31,

    // added Project::midiPgmChange
    Version32 = 32,

    // added Track::name and expand noteRetrigger to 3 bits and nprobability to 6bits
    Version33 = 33,

    // add bypass scale
    Version34 = 34,

    // add sequence name
    Version35 = 35,

    // change note length form 3 to 4 bits
    Version36 = 36,

    // add logic track
    Version37 = 37,

    // add arp track and malekko integration
    Version38 = 38,

    // add pattern follow
    Version39 = 39,

    // added MuxSection (clock speed and freeze sequences)
    // added Track::clockSource and Track::muxDiv
    Version40 = 40,

    // added MuxSection::resetMeasure and MuxSection::midi (mux midi sync)
    // added ClockSetup::Mode::MuxSlave
    Version41 = 41,

    // added MuxFreezeSequence probabilities
    Version42 = 42,

    // added MuxClockSequence::freezeMuxClk
    Version43 = 43,

    // added Routing::Target::MuxClock and Routing::Target::MuxFreeze (new serialized target ids only)
    Version44 = 44,

    // added NoteSequence::Step::gateFreeze
    Version45 = 45,

    // added ClockSetup::clockOutputSource
    Version46 = 46,

    // added MuxMidiConfig octa freeze (CC48 in / out)
    Version47 = 47,

    // added VelModSection (VEL / MOD curves of note tracks 1-4, Midi CC)
    Version48 = 48,

    // added MuxFreezeSequence loop / repeats per step
    Version49 = 49,

    // added MuxMidiConfig loop base notes (send / receive)
    Version50 = 50,

    // added Routing::Target::MuxDiv (new serialized target id only)
    Version51 = 51,

    // added Track::ClockSource::MuxExt, ClockSetup::ClockOutputSource::MuxExt, MuxMidiConfig ext mux in / ext freeze
    Version52 = 52,

    // VelModSection steps: five shapes, 3 + 6 + 7 bits (shape, min level, max value)
    Version53 = 53,

    // added VelModSection settings per curve and pattern (mux div, length)
    Version54 = 54,

    // added SdRandomOptions
    Version55 = 55,

    // added MuxMidiConfig::outSource
    Version56 = 56,

    // added MuxMidiConfig repeat notes, MuxSection::freezeClockRun
    Version57 = 57,

    // added VelModSection smooth per curve and pattern
    Version58 = 58,

    // added MuxMidiConfig pattern in / hermod+ out / song pattern change, bus scope instead of ext freeze to mux;
    // MuxSection::resetOnPatternChange, freezeReturn
    Version59 = 59,

    // added Track freeze sources, MuxMidiConfig frz2 notes / frz2 send; the default repeat note moved from 16 to 48
    Version60 = 60,

    // freeze return per track (stored with the freeze sources) instead of per project
    Version61 = 61,

    // automatically derive latest version
    Last,
    Latest = Last - 1,
};
