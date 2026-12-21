#include "RoutingEngine.h"

#include "Engine.h"
#include "MidiUtils.h"

#include <cmath>

// for allowing direct mapping
static_assert(int(MidiPort::Midi) == int(Types::MidiPort::Midi), "invalid mapping");
static_assert(int(MidiPort::UsbMidi) == int(Types::MidiPort::UsbMidi), "invalid mapping");

RoutingEngine::RoutingEngine(Engine &engine, Model &model) :
    _engine(engine),
    _project(model.project()),
    _routing(model.project().routing())
{}

void RoutingEngine::update() {
    updateSources();
    updateSinks();
}

bool RoutingEngine::receiveMidi(MidiPort port, const MidiMessage &message) {
    bool consumed = false;

    for (int routeIndex = 0; routeIndex < CONFIG_ROUTE_COUNT; ++routeIndex) {
        const auto &route = _routing.route(routeIndex);
        if (route.active() &&
            route.source() == Routing::Source::Midi &&
            MidiUtils::matchSource(port, message, route.midiSource().source())
        ) {
            const auto &midiSource = route.midiSource();
            auto &sourceValue = _sourceValues[routeIndex];
            switch (midiSource.event()) {
            case Routing::MidiSource::Event::ControlAbsolute:
                if (message.controlNumber() == midiSource.controlNumber()) {
                    sourceValue = message.controlValue() * (1.f / 127.f);
                    consumed = true;
                }
                break;
            case Routing::MidiSource::Event::ControlRelative:
                if (message.controlNumber() == midiSource.controlNumber()) {
                    int value = message.controlValue();
                    value = value >= 64 ? 64 - value : value;
                    sourceValue = clamp(sourceValue + value * (1.f / 127.f), 0.f, 1.f);
                    consumed = true;
                }
                break;
            case Routing::MidiSource::Event::PitchBend:
                if (message.isPitchBend()) {
                    sourceValue = (message.pitchBend() + 0x2000) * (1.f / 16383.f);
                    consumed = true;
                }
                break;
            case Routing::MidiSource::Event::NoteMomentary:
                if (message.isNoteOn() && message.note() == midiSource.note()) {
                    sourceValue = 1.f;
                    consumed = true;
                } else if (message.isNoteOff() && message.note() == midiSource.note()) {
                    sourceValue = 0.f;
                    consumed = true;
                }
                break;
            case Routing::MidiSource::Event::NoteToggle:
                if (message.isNoteOn() && message.note() == midiSource.note()) {
                    sourceValue = sourceValue < 0.5f ? 1.f : 0.f;
                    consumed = true;
                }
                break;
            case Routing::MidiSource::Event::NoteVelocity:
                if (message.isNoteOn() && message.note() == midiSource.note()) {
                    sourceValue = message.velocity() * (1.f / 127.f);
                    consumed = true;
                }
                break;
            case Routing::MidiSource::Event::NoteRange:
                if (message.isNoteOn() && message.note() >= midiSource.note() && message.note() < midiSource.note() + midiSource.noteRange()) {
                    sourceValue = (message.note() - midiSource.note()) / float(midiSource.noteRange() - 1);
                    consumed = true;
                }
                break;
            case Routing::MidiSource::Event::Last:
                break;
            }
        }
    }

    return consumed;
}

void RoutingEngine::updateSources() {
    for (int routeIndex = 0; routeIndex < CONFIG_ROUTE_COUNT; ++routeIndex) {
        const auto &route = _routing.route(routeIndex);
        if (route.active()) {
            auto &sourceValue = _sourceValues[routeIndex];
            switch (route.source()) {
            case Routing::Source::None:
                sourceValue = 0.f;
                break;
            case Routing::Source::CvIn1:
            case Routing::Source::CvIn2:
            case Routing::Source::CvIn3:
            case Routing::Source::CvIn4: {
                const auto &range = Types::voltageRangeInfo(route.cvSource().range());
                int index = int(route.source()) - int(Routing::Source::CvIn1);
                sourceValue = range.normalize(_engine.cvInput().channel(index));
                break;
            }
            case Routing::Source::CvOut1:
            case Routing::Source::CvOut2:
            case Routing::Source::CvOut3:
            case Routing::Source::CvOut4:
            case Routing::Source::CvOut5:
            case Routing::Source::CvOut6:
            case Routing::Source::CvOut7:
            case Routing::Source::CvOut8: {
                const auto &range = Types::voltageRangeInfo(route.cvSource().range());
                int index = int(route.source()) - int(Routing::Source::CvOut1);
                sourceValue = range.normalize(_engine.cvOutput().channel(index));
                break;
            }
            case Routing::Source::Midi:
                // handled in receiveMidi
                break;
            case Routing::Source::Last:
                break;
            }
        }
    }
}

void RoutingEngine::updateSinks() {
    // mux targets: the lowest numbered mux clock route wins, mux freeze routes are or-ed
    int muxClock = 0;
    bool muxFreeze = false;

    for (int routeIndex = 0; routeIndex < CONFIG_ROUTE_COUNT; ++routeIndex) {
        const auto &route = _routing.route(routeIndex);
        auto &routeState = _routeStates[routeIndex];

        bool routeChanged = route.target() != routeState.target || route.tracks() != routeState.tracks;

        if (routeChanged) {
            routeState.muxClockValue = 0;
            routeState.muxFreezeHigh = false;
        }

        if (routeChanged) {
            // disable previous routing
            Routing::setRouted(routeState.target, routeState.tracks, false);
            // reset last state for play/record toggle
            if (routeState.target == Routing::Target::PlayToggle) {
                _lastPlayToggleActive = false;
            }
            if (routeState.target == Routing::Target::RecordToggle) {
                _lastRecordToggleActive = false;
            }
        }

        if (route.active()) {
            auto target = route.target();
            float value = route.min() + _sourceValues[routeIndex] * (route.max() - route.min());
            if (target == Routing::Target::MuxClock) {
                int clockValue = muxClockValue(routeIndex, route);
                if (muxClock == 0) {
                    muxClock = clockValue;
                }
            } else if (target == Routing::Target::MuxFreeze) {
                muxFreeze |= this->muxFreeze(routeIndex, route);
            } else if (target == Routing::Target::MuxDiv) {
                // the selected tracks' mux div, stored value kept (overlapping routes are rejected by the routing page)
                int muxDiv = muxDivValue(routeIndex, route);
                for (int trackIndex = 0; trackIndex < CONFIG_TRACK_COUNT; ++trackIndex) {
                    if (route.tracks() & (1 << trackIndex)) {
                        _project.track(trackIndex).setMuxDiv(muxDiv, true);
                    }
                }
            } else if (Routing::isEngineTarget(target)) {
                writeEngineTarget(target, value);
            } else {
                _routing.writeTarget(target, route.tracks(), value);
            }
        }

        if (routeChanged) {
            // enable new routing
            Routing::setRouted(route.target(), route.tracks(), true);
            // save state
            routeState.target = route.target();
            routeState.tracks = route.tracks();
        }
    }

    _engine.muxEngine().setRouteOverrides(muxClock, muxFreeze);
}

int RoutingEngine::muxClockValue(int routeIndex, const Routing::Route &route) {
    auto &routeState = _routeStates[routeIndex];

    // linear in rate between slowest (min) and fastest (max), rounded to the nearest clock value
    float minRate = Routing::muxClockRate(route.min());
    float maxRate = Routing::muxClockRate(route.max());
    float rate = minRate + _sourceValues[routeIndex] * (maxRate - minRate);

    auto valueForRate = [] (float rate) {
        rate = std::max(1.f, rate);
        return clamp(int(std::round(MuxClockSequence::MaxValue / rate)), MuxClockSequence::MinValue, MuxClockSequence::MaxValue);
    };

    // keep the current value while it is still a valid rounding within the hysteresis band
    float band = MuxClockHysteresis * std::abs(maxRate - minRate);
    int current = routeState.muxClockValue;
    if (current > 0 && valueForRate(rate + band) <= current && current <= valueForRate(rate - band)) {
        return current;
    }
    routeState.muxClockValue = valueForRate(rate);
    return routeState.muxClockValue;
}

int RoutingEngine::muxDivValue(int routeIndex, const Routing::Route &route) {
    auto &routeState = _routeStates[routeIndex];

    // linear between min and max (min may be above max), rounded, with hysteresis
    float min = Routing::muxDivValue(route.min());
    float max = Routing::muxDivValue(route.max());
    float value = min + _sourceValues[routeIndex] * (max - min);
    int current = routeState.muxClockValue;
    if (current > 0 && std::abs(value - current) <= 0.5f + MuxDivHysteresis) {
        return current;
    }
    routeState.muxClockValue = clamp(int(std::round(value)), Track::MuxDivMin, Track::MuxDivMax);
    return routeState.muxClockValue;
}

bool RoutingEngine::muxFreeze(int routeIndex, const Routing::Route &route) {
    auto &routeState = _routeStates[routeIndex];
    float volts = sourceVolts(routeIndex, route);
    float threshold = Routing::muxFreezeThreshold(route.min());
    if (routeState.muxFreezeHigh) {
        routeState.muxFreezeHigh = volts >= threshold - MuxFreezeHysteresis;
    } else {
        routeState.muxFreezeHigh = volts > threshold;
    }
    return routeState.muxFreezeHigh;
}

float RoutingEngine::sourceVolts(int routeIndex, const Routing::Route &route) const {
    float value = _sourceValues[routeIndex];
    if (Routing::isCvSource(route.source())) {
        return Types::voltageRangeInfo(route.cvSource().range()).denormalize(value);
    }
    return value * 5.f;
}

void RoutingEngine::writeEngineTarget(Routing::Target target, float normalized) {
    bool active = normalized > 0.5f;

    switch (target) {
    case Routing::Target::Play:
        if (active != _engine.clockRunning()) {
            _engine.togglePlay();
        }
        break;
    case Routing::Target::PlayToggle:
        if (active != _lastPlayToggleActive) {
            if (active) {
                _engine.togglePlay();
            }
            _lastPlayToggleActive = active;
        }
        break;
    case Routing::Target::Record:
        if (active != _engine.recording()) {
            _engine.toggleRecording();
        }
        break;
    case Routing::Target::RecordToggle:
        if (active != _lastRecordToggleActive) {
            if (active) {
                _engine.toggleRecording();
            }
            _lastRecordToggleActive = active;
        }
        break;
    case Routing::Target::TapTempo:
        {
            static bool lastActive = false;
            if (active != lastActive) {
                if (active) {
                    _engine.tapTempoTap();
                }
                lastActive = active;
            }
        }
        break;
    default:
        break;
    }
}
