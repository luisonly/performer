#include "MonitorPage.h"

#include "ui/painters/WindowPainter.h"

#include "engine/CvInput.h"
#include "engine/CvOutput.h"
#include "engine/NoteTrackEngine.h"
#include "engine/CurveTrackEngine.h"
#include "engine/LogicTrackEngine.h"
#include "engine/StochasticEngine.h"
#include "engine/ArpTrackEngine.h"

#include "core/utils/StringBuilder.h"

enum class Function {
    CvIn    = 0,
    CvOut   = 1,
    Midi    = 2,
    Stats   = 3,
    Mux     = 4,
};

#if CONFIG_ENABLE_MUX_DEBUG
static const char *functionNames[] = { "CV IN", "CV OUT", "MIDI", "STATS", "MUX" };
#else
static const char *functionNames[] = { "CV IN", "CV OUT", "MIDI", "STATS", nullptr };
#endif

static void formatMidiMessage(StringBuilder &eventStr, StringBuilder &dataStr, const MidiMessage &msg) {
    if (msg.isChannelMessage()) {
        int channel = msg.channel() + 1;
        switch (msg.channelMessage()) {
        case MidiMessage::NoteOff:
            eventStr("NOTE OFF");
            dataStr("CH=%d NOTE=%d VEL=%d", channel, msg.note(), msg.velocity());
            return;
        case MidiMessage::NoteOn:
            eventStr("NOTE ON");
            dataStr("CH=%d NOTE=%d VEL=%d", channel, msg.note(), msg.velocity());
            return;
        case MidiMessage::KeyPressure:
            eventStr("KEY PRESSURE");
            dataStr("CH=%d NOTE=%d PRE=%d", channel, msg.note(), msg.keyPressure());
            return;
        case MidiMessage::ControlChange:
            eventStr("CONTROL CHANGE");
            dataStr("CH=%d NUM=%d VAL=%d", channel, msg.controlNumber(), msg.controlValue());
            return;
        case MidiMessage::ProgramChange:
            eventStr("PROGRAM CHANGE");
            dataStr("CH=%d NUM=%d", channel, msg.programNumber());
            return;
        case MidiMessage::ChannelPressure:
            eventStr("CHANNEL PRESSURE");
            dataStr("CH=%d PRE=%d", channel, msg.channelPressure());
            return;
        case MidiMessage::PitchBend:
            eventStr("PITCH BEND");
            dataStr("CH=%d VAL=%d", channel, msg.pitchBend());
            return;
        }
    } else if (msg.isSystemMessage()) {
        switch (msg.systemMessage()) {
        case MidiMessage::SystemExclusive:
            eventStr("SYSEX");
            return;
        case MidiMessage::TimeCode:
            eventStr("TIME CODE");
            dataStr("DATA=%02x", msg.data0());
            return;
        case MidiMessage::SongPosition:
            eventStr("SONG POSITION");
            dataStr("POS=%d", msg.songPosition());
            return;
        case MidiMessage::SongSelect:
            eventStr("SONG SELECT");
            dataStr("NUM=%d", msg.songNumber());
            return;
        case MidiMessage::TuneRequest:
            eventStr("TUNE REQUEST");
            return;
        default: break;
        }
    }
}

MonitorPage::MonitorPage(PageManager &manager, PageContext &context) :
    BasePage(manager, context)
{}

void MonitorPage::enter() {
}

void MonitorPage::exit() {
}

void MonitorPage::draw(Canvas &canvas) {
    WindowPainter::clear(canvas);
    WindowPainter::drawHeader(canvas, _model, _engine, "MONITOR");
    WindowPainter::drawActiveFunction(canvas, functionNames[int(_mode)]);
    WindowPainter::drawFooter(canvas, functionNames, pageKeyState(), int(_mode));

    canvas.setBlendMode(BlendMode::Set);
    canvas.setFont(Font::Tiny);
    canvas.setColor(Color::Bright);

    switch (_mode) {
    case Mode::CvIn:
        drawCvIn(canvas);
        break;
    case Mode::CvOut:
        drawCvOut(canvas);
        break;
    case Mode::Midi:
        drawMidi(canvas);
        break;
    case Mode::Stats:
        drawStats(canvas);
        break;
    case Mode::Mux:
#if CONFIG_ENABLE_MUX_DEBUG
        drawMux(canvas);
#endif
        break;
    }
}

void MonitorPage::updateLeds(Leds &leds) {
}

void MonitorPage::keyPress(KeyPressEvent &event) {
    const auto &key = event.key();

    if (key.pageModifier()) {
        return;
    }

    if (key.isFunction()) {
        switch (Function(key.function())) {
        case Function::CvIn:
            _mode = Mode::CvIn;
            break;
        case Function::CvOut:
            _mode = Mode::CvOut;
            break;
        case Function::Midi:
            _mode = Mode::Midi;
            break;
        case Function::Stats:
            _mode = Mode::Stats;
            break;
        case Function::Mux:
#if CONFIG_ENABLE_MUX_DEBUG
            _mode = Mode::Mux;
#endif
            break;
        }
    }
}

void MonitorPage::encoder(EncoderEvent &event) {
}

void MonitorPage::midi(MidiEvent &event) {
    _lastMidiMessage = event.message();
    _lastMidiMessagePort = event.port();
    _lastMidiMessageTicks = os::ticks();
}

void MonitorPage::drawCvIn(Canvas &canvas) {
    FixedStringBuilder<16> str;

    int w = Width / 4;
    int h = 8;

    for (size_t i = 0; i < CvInput::Channels; ++i) {
        int x = i * w;
        int y = 32;

        str.reset();
        str("CV%d", i + 1);
        canvas.drawTextCentered(x, y - h, w, h, str);

        str.reset();
        str("%.2fV", _engine.cvInput().channel(i));
        canvas.drawTextCentered(x, y, w, h, str);
    }
}

void MonitorPage::drawCvOut(Canvas &canvas) {
    FixedStringBuilder<16> str;

    int w = Width / 4;
    int h = 8;

    for (size_t i = 0; i < CvOutput::Channels; ++i) {
        int x = (i % 4) * w;
        int y = 20 + (i / 4) * 20;

        str.reset();
        str("CV%d", i + 1);
        canvas.drawTextCentered(x, y - h, w, h, str);

        str.reset();
        str("%.2fV", _engine.cvOutput().channel(i));
        canvas.drawTextCentered(x, y, w, h, str);
    }
}

void MonitorPage::drawMidi(Canvas &canvas) {

    if (os::ticks() - _lastMidiMessageTicks < os::time::ms(1000)) {
        FixedStringBuilder<32> eventStr;
        FixedStringBuilder<32> dataStr;
        formatMidiMessage(eventStr, dataStr, _lastMidiMessage);
        canvas.drawTextCentered(0, 24 - 8, Width, 16, midiPortName(_lastMidiMessagePort));
        canvas.drawTextCentered(0, 32 - 8, Width, 16, eventStr);
        canvas.drawTextCentered(0, 40 - 8, Width, 16, dataStr);
    }
}

void MonitorPage::drawStats(Canvas &canvas) {
    auto stats = _engine.stats();

    auto drawValue = [&] (int index, const char *name, const char *value) {
        canvas.drawText(10, 20 + index * 10, name);
        canvas.drawText(100, 20 + index * 10, value);
    };

    {
        int seconds = stats.uptime;
        int minutes = seconds / 60;
        int hours = minutes / 60;
        FixedStringBuilder<16> str("%d:%02d:%02d", hours, minutes % 60, seconds % 60);
        drawValue(0, "UPTIME:", str);
    }

    {
        FixedStringBuilder<16> str("%d", stats.midiRxOverflow);
        drawValue(1, "MIDI OVF:", str);
    }

    {
        FixedStringBuilder<16> str("%d", stats.usbMidiRxOverflow);
        drawValue(2, "USBMIDI OVF:", str);
    }

}

#if CONFIG_ENABLE_MUX_DEBUG
// mux receive (MuxSlave) and send counters, MIDI start / stop / continue received, parser errors, receive overflows,
// and per mux track: received pulses towards the next step / mux div, current step
void MonitorPage::drawMux(Canvas &canvas) {
    const auto &mux = _engine.muxEngine();
    const auto &st = mux.stats();
    const auto &cs = _engine.clock().muxSlaveStats();
    auto stats = _engine.stats();

    // the footer is left out to make room: F1-F5 still switch modes
    canvas.setColor(Color::None);
    canvas.fillRect(0, 10, Width, Height - 10);
    canvas.setColor(Color::Bright);

    int y = 17;
    auto line = [&] (const char *text) {
        canvas.drawText(2, y, text);
        y += 7;
    };

    FixedStringBuilder<64> str;
    str("RUN %d  TIMEOUT %d (%d.%dS)  FRZ %d  PEND %d  AGE %dMS", int(_engine.state().running()), int(mux.remoteTimedOut()),
        int(mux.remoteTimeout()), int(mux.remoteTimeout() * 10) % 10, int(mux.frozen()), mux.remotePendingPulses(),
        int(std::min(mux.remoteSilence(), 99.f) * 1000));
    line(str);
    str.reset();
    str("CLK ON %u OFF %u  STOPPED %u  RESUME %u  DROP %u", unsigned(st.clockOns), unsigned(st.clockOffs),
        unsigned(st.clockOnsStopped), unsigned(st.resumes), unsigned(st.clockOnsDropped));
    line(str);
    str.reset();
    str("PULSE %u  RST %u/%u  FRZ %u/%u  TO %u  PER %u", unsigned(st.pulses), unsigned(st.resets), unsigned(st.resetOns),
        unsigned(st.freezeOns), unsigned(st.freezeOffs), unsigned(st.timeouts), unsigned(mux.remotePeriod()));
    line(str);
    str.reset();
    str("START %u STOP %u CONT %u  PARSE ERR %u  OVF %u", unsigned(cs.starts), unsigned(cs.stops), unsigned(cs.continues),
        unsigned(stats.midiParserErrors), unsigned(stats.midiRxOverflow));
    line(str);
    str.reset();
    str("TX CLK ON %u OFF %u  ON WHILE ON %u", unsigned(st.sentClockOns), unsigned(st.sentClockOffs), unsigned(st.sentOnWhileOn));
    line(str);

    for (int track = 0; track < CONFIG_TRACK_COUNT; ++track) {
        const auto &trackEngine = _engine.trackEngine(track);
        int step = -1;
        switch (trackEngine.trackMode()) {
        case Track::TrackMode::Note:        step = trackEngine.as<NoteTrackEngine>().currentStep(); break;
        case Track::TrackMode::Curve:       step = trackEngine.as<CurveTrackEngine>().currentStep(); break;
        case Track::TrackMode::Logic:       step = trackEngine.as<LogicTrackEngine>().currentStep(); break;
        case Track::TrackMode::Stochastic:  step = trackEngine.as<StochasticEngine>().currentStep(); break;
        case Track::TrackMode::Arp:         step = trackEngine.as<ArpTrackEngine>().currentStep(); break;
        default: break;
        }
        str.reset();
        if (trackEngine.usesMuxClock()) {
            str("%d %d/%d S%d", track + 1, trackEngine.muxPulseCount(), _project.track(track).muxDiv(), step + 1);
        } else {
            str("%d TRACK", track + 1);
        }
        canvas.drawText(2 + (track % 4) * 64, y + (track / 4) * 7, str);
    }
}
#endif
