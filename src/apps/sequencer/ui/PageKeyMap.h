#pragma once

#include "Key.h"

//  Project     Layout      Routing     MidiOutput  UserScale   MuxClk  MuxFrz  System
//  SequenceEdt Sequence    Track       Song        -           MuxMidi SdRand  Monitor

namespace PageKeyMap {

    enum Page {
        Clock           = Key::Tempo,
        Pattern         = Key::Pattern,
        Performer       = Key::Performer,
        Overview        = Key::Left,

        Project         = Key::Track0,
        Layout          = Key::Track1,
        Routing         = Key::Track2,
        MidiOutput      = Key::Track3,
        UserScale       = Key::Track4,
        MuxClock        = Key::Track5,
        MuxFreeze       = Key::Track6,

        SequenceEdit    = Key::Step0,
        Sequence        = Key::Step1,
        Track           = Key::Step2,
        Song            = Key::Step3,
        // page + S6 (the stochastic edit page keeps its own page + S6 "loop cleared")
        MuxMidi         = Key::Step5,
        // page + S7 (the note / logic step pages keep their own page + S7 undo, the stochastic page its loop on/off)
        SdRandom        = Key::Step6,

        System          = Key::Track7,
        Monitor         = Key::Step7,
    };

    static bool isPageKey(int code) {
        switch (code) {
        case Clock:
        case Pattern:
        case Performer:
        case Overview:

        case Project:
        case Layout:
        case Routing:
        case MidiOutput:
        case UserScale:
        case MuxClock:
        case MuxFreeze:

        case SequenceEdit:
        case Sequence:
        case Track:
        case Song:
        case MuxMidi:
        case SdRandom:

        case System:
        case Monitor:
            return true;
        default:
            break;
        }

        return false;
    }

} // namespace PageKeyMap
