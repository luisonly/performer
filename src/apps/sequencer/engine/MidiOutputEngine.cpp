#include "MidiOutputEngine.h"
#include "Engine.h"
#include "Slide.h"

#include "model/Model.h"
#include "model/MidiOutput.h"
#include "model/Project.h"

#include "core/midi/MidiMessage.h"

#include <cmath>

// velocity of notes on an output whose VEL Track source is not a note track
static constexpr int NoVelModVelocity = 100;

MidiOutputEngine::MidiOutputEngine(Engine &engine, Model &model):
    _engine(engine),
    _project(model.project()),
    _midiOutput(model.project().midiOutput())
{
    for (int trackIndex = 0; trackIndex < VelModSection::TrackCount; ++trackIndex) {
        for (int i = 0; i < int(VelModSection::Kind::Last); ++i) {
            auto kind = VelModSection::Kind(i);
            _velModTarget[trackIndex][i] = VelModSection::levelToValue(kind, VelModSection::defaultLevel(kind));
            _velModSmoothed[trackIndex][i] = _velModTarget[trackIndex][i];
        }
    }
}

void MidiOutputEngine::reset() {
    // transport start: the curves start at their own value, no glide from where they were
    _velModJump = 0xff;
    for (int outputIndex = 0; outputIndex < CONFIG_MIDI_OUTPUT_COUNT; ++outputIndex) {
        resetOutput(outputIndex);
    }
}

void MidiOutputEngine::update(bool forceSendCC) {
    // determine the rate for sending MIDI CC events:
    // 3250 bytes per second
    // 3 bytes per message
    // 16 outputs
    // gives roughly 67 events per second per track
    // be conservative and make this 50 events per second
    bool sendCC = forceSendCC;
    uint32_t ticks = os::ticks();
    if (ticks >= _lastSendCCTicks + os::time::ms(1000 / 50)) {
        sendCC = true;
        _lastSendCCTicks = ticks;
    }
    // MOD Track sources: a changed value goes out at most every 5 ms
    bool sendMod = forceSendCC;
    if (ticks >= _lastSendModTicks + os::time::ms(5)) {
        sendMod = true;
        _lastSendModTicks = ticks;
    }

    for (int outputIndex = 0; outputIndex < CONFIG_MIDI_OUTPUT_COUNT; ++outputIndex) {
        const auto &output = _midiOutput.output(outputIndex);
        auto &outputState = _outputStates[outputIndex];

        // check if event or target has changed
        if (outputState.event != output.event() || outputState.target != output.target()) {
            resetOutput(outputIndex);
            outputState.event = output.event();
            outputState.target = output.target();
        }

        // control source changed: a MOD source sends its next value even if it equals the last one sent
        if (output.isControlChangeEvent() && outputState.controlSource != uint8_t(output.controlSource())) {
            outputState.controlSource = uint8_t(output.controlSource());
            outputState.control = -1;
            outputState.sentControl = -1;
            outputState.clearRequest(OutputState::ControlChange);
        }

        if (!outputState.requests) {
            continue;
        }

        MidiPort port = MidiPort(output.target().port());
        int channel = output.target().channel();

        // send slide requests
        if (outputState.hasRequest(OutputState::Slide)) {
            sendMidi(port, MidiMessage::makeControlChange(channel, 65, outputState.slide ? 127 : 0));
            outputState.clearRequest(OutputState::Slide);
        }

        // send note requests
        if (outputState.hasRequest(OutputState::NoteOn | OutputState::NoteOff)) {
            int note = int(output.noteSource()) <= int(MidiOutput::Output::NoteSource::LastTrack) ?
                outputState.note :
                int(output.noteSource()) - int(MidiOutput::Output::NoteSource::FirstNote);

            // track sources and VEL Track sources: the velocity latched for this note
            int velocity = (int(output.velocitySource()) <= int(MidiOutput::Output::VelocitySource::LastTrack) || output.velTrack() >= 0) ?
                outputState.velocity :
                int(output.velocitySource()) - int(MidiOutput::Output::VelocitySource::FirstVelocity);

            // ignore note on/off if same note is played (tied notes)
            if (outputState.hasRequest(OutputState::NoteOn) && outputState.hasRequest(OutputState::NoteOff) && note == outputState.activeNote) {
                outputState.clearRequest(OutputState::NoteOn | OutputState::NoteOff);
            }

            if (outputState.hasRequest(OutputState::NoteOn) && outputState.activeNote != note) {
                sendMidi(port, MidiMessage::makeNoteOn(channel, note, velocity));
            }

            if (outputState.hasRequest(OutputState::NoteOff) && outputState.activeNote != -1) {
                sendMidi(port, MidiMessage::makeNoteOff(channel, outputState.activeNote));
                outputState.activeNote = -1;
            }

            if (outputState.hasRequest(OutputState::NoteOn) && outputState.activeNote != -1 && outputState.activeNote != note) {
                sendMidi(port, MidiMessage::makeNoteOff(channel, outputState.activeNote));
                outputState.activeNote = -1;
            }

            if (outputState.hasRequest(OutputState::NoteOn)) {
                outputState.activeNote = note;
            }

            outputState.clearRequest(OutputState::NoteOn | OutputState::NoteOff);
        }

        // send control change requests
        int modTrack = output.modTrack();
        if (modTrack >= 0) {
            // MOD Track: the CC number is the track's Midi CC, the output's own CC number is not used
            if (sendMod && outputState.hasRequest(OutputState::ControlChange)) {
                if (outputState.control != outputState.sentControl) {
                    sendMidi(port, MidiMessage::makeControlChange(channel, _project.velMod().midiCc(modTrack), outputState.control));
                    outputState.sentControl = outputState.control;
                }
                outputState.clearRequest(OutputState::ControlChange);
            }
        } else if (sendCC && outputState.hasRequest(OutputState::ControlChange)) {
            sendMidi(port, MidiMessage::makeControlChange(channel, output.controlNumber(), outputState.control));
            outputState.clearRequest(OutputState::ControlChange);
        }
    }
}

void MidiOutputEngine::sendGate(int trackIndex, bool gate) {
    for (int outputIndex = 0; outputIndex < CONFIG_MIDI_OUTPUT_COUNT; ++outputIndex) {
        const auto &output = _midiOutput.output(outputIndex);
        auto &outputState = _outputStates[outputIndex];

        if (output.takesGateFromTrack(trackIndex)) {
            outputState.setRequest(gate ? OutputState::NoteOn : OutputState::NoteOff);
            // VEL Track: the velocity is the VEL curve's value at note on; not a note track: fixed velocity
            int velTrack = output.velTrack();
            if (gate && velTrack >= 0) {
                bool isNoteTrack = _project.track(velTrack).trackMode() == Track::TrackMode::Note;
                outputState.velocity = isNoteTrack ? smoothedVelMod(velTrack, VelModSection::Kind::Vel) : NoVelModVelocity;
            }
        }
    }
}

void MidiOutputEngine::sendVelMod(int trackIndex, int velocity, int mod) {
    if (!VelModSection::hasTrack(trackIndex)) {
        return;
    }

    const int values[] = { clamp(velocity, 1, 127), clamp(mod, 0, 127) };
    bool jump = _velModJump & (1 << trackIndex);
    _velModJump &= ~(1 << trackIndex);

    for (int i = 0; i < int(VelModSection::Kind::Last); ++i) {
        _velModTarget[trackIndex][i] = values[i];
        if (jump || velModSmooth(trackIndex, VelModSection::Kind(i)) == 0) {
            _velModSmoothed[trackIndex][i] = values[i];
        }
    }

    sendModControl(trackIndex);
}

void MidiOutputEngine::updateVelMod(float dt) {
    for (int trackIndex = 0; trackIndex < VelModSection::TrackCount; ++trackIndex) {
        // no values from the curves yet, or not a note track (it has no curves)
        if ((_velModJump & (1 << trackIndex)) || _project.track(trackIndex).trackMode() != Track::TrackMode::Note) {
            continue;
        }
        for (int i = 0; i < int(VelModSection::Kind::Last); ++i) {
            int smooth = velModSmooth(trackIndex, VelModSection::Kind(i));
            float target = _velModTarget[trackIndex][i];
            float &smoothed = _velModSmoothed[trackIndex][i];
            if (smooth > 0 && smoothed != target) {
                smoothed = Slide::applySlide(smoothed, target, smooth, dt);
            }
        }
        sendModControl(trackIndex);
    }
}

int MidiOutputEngine::smoothedVelMod(int trackIndex, VelModSection::Kind kind) const {
    return clamp(int(_velModSmoothed[trackIndex][int(kind)] + 0.5f), VelModSection::lowestValue(kind), 127);
}

int MidiOutputEngine::velModSmooth(int trackIndex, VelModSection::Kind kind) const {
    return _project.velMod().settings(trackIndex, _project.playState().trackState(trackIndex).pattern(), kind).smooth();
}

void MidiOutputEngine::sendModControl(int trackIndex) {
    int mod = smoothedVelMod(trackIndex, VelModSection::Kind::Mod);

    for (int outputIndex = 0; outputIndex < CONFIG_MIDI_OUTPUT_COUNT; ++outputIndex) {
        const auto &output = _midiOutput.output(outputIndex);
        auto &outputState = _outputStates[outputIndex];

        // only changed values are sent (rate limited in update())
        if (output.modTrack() == trackIndex && outputState.controlSource == uint8_t(output.controlSource()) && mod != outputState.control) {
            outputState.control = mod;
            outputState.setRequest(OutputState::ControlChange);
        }
    }
}

void MidiOutputEngine::sendSlide(int trackIndex, bool slide) {
    for (int outputIndex = 0; outputIndex < CONFIG_MIDI_OUTPUT_COUNT; ++outputIndex) {
        const auto &output = _midiOutput.output(outputIndex);
        auto &outputState = _outputStates[outputIndex];

        if (output.takesNoteFromTrack(trackIndex)) {
            if (slide != outputState.slide) {
                outputState.slide = slide;
                outputState.setRequest(OutputState::Slide);
            }
        }
    }
}

void MidiOutputEngine::sendCv(int trackIndex, float cv) {
    for (int outputIndex = 0; outputIndex < CONFIG_MIDI_OUTPUT_COUNT; ++outputIndex) {
        const auto &output = _midiOutput.output(outputIndex);
        auto &outputState = _outputStates[outputIndex];

        if (output.takesNoteFromTrack(trackIndex)) {
            outputState.note = clamp(60 + int(std::floor(cv * 12.f + 0.01f)), 0, 127);
        }

        if (output.takesVelocityFromTrack(trackIndex)) {
            outputState.velocity = clamp(int(std::floor(cv * (127.f / 5.f))), 0, 127);
        }

        if (output.takesControlFromTrack(trackIndex)) {
            int8_t value = clamp(int(std::floor(cv * (127.f / 5.f))), 0, 127);
            if (value != outputState.control) {
                outputState.control = value;
                outputState.setRequest(OutputState::ControlChange);
            }
        }
    }
}

void MidiOutputEngine::sendProgramChange(int channel, int programNumber) {
    auto pgmChangeMessage = MidiMessage::makeProgramChange(channel, programNumber);

    sendMidi(MidiPort::Midi, pgmChangeMessage);
    sendMidi(MidiPort::UsbMidi, pgmChangeMessage);
}

void MidiOutputEngine::sendMalekkoSelectHandshake(int channel) {
    sendMidi(MidiPort::Midi, MidiMessage::makeControlChange(channel, 20, 127));
    sendMidi(MidiPort::Midi, MidiMessage::makeControlChange(channel, 16, 64));
}

void MidiOutputEngine::sendMalekkoSelectReleaseHandshake(int channel) {
    sendMidi(MidiPort::Midi, MidiMessage::makeControlChange(channel, 20, 0));
}

void MidiOutputEngine::sendMalekkoSaveHandshake(int channel) {
    sendMidi(MidiPort::Midi, MidiMessage::makeControlChange(channel, 16, 127));
}

void MidiOutputEngine::resetOutput(int outputIndex) {
    auto &outputState = _outputStates[outputIndex];

    MidiPort port = MidiPort(outputState.target.port());
    int channel = outputState.target.channel();

    if (outputState.activeNote >= 0) {
        sendMidi(port, MidiMessage::makeNoteOff(channel, outputState.activeNote));
    }

    if (outputState.event == MidiOutput::Output::Event::Note) {
        // portamento off
        sendMidi(port, MidiMessage::makeControlChange(channel, 65, 0));
        // all sound off
        sendMidi(port, MidiMessage::makeControlChange(channel, 120, 0));
    }

    outputState.reset();
}

void MidiOutputEngine::sendMidi(MidiPort port, const MidiMessage &message) {
    // MidiMessage::dump(message);
    // always use cable 0
    _engine.sendMidi(port, 0, message);
}
