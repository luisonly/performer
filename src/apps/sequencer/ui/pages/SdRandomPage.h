#pragma once

#include "BasePage.h"

#include "core/utils/StringBuilder.h"

#include <cstdint>

// SD Random (doc/SD_RANDOM_SPEC.md), page + S7: randomizes the selected tracks at once (see engine/generators/SdRandom.h).
// T1-T8 toggle the selection (tracks of the wrong type can't be selected), F1 ALL, F2 NONE, F3 OPTIONS (what is
// randomized on each track, SdRandomOptionsPage), F4 REVERT, F5 GO. GO asks for confirmation (encoder press = yes).
// REVERT brings the tracks of the last GO back as they were before it (kept in the unused snapshot slot).
// The selection is kept while the unit is on, not saved; nothing is selected after power on.
class SdRandomPage : public BasePage {
public:
    SdRandomPage(PageManager &manager, PageContext &context);

    virtual void enter() override;
    virtual void exit() override;

    virtual void draw(Canvas &canvas) override;
    virtual void updateLeds(Leds &leds) override;

    virtual void keyPress(KeyPressEvent &event) override;

private:
    uint8_t selectedTracks() const;
    void go();
    void revert();
    bool describe(uint8_t tracks);

    uint8_t _selected = 0;      // bit n = track n + 1
    FixedStringBuilder<128> _confirmText;   // the confirmation page keeps a pointer to the text
};
