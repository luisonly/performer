#pragma once

#include "BasePage.h"

#include "ui/StepSelection.h"
#include "ui/model/MuxSequenceListModel.h"

#include "model/MuxSection.h"

// Edit page for one of the mux section's sequences (see doc/mux section spec.md, section 7).
// - Clock: step buttons select steps, the encoder edits the clock value (1-96, shift jumps between musical values)
// - Freeze: tapping a step button toggles it on/off (on release); holding steps and turning the encoder
//   edits the shown layer instead, shift + steps selects steps to edit together. Layers (F1-F4,
//   doc/STUTTER_LOOP_SPEC.md, 4): FREEZE (encoder: probability), LOOP 1-8, REPEATS 1-16 / inf, PROB
// Both: 64 steps in sections of 16 (left/right), playing step shown, settings via quick edit (page + steps 9-13);
// clock speed page: page + step 14 edits the mux section's reset measure (per project), page + step 15 freeze mux clk.
// Both: holding the encoder (no step button held, transport running) forces freeze while held (manual freeze).
// Edits the mux sequences of the selected (edit) pattern; the mux section plays track 1's pattern.
class MuxSequenceEditPage : public BasePage {
public:
    enum class Kind {
        Clock,
        Freeze,
    };

    MuxSequenceEditPage(PageManager &manager, PageContext &context, Kind kind);

    virtual void enter() override;
    virtual void exit() override;

    virtual void draw(Canvas &canvas) override;
    virtual void updateLeds(Leds &leds) override;

    virtual void keyDown(KeyEvent &event) override;
    virtual void keyUp(KeyEvent &event) override;
    virtual void keyPress(KeyPressEvent &event) override;
    virtual void encoder(EncoderEvent &event) override;

private:
    static const int StepCount = 16;
    static const int SectionCount = CONFIG_STEP_COUNT / StepCount;

    int stepOffset() const { return _section * StepCount; }

    int editPattern() const { return _project.selectedPatternIndex(); }

    MuxSequence &sequence();
    const MuxSequence &sequence() const;
    MuxClockSequence &clockSequence() { return _project.muxSection().clockSequence(editPattern()); }
    const MuxClockSequence &clockSequence() const { return _project.muxSection().clockSequence(editPattern()); }
    MuxFreezeSequence &freezeSequence() { return _project.muxSection().freezeSequence(editPattern()); }
    const MuxFreezeSequence &freezeSequence() const { return _project.muxSection().freezeSequence(editPattern()); }

    // step currently played by the mux engine in the edited pattern, -1 if none
    int playingStep() const;

    void drawClockSteps(Canvas &canvas, int playing);
    void drawFreezeSteps(Canvas &canvas, int playing);

    void contextShow(bool doubleClick = false);
    void contextAction(int index);

    void quickEdit(int index);

    // freeze page layers
    enum class Layer : uint8_t {
        Freeze,
        Loop,
        Repeats,
        Probability,
        Last
    };
    void editFreezeLayer(int stepIndex, int value);
    void printFreezeLayer(StringBuilder &str, int stepIndex) const;

    Kind _kind;
    Layer _layer = Layer::Freeze;
    int _section = 0;

    MuxSequenceListModel _listModel;
    StepSelection<CONFIG_STEP_COUNT> _stepSelection;
    // freeze: steps pressed without shift, toggled on release unless the encoder edited their probability
    std::bitset<CONFIG_STEP_COUNT> _pendingToggle;

    // manual freeze (doc/MANUAL_FREEZE_SPEC.md): held encoder, no step button held, transport running
    bool anyStepKeyHeld() const;
    void releaseManualFreeze();
    bool _manualFreezeHeld = false;
};
