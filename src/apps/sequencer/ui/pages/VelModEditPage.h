#pragma once

#include "BasePage.h"

#include "ui/StepSelection.h"

#include "model/VelModSection.h"

#include "engine/generators/SequenceBuilder.h"

#include "core/utils/Container.h"

// Step editor of the VEL / MOD curves of note tracks 1-4 (doc/NOTE_RANGE_RANDOM_VEL_MOD_SPEC.md part 2).
// Reached from the note step page by pressing the selected track's button again (Note -> VEL -> MOD -> Note).
// Works like the curve track step page: F1 shape, F2 min, F3 max, values shown as MIDI values.
class VelModEditPage : public BasePage {
public:
    VelModEditPage(PageManager &manager, PageContext &context);

    VelModSection::Kind kind() const { return _kind; }
    void setKind(VelModSection::Kind kind) { _kind = kind; }

    virtual void enter() override;
    virtual void exit() override;

    virtual void draw(Canvas &canvas) override;
    virtual void updateLeds(Leds &leds) override;

    virtual void keyDown(KeyEvent &event) override;
    virtual void keyUp(KeyEvent &event) override;
    virtual void keyPress(KeyPressEvent &event) override;
    virtual void encoder(EncoderEvent &event) override;

    enum class Layer : uint8_t {
        Shape,
        Min,
        Max,
        Last
    };

private:
    static const int StepCount = 16;

    VelModSection::Sequence &sequence();
    int stepOffset() const { return _project.selectedNoteSequence().section() * StepCount; }

    void drawDetail(Canvas &canvas, const VelModSection::Step &step);

    void contextShow(bool doubleClick = false);
    void contextAction(int index);
    bool contextActionEnabled(int index) const;

    void initSequence();
    void copySequence();
    void pasteSequence();
    void generateSequence();

    VelModSection::Kind _kind = VelModSection::Kind::Vel;
    Layer _layer = Layer::Shape;

    bool _showDetail = false;
    uint32_t _showDetailTicks = 0;

    StepSelection<CONFIG_STEP_COUNT> _stepSelection;

    Container<VelModSequenceBuilder> _builderContainer;
};
