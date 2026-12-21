#include "UnitTest.h"

#include "core/midi/MidiParser.h"
#include "core/utils/Random.h"

#include <vector>

// DIN MIDI receive path as on the STM32 (platform/stm32/drivers/Midi.cpp, engine/Engine.cpp): the receive interrupt
// passes clock / start / stop / continue bytes to the clock (recv filter), every other byte goes through the parser,
// the engine turns note-on velocity 0 into note-off. Fed with the mux control notes of a master.

namespace {

struct Receiver {
    MidiParser parser;
    int channel = 14;
    int clockNote = 13;
    uint32_t clockOns = 0, clockOffs = 0, realTime = 0, other = 0;

    void feed(uint8_t byte) {
        if (MidiMessage::isClockMessage(byte)) {
            ++realTime;     // handled by the clock in the interrupt, never reaches the parser
            return;
        }
        if (parser.feed(byte)) {
            MidiMessage message = parser.message();
            message.fixFakeNoteOff();
            if ((message.isNoteOn() || message.isNoteOff()) && message.channel() == channel && message.note() == clockNote) {
                if (message.isNoteOn()) ++clockOns; else ++clockOffs;
            } else {
                ++other;
            }
        }
    }
};

// master side: full status bytes (as MuxEngine / Midi::send do), or running status with velocity 0 note-offs
void appendNote(std::vector<uint8_t> &out, bool on, int channel, int note, bool runningStatus, uint8_t &lastStatus) {
    uint8_t status = uint8_t((runningStatus ? 0x90 : (on ? 0x90 : 0x80)) | channel);
    if (!runningStatus || status != lastStatus) {
        out.push_back(status);
    }
    lastStatus = status;
    out.push_back(uint8_t(note));
    out.push_back(on ? 127 : (runningStatus ? 0 : 64));
}

} // namespace

UNIT_TEST("MidiParser") {

    CASE("mux notes with real-time bytes at any position: every clock note-on parsed, no errors") {
        for (int runningStatus = 0; runningStatus < 2; ++runningStatus) {
            Receiver rx;
            Random rng(42 + runningStatus);
            const uint8_t realTimeBytes[] = { 0xf8, 0xf8, 0xf8, 0xfa, 0xfb, 0xfc, 0xfe, 0xff, 0xf9, 0xfd };
            uint8_t lastStatus = 0;
            uint32_t sentOns = 0, sentOffs = 0;
            for (int i = 0; i < 200000; ++i) {
                std::vector<uint8_t> bytes;
                // clock on / off, sometimes a reset or freeze note
                int note = rng.nextRange(10) == 0 ? 14 + rng.nextRange(2) : 13;
                bool on = (i & 1) == 0;
                appendNote(bytes, on, 14, note, runningStatus, lastStatus);
                if (note == 13) { if (on) ++sentOns; else ++sentOffs; }
                for (auto byte : bytes) {
                    // real-time bytes may come between any two bytes, also between status and data
                    while (rng.nextRange(4) == 0) {
                        rx.feed(realTimeBytes[rng.nextRange(sizeof(realTimeBytes))]);
                    }
                    rx.feed(byte);
                }
            }
            expectEqual(rx.clockOns, sentOns);
            expectEqual(rx.clockOffs, sentOffs);
            expectEqual(rx.parser.errors(), 0u);
            expectTrue(rx.realTime > 0);
        }
    }

    CASE("a lost byte (overrun) costs at most the message it was in, the parser never gets stuck") {
        Receiver rx;
        Random rng(7);
        uint8_t lastStatus = 0;
        uint32_t sentOns = 0, lost = 0;
        for (int i = 0; i < 200000; ++i) {
            std::vector<uint8_t> bytes;
            bool on = (i & 1) == 0;
            appendNote(bytes, on, 14, 13, false, lastStatus);
            if (on) ++sentOns;
            for (auto byte : bytes) {
                if (rng.nextRange(1000) == 0) { ++lost; continue; }
                rx.feed(byte);
            }
        }
        // each lost byte loses at most the note-on it belonged to (or turns a note-off into a missing one)
        expectTrue(rx.clockOns + lost >= sentOns);
        expectTrue(rx.clockOns > sentOns - lost - 1);
        // after the losses, a clean stretch parses every note-on
        uint32_t before = rx.clockOns;
        for (int i = 0; i < 1000; ++i) {
            std::vector<uint8_t> bytes;
            appendNote(bytes, (i & 1) == 0, 14, 13, false, lastStatus);
            for (auto byte : bytes) rx.feed(byte);
        }
        expectEqual(rx.clockOns - before, 500u);
    }
}
