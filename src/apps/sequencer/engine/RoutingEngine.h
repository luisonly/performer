#pragma once

#include "Config.h"

#include "MidiPort.h"

#include "model/Model.h"

#include "core/midi/MidiMessage.h"

#include <array>

#include <cstdint>

class Engine;

class RoutingEngine {
public:
    RoutingEngine(Engine &engine, Model &model);

    void update();

    bool receiveMidi(MidiPort port, const MidiMessage &message);

private:
    void updateSources();
    void updateSinks();

    void writeEngineTarget(Routing::Target target, float normalized);

    // mux targets (doc/GATE_FREEZE_SPEC.md, 6)
    int muxClockValue(int routeIndex, const Routing::Route &route);
    bool muxFreeze(int routeIndex, const Routing::Route &route);
    int muxDivValue(int routeIndex, const Routing::Route &route);
    // source of a route in volts: CV sources in their voltage range, other sources 0..1 -> 0..5 V
    float sourceVolts(int routeIndex, const Routing::Route &route) const;

    Engine &_engine;
    Project &_project;
    Routing &_routing;

    std::array<float, CONFIG_ROUTE_COUNT> _sourceValues;

    struct RouteState {
        Routing::Target target = Routing::Target::None;
        uint8_t tracks = 0;
        // mux clock: clock value in use (hysteresis), 0 = none yet; mux div: mux div in use
        uint8_t muxClockValue = 0;
        // mux freeze: above the threshold (hysteresis)
        bool muxFreezeHigh = false;
    };

    // hysteresis of the mux targets: a mux clock value changes only when the rate moves by more than
    // MuxClockHysteresis of the route's rate range, mux freeze turns off below threshold - MuxFreezeHysteresis
    static constexpr float MuxClockHysteresis = 0.01f;
    // mux div: the value changes once the cv is this far past the middle between two values (in mux div units)
    static constexpr float MuxDivHysteresis = 0.15f;
    static constexpr float MuxFreezeHysteresis = 0.1f;

    std::array<RouteState, CONFIG_ROUTE_COUNT> _routeStates;

    uint8_t _lastPlayToggleActive = false;
    uint8_t _lastRecordToggleActive = false;
};
