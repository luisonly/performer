#pragma once

#include "BasePage.h"

#include "ui/PageKeyMap.h"

#include "model/Routing.h"

class TopPage : public BasePage {
public:
    TopPage(PageManager &manager, PageContext &context);

    enum Mode : uint8_t {
        // main modes
        Project         = PageKeyMap::Project,
        Layout          = PageKeyMap::Layout,
        Track           = PageKeyMap::Track,
        Sequence        = PageKeyMap::Sequence,
        SequenceEdit    = PageKeyMap::SequenceEdit,
        Song            = PageKeyMap::Song,
        Routing         = PageKeyMap::Routing,
        MidiOutput      = PageKeyMap::MidiOutput,
        Pattern         = PageKeyMap::Pattern,
        Performer       = PageKeyMap::Performer,
        Overview        = PageKeyMap::Overview,
        Clock           = PageKeyMap::Clock,

        // aux modes
        UserScale       = PageKeyMap::UserScale,
        MuxClock        = PageKeyMap::MuxClock,
        MuxFreeze       = PageKeyMap::MuxFreeze,
        MuxMidi         = PageKeyMap::MuxMidi,
        SdRandom        = PageKeyMap::SdRandom,
        Monitor         = PageKeyMap::Monitor,
        System          = PageKeyMap::System,

        Last,
    };

    void init();

    void editRoute(Routing::Target target, int trackIndex);

    virtual void updateLeds(Leds &leds) override;

    virtual void keyDown(KeyEvent &event) override;
    virtual void keyUp(KeyEvent &event) override;
    virtual void keyPress(KeyPressEvent &event) override;
    virtual void encoder(EncoderEvent &event) override;


    void setMode(Mode mode);
private:



    void setMainPage(Page &page);

    void setSequencePage();
    void setSequenceEditPage();

    Mode _mode;
    Mode _lastMode;

public:
    // note step page view of note tracks 1-4: 0 notes, 1 VEL, 2 MOD (pressing the selected track's button cycles it)
    int velModView() const { return _velModView; }

private:
    bool velModAvailable() const;
    uint8_t _velModView = 0;
};
