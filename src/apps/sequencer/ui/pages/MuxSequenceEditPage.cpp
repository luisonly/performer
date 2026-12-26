#include "MuxSequenceEditPage.h"

#include "Pages.h"

#include "ui/LedPainter.h"
#include "ui/painters/SequencePainter.h"
#include "ui/painters/WindowPainter.h"

#include "core/utils/StringBuilder.h"

#include "os/os.h"

#include <cmath>

enum class ContextAction {
    Init,
    Last
};

static const ContextMenuModel::Item contextMenuItems[] = {
    { "INIT" },
};

// quick edit: page + steps 9-16 (clock speed page only: S14 the mux section's own reset measure, S15 freeze mux clk,
// S16 reset on pattern change; freeze page: S14 freeze clk out, S15 freeze return)
static const MuxSequenceListModel::Item quickEditItems[8] = {
    MuxSequenceListModel::Item::FirstStep,
    MuxSequenceListModel::Item::LastStep,
    MuxSequenceListModel::Item::RunMode,
    MuxSequenceListModel::Item::Divisor,
    MuxSequenceListModel::Item::ResetMeasure,
    MuxSequenceListModel::Item::MuxResetMeasure,
    MuxSequenceListModel::Item::FreezeMuxClk,
    MuxSequenceListModel::Item::ResetOnPatternChange
};

static MuxSequenceListModel::Item quickEditItem(MuxSequenceEditPage::Kind kind, int index) {
    auto item = quickEditItems[index];
    if (kind == MuxSequenceEditPage::Kind::Freeze) {
        switch (item) {
        case MuxSequenceListModel::Item::MuxResetMeasure:       return MuxSequenceListModel::Item::FreezeClockOut;
        case MuxSequenceListModel::Item::FreezeMuxClk:          return MuxSequenceListModel::Item::FreezeReturn;
        case MuxSequenceListModel::Item::ResetOnPatternChange:  return MuxSequenceListModel::Item::Last;
        default:                                                break;
        }
    }
    return item;
}

// layout
static const int LoopY = 16;
static const int IndexY = 18;
static const int ValueY = 28;
static const int BarY = 32;
static const int BarHeight = 14;
static const int PlayingY = 49;

MuxSequenceEditPage::MuxSequenceEditPage(PageManager &manager, PageContext &context, Kind kind) :
    BasePage(manager, context),
    _kind(kind)
{
    _stepSelection.setStepCompare([this] (int a, int b) {
        if (_kind == Kind::Clock) {
            return clockSequence().step(a) == clockSequence().step(b);
        }
        return freezeSequence().step(a) == freezeSequence().step(b) &&
            freezeSequence().probability(a) == freezeSequence().probability(b);
    });
}

MuxSequence &MuxSequenceEditPage::sequence() {
    if (_kind == Kind::Clock) {
        return clockSequence();
    }
    return freezeSequence();
}

const MuxSequence &MuxSequenceEditPage::sequence() const {
    if (_kind == Kind::Clock) {
        return clockSequence();
    }
    return freezeSequence();
}

int MuxSequenceEditPage::playingStep() const {
    const auto &muxEngine = _engine.muxEngine();
    if (!_engine.state().running() || muxEngine.pattern() != editPattern()) {
        return -1;
    }
    return _kind == Kind::Clock ? muxEngine.clockStep() : muxEngine.freezeStep();
}

void MuxSequenceEditPage::enter() {
    _stepSelection.clear();
    _pendingToggle.reset();
}

void MuxSequenceEditPage::exit() {
    // switching page while holding the encoder ends manual freeze
    releaseManualFreeze();
}

bool MuxSequenceEditPage::anyStepKeyHeld() const {
    for (int i = 0; i < StepCount; ++i) {
        if (globalKeyState()[Key::Step0 + i]) {
            return true;
        }
    }
    return false;
}

void MuxSequenceEditPage::releaseManualFreeze() {
    if (_manualFreezeHeld) {
        _manualFreezeHeld = false;
        _engine.muxEngine().setManualFreeze(false);
    }
}

void MuxSequenceEditPage::draw(Canvas &canvas) {
    WindowPainter::clear(canvas);
    WindowPainter::drawHeader(canvas, _model, _engine, _kind == Kind::Clock ? "MUX CLOCK" : "MUX FREEZE");

    // short status next to the mode name: value of the selected step, or a hint when the edited
    // pattern is not the one the mux section plays (it follows track 1's pattern)
    FixedStringBuilder<16> str;
    if (_kind == Kind::Clock && _stepSelection.any()) {
        MuxClockSequence::printValue(str, clockSequence().step(_stepSelection.first()));
        if (_stepSelection.count() > 1) {
            str("*");
        }
    } else if (_kind == Kind::Freeze && _stepSelection.any()) {
        printFreezeLayer(str, _stepSelection.first());
        if (_stepSelection.count() > 1) {
            str("*");
        }
    } else if (_kind == Kind::Clock && _engine.muxEngine().routeClockValue() > 0 && !_engine.muxEngine().remote()) {
        // a Mux Clock route drives the rate
        str("CV ");
        MuxClockSequence::printValue(str, _engine.muxEngine().routeClockValue());
    } else if (_kind == Kind::Freeze && _engine.muxEngine().routeFreeze() && !_engine.muxEngine().remote()) {
        str("CV FREEZE");
    } else if (_engine.muxEngine().pattern() != editPattern()) {
        str("EDIT P%d", editPattern() + 1);
    }
    if (_manualFreezeHeld) {
        // manual freeze: inverted FREEZE in the header, takes priority over the status
        canvas.setFont(Font::Tiny);
        canvas.setBlendMode(BlendMode::Set);
        int w = canvas.textWidth("FREEZE");
        canvas.setColor(Color::Bright);
        canvas.fillRect(127, 0, w + 6, 9);
        canvas.setColor(Color::None);
        canvas.drawText(130, 8 - 2, "FREEZE");
    } else {
        WindowPainter::drawActiveFunction(canvas, str);
    }
    if (_kind == Kind::Freeze) {
        static const char *functionNames[] = { "FREEZE", "LOOP", "REPEATS", "PROB", nullptr };
        WindowPainter::drawFooter(canvas, functionNames, pageKeyState(), int(_layer));
    } else {
        WindowPainter::drawFooter(canvas);
    }

    const auto &seq = sequence();
    const int stepWidth = Width / StepCount;
    const int stepOffset = this->stepOffset();
    const int playing = playingStep();

    // loop points
    canvas.setBlendMode(BlendMode::Set);
    canvas.setColor(Color::Bright);
    if (seq.firstStep() >= stepOffset && seq.firstStep() < stepOffset + StepCount) {
        SequencePainter::drawLoopStart(canvas, (seq.firstStep() - stepOffset) * stepWidth + 1, LoopY, stepWidth - 2);
    }
    if (seq.lastStep() >= stepOffset && seq.lastStep() < stepOffset + StepCount) {
        SequencePainter::drawLoopEnd(canvas, (seq.lastStep() - stepOffset) * stepWidth + 1, LoopY, stepWidth - 2);
    }

    for (int i = 0; i < StepCount; ++i) {
        int stepIndex = stepOffset + i;
        int x = i * stepWidth;

        // loop
        if (stepIndex > seq.firstStep() && stepIndex <= seq.lastStep()) {
            canvas.setColor(Color::Bright);
            canvas.point(x, LoopY);
        }

        // step index
        canvas.setColor(_stepSelection[stepIndex] ? Color::Bright : Color::Medium);
        FixedStringBuilder<8> indexStr("%d", stepIndex + 1);
        canvas.drawText(x + (stepWidth - canvas.textWidth(indexStr) + 1) / 2, IndexY, indexStr);

        // playing step; on the freeze page a frozen playing step (any freeze source) gets a taller marker
        // and an outline, so an override (cv route, manual freeze) shows even on an off step
        if (stepIndex == playing) {
            canvas.setColor(Color::Bright);
            if (_kind == Kind::Freeze && _engine.muxEngine().frozen()) {
                canvas.fillRect(x + 1, PlayingY - 1, stepWidth - 2, 4);
                canvas.drawRect(x + 1, BarY - 8, stepWidth - 2, BarHeight + 10);
            } else {
                canvas.fillRect(x + 2, PlayingY, stepWidth - 4, 2);
            }
        }
    }

    if (_kind == Kind::Clock) {
        drawClockSteps(canvas, playing);
    } else {
        drawFreezeSteps(canvas, playing);
    }
}

void MuxSequenceEditPage::drawClockSteps(Canvas &canvas, int playing) {
    const auto &seq = clockSequence();
    const int stepWidth = Width / StepCount;
    const float maxLog = std::log2(float(MuxClockSequence::MaxValue));

    for (int i = 0; i < StepCount; ++i) {
        int stepIndex = stepOffset() + i;
        int value = seq.step(stepIndex);
        int x = i * stepWidth;
        bool inLoop = stepIndex >= seq.firstStep() && stepIndex <= seq.lastStep();

        // value
        canvas.setColor(inLoop ? Color::Bright : Color::Medium);
        FixedStringBuilder<8> str("%d", value);
        canvas.drawText(x + (stepWidth - canvas.textWidth(str) + 1) / 2, ValueY, str);

        // bar, logarithmic so that 1/16 .. 1/1 are all visible
        int h = std::max(1, int(std::round(BarHeight * std::log2(float(value)) / maxLog)));
        canvas.setColor(stepIndex == playing ? Color::Bright : (inLoop ? Color::Medium : Color::Low));
        canvas.fillRect(x + 4, BarY + BarHeight - h, stepWidth - 8, h);
    }
}

void MuxSequenceEditPage::drawFreezeSteps(Canvas &canvas, int playing) {
    const auto &seq = freezeSequence();
    const int stepWidth = Width / StepCount;

    if (_layer != Layer::Freeze) {
        // value layers: a box per step (on steps bright); loop / repeats: the value inside (repeats infinite: -),
        // prob: filled up to the probability on every step
        const int h = BarHeight + 6;
        canvas.setFont(Font::Tiny);
        for (int i = 0; i < StepCount; ++i) {
            int stepIndex = stepOffset() + i;
            int x = i * stepWidth;
            bool inLoop = stepIndex >= seq.firstStep() && stepIndex <= seq.lastStep();
            bool on = seq.step(stepIndex);
            canvas.setColor(on ? Color::Bright : (inLoop ? Color::Medium : Color::Low));
            canvas.drawRect(x + 2, BarY - 6, stepWidth - 4, h);
            if (_layer == Layer::Probability) {
                int level = std::max(1, (h * (seq.probability(stepIndex) + 1)) / MuxFreezeSequence::Probability::Range);
                canvas.fillRect(x + 2, BarY - 6 + h - level, stepWidth - 4, level);
                continue;
            }
            FixedStringBuilder<8> str;
            if (_layer == Layer::Loop) {
                str("%d", seq.loop(stepIndex));
            } else if (seq.repeats(stepIndex) == MuxFreezeSequence::RepeatsInfinite) {
                str("-");
            } else {
                str("%d", seq.repeats(stepIndex));
            }
            canvas.drawText(x + (stepWidth - canvas.textWidth(str) + 1) / 2, BarY + 6, str);
        }
        return;
    }

    for (int i = 0; i < StepCount; ++i) {
        int stepIndex = stepOffset() + i;
        int x = i * stepWidth;
        bool inLoop = stepIndex >= seq.firstStep() && stepIndex <= seq.lastStep();

        // probability: an on step is filled up to its probability (full at 100%),
        // an off step below 100% shows its level as a line
        const int h = BarHeight + 6;
        int probability = seq.probability(stepIndex);
        int level = std::max(1, (h * (probability + 1)) / MuxFreezeSequence::Probability::Range);
        if (seq.step(stepIndex)) {
            canvas.setColor(stepIndex == playing ? Color::Bright : (inLoop ? Color::Bright : Color::Medium));
            if (probability < MuxFreezeSequence::Probability::Max) {
                canvas.drawRect(x + 3, BarY - 6, stepWidth - 6, h);
            }
            canvas.fillRect(x + 3, BarY - 6 + h - level, stepWidth - 6, level);
        } else {
            canvas.setColor(inLoop ? Color::Medium : Color::Low);
            canvas.drawRect(x + 3, BarY - 6, stepWidth - 6, h);
            if (probability < MuxFreezeSequence::Probability::Max) {
                canvas.hline(x + 3, BarY - 6 + h - level, stepWidth - 6);
            }
        }
    }
}

void MuxSequenceEditPage::updateLeds(Leds &leds) {
    // manual freeze can never stay on: it ends when the encoder is up (release seen by another page),
    // another page is on top (settings, context menu) or the transport stopped
    if (_manualFreezeHeld &&
        (!globalKeyState()[Key::Encoder] || _manager.top() != this || !_engine.state().running())) {
        releaseManualFreeze();
    }

    const int playing = playingStep();
    const auto &seq = sequence();

    for (int i = 0; i < StepCount; ++i) {
        int stepIndex = stepOffset() + i;
        bool red = stepIndex == playing || _stepSelection[stepIndex];
        bool green;
        if (_kind == Kind::Clock) {
            green = stepIndex != playing && (_stepSelection[stepIndex] || (stepIndex >= seq.firstStep() && stepIndex <= seq.lastStep()));
        } else {
            // on steps below 100% blink
            bool blink = (os::ticks() / os::time::ms(150)) % 2;
            green = stepIndex != playing && freezeSequence().step(stepIndex) &&
                (freezeSequence().probability(stepIndex) == MuxFreezeSequence::Probability::Max || blink);
        }
        leds.set(MatrixMap::fromStep(i), red, green);
    }

    LedPainter::drawSelectedSequenceSection(leds, _section);

    // show quick edit keys
    if (globalKeyState()[Key::Page] && !globalKeyState()[Key::Shift]) {
        for (int i = 0; i < 8; ++i) {
            int index = MatrixMap::fromStep(i + 8);
            leds.unmask(index);
            leds.set(index, false, quickEditItem(_kind, i) != MuxSequenceListModel::Item::Last);
            leds.mask(index);
        }
    }
}

void MuxSequenceEditPage::keyDown(KeyEvent &event) {
    const auto &key = event.key();
    // manual freeze: encoder held with no step button held, while the transport runs (stopped: ignored)
    if (key.isEncoder() && !key.pageModifier()) {
        if (_engine.state().running() && !anyStepKeyHeld()) {
            _manualFreezeHeld = true;
            _engine.muxEngine().setManualFreeze(true);
        }
        event.consume();
        return;
    }
    if (_kind == Kind::Freeze && key.isStep() && !key.pageModifier() && !key.shiftModifier()) {
        _pendingToggle.set(stepOffset() + key.step());
    }
    _stepSelection.keyDown(event, stepOffset());
}

void MuxSequenceEditPage::keyUp(KeyEvent &event) {
    const auto &key = event.key();
    if (key.isEncoder()) {
        releaseManualFreeze();
        event.consume();
        return;
    }
    if (_kind == Kind::Freeze && key.isStep()) {
        int stepIndex = stepOffset() + key.step();
        if (_pendingToggle[stepIndex]) {
            _pendingToggle.reset(stepIndex);
            freezeSequence().toggleStep(stepIndex);
        }
    }
    _stepSelection.keyUp(event, stepOffset());
}

void MuxSequenceEditPage::keyPress(KeyPressEvent &event) {
    const auto &key = event.key();

    if (key.isContextMenu()) {
        contextShow();
        event.consume();
        return;
    }

    if (key.pageModifier() && event.count() == 2) {
        contextShow(true);
        event.consume();
        return;
    }

    if (key.isQuickEdit()) {
        quickEdit(key.quickEdit());
        event.consume();
        return;
    }

    if (key.pageModifier()) {
        return;
    }

    // freeze steps toggle on release (keyUp), so holding a step can edit its probability instead
    _stepSelection.keyPress(event, stepOffset());
    if (_kind == Kind::Freeze && key.isStep()) {
        event.consume();
    }

    if (_kind == Kind::Freeze && key.isFunction() && key.function() < int(Layer::Last)) {
        _layer = Layer(key.function());
        event.consume();
        return;
    }

    if (key.isLeft()) {
        _section = std::max(0, _section - 1);
        event.consume();
    }
    if (key.isRight()) {
        _section = std::min(SectionCount - 1, _section + 1);
        event.consume();
    }
}

void MuxSequenceEditPage::encoder(EncoderEvent &event) {
    if (!_stepSelection.any()) {
        return;
    }

    if (_kind == Kind::Freeze) {
        // held / selected steps: edit the shown layer, the held steps no longer toggle on release
        for (size_t stepIndex = 0; stepIndex < CONFIG_STEP_COUNT; ++stepIndex) {
            if (_stepSelection[stepIndex]) {
                editFreezeLayer(stepIndex, event.value());
            }
        }
        _pendingToggle.reset();
        event.consume();
        return;
    }

    bool shift = globalKeyState()[Key::Shift];
    auto &seq = clockSequence();
    for (size_t stepIndex = 0; stepIndex < CONFIG_STEP_COUNT; ++stepIndex) {
        if (_stepSelection[stepIndex]) {
            // shift jumps between values with a musical name
            seq.editStep(stepIndex, event.value(), shift);
        }
    }

    event.consume();
}

void MuxSequenceEditPage::contextShow(bool doubleClick) {
    showContextMenu(ContextMenu(
        contextMenuItems,
        int(ContextAction::Last),
        [&] (int index) { contextAction(index); },
        [&] (int index) { return true; },
        doubleClick
    ));
}

void MuxSequenceEditPage::contextAction(int index) {
    switch (ContextAction(index)) {
    case ContextAction::Init:
        if (_kind == Kind::Clock) {
            clockSequence().clearSteps();
        } else {
            freezeSequence().clearSteps();
        }
        showMessage("STEPS INITIALIZED");
        break;
    case ContextAction::Last:
        break;
    }
}

void MuxSequenceEditPage::quickEdit(int index) {
    _listModel.setSequence(&sequence(), &_project.muxSection(), _kind == Kind::Clock ? &clockSequence() : nullptr);
    auto item = quickEditItem(_kind, index);
    if (item != MuxSequenceListModel::Item::Last) {
        _manager.pages().quickEdit.show(_listModel, int(item));
    }
}

void MuxSequenceEditPage::editFreezeLayer(int stepIndex, int value) {
    auto &seq = freezeSequence();
    switch (_layer) {
    case Layer::Freeze:
    case Layer::Probability:
        seq.editProbability(stepIndex, value);
        break;
    case Layer::Loop:
        seq.editLoop(stepIndex, value);
        break;
    case Layer::Repeats:
        seq.editRepeats(stepIndex, value);
        break;
    case Layer::Last:
        break;
    }
}

void MuxSequenceEditPage::printFreezeLayer(StringBuilder &str, int stepIndex) const {
    const auto &seq = freezeSequence();
    switch (_layer) {
    case Layer::Freeze:
    case Layer::Probability:
        str("PROB ");
        MuxFreezeSequence::printProbability(str, seq.probability(stepIndex));
        break;
    case Layer::Loop:
        str("LOOP %d", seq.loop(stepIndex));
        break;
    case Layer::Repeats:
        str("REPEATS ");
        MuxFreezeSequence::printRepeats(str, seq.repeats(stepIndex));
        break;
    case Layer::Last:
        break;
    }
}
