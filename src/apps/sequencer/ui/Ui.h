#pragma once

#include "Config.h"
#include "MessageManager.h"
#include "Page.h"
#include "PageManager.h"
#include "Key.h"
#include "KeyPressEventTracker.h"
#include "Leds.h"
#include "ControllerManager.h"

#include "pages/Pages.h"

#include "drivers/ButtonLedMatrix.h"
#include "drivers/Encoder.h"
#include "drivers/Lcd.h"

#include "core/gfx/FrameBuffer.h"
#include "core/gfx/Canvas.h"
#include "core/utils/RingBuffer.h"
#include "core/midi/MidiMessage.h"

#include "engine/Engine.h"

#include "model/Model.h"
#include "Screensaver.h"

class Key;

class Ui {
public:
    Ui(Model &model, Engine &engine, Lcd &lcd, ButtonLedMatrix &blm, Encoder &encoder, Settings &settings);

    void init();
    void update();

    void showAssert(const char *filename, int line, const char *msg);

    // read access for tests
    const Page *topPage() const { return _pageManager.top(); }
    Pages &pages() { return _pages; }

private:
    void handleKeys();
    // live stutter (doc/STUTTER_LOOP_SPEC.md, 3): Shift + Page + T1-T8 loops the last 1-8 steps while T is held.
    // Returns true if the key event was taken (not passed to the pages).
    // Beat repeat (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 7.3): the same with S1-S8, CLK OUT keeps running.
    bool handleLiveLoopKey(Key key, bool isDown);
    void drawLiveLoop();
    void handleEncoder();
    void handleMidi();

    Model &_model;
    Engine &_engine;

    Lcd &_lcd;
    ButtonLedMatrix &_blm;
    Encoder &_encoder;

    struct ReceiveMidiEvent {
        MidiPort port;
        uint8_t cable;
        MidiMessage message;
    };
    RingBuffer<ReceiveMidiEvent, 16> _receiveMidiEvents;

    uint8_t _frameBufferData[CONFIG_LCD_WIDTH * CONFIG_LCD_HEIGHT];
    FrameBuffer8bit _frameBuffer;
    Canvas _canvas;
    uint32_t _lastFrameBufferUpdateTicks;

    KeyState _pageKeyState;
    KeyState _globalKeyState;
    KeyPressEventTracker _keyPressEventTracker;
    struct LiveLoopKeys {
        uint8_t held = 0;       // buttons held
        int8_t current = -1;    // the one setting the loop length
    };
    LiveLoopKeys _stutterKeys;  // T1-T8
    LiveLoopKeys _repeatKeys;   // S1-S8
    Leds _leds;

    MessageManager _messageManager;

    PageManager _pageManager;
    PageContext _pageContext;
    Pages _pages;

    ControllerManager _controllerManager;
    uint32_t _lastControllerUpdateTicks;

    Screensaver _screensaver;
};
