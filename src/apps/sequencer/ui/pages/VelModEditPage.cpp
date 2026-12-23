#include "VelModEditPage.h"

#include "Pages.h"

#include "ui/LedPainter.h"
#include "ui/painters/SequencePainter.h"
#include "ui/painters/WindowPainter.h"

#include "model/Curve.h"

#include "core/utils/StringBuilder.h"

enum class ContextAction {
    Init,
    Copy,
    Paste,
    Generate,
    Last
};

static const ContextMenuModel::Item contextMenuItems[] = {
    { "INIT" },
    { "COPY" },
    { "PASTE" },
    { "GEN" },
};

// quick edit: page + steps 9-16, same places as last step and divisor on the curve track page
static const VelModListModel::Item quickEditItems[8] = {
    VelModListModel::Item::Last,
    VelModListModel::Item::Length,
    VelModListModel::Item::Smooth,
    VelModListModel::Item::MuxDiv,
    VelModListModel::Item::Last,
    VelModListModel::Item::Last,
    VelModListModel::Item::Last,
    VelModListModel::Item::Last,
};

static const char *functionNames[] = { "SHAPE", "MIN", "MAX", nullptr, nullptr };

static const char *layerName(VelModEditPage::Layer layer) {
    switch (layer) {
    case VelModEditPage::Layer::Shape:  return "SHAPE";
    case VelModEditPage::Layer::Min:    return "MIN";
    case VelModEditPage::Layer::Max:    return "MAX";
    case VelModEditPage::Layer::Last:   break;
    }
    return nullptr;
}

// curve of one step, min / max as 0..1 of the value range (like the curve track page)
static void drawCurve(Canvas &canvas, int x, int y, int w, int h, float &lastY, Curve::Function function, float min, float max) {
    auto eval = [=] (float x) {
        return (1.f - (function(x) * (max - min) + min)) * h;
    };

    float fy0 = y + eval(0.f);
    if (lastY >= 0.f && lastY != fy0) {
        canvas.line(x, lastY, x, fy0);
    }
    for (int i = 0; i < w; ++i) {
        float fy1 = y + eval(float(i + 1) / w);
        canvas.line(x + i, fy0, x + i + 1, fy1);
        fy0 = fy1;
    }
    lastY = fy0;
}

static void drawLevel(Canvas &canvas, int x, int y, int w, int h, float value) {
    canvas.hline(x, y + std::round((1.f - value) * h), w);
}

VelModEditPage::VelModEditPage(PageManager &manager, PageContext &context) :
    BasePage(manager, context)
{
    _stepSelection.setStepCompare([this] (int a, int b) {
        const auto &s = sequence();
        switch (_layer) {
        case Layer::Shape:  return s[a].shape() == s[b].shape();
        case Layer::Min:    return s[a].minLevel() == s[b].minLevel();
        case Layer::Max:    return s[a].maxValue() == s[b].maxValue();
        case Layer::Last:   break;
        }
        return false;
    });
}

VelModSection::Sequence &VelModEditPage::sequence() {
    return _project.velMod().sequence(_project.selectedTrackIndex(), _project.selectedPatternIndex(), _kind);
}

VelModSection::Settings &VelModEditPage::settings() {
    return _project.velMod().settings(_project.selectedTrackIndex(), _project.selectedPatternIndex(), _kind);
}

int VelModEditPage::playingStep() const {
    const auto &trackEngine = _engine.selectedTrackEngine().as<NoteTrackEngine>();
    return trackEngine.isActiveSequence(_project.selectedNoteSequence()) ? trackEngine.velModStep(_kind) : -1;
}

void VelModEditPage::quickEdit(int index) {
    if (quickEditItems[index] != VelModListModel::Item::Last) {
        _listModel.setSettings(&settings());
        _manager.pages().quickEdit.show(_listModel, int(quickEditItems[index]));
    }
}

void VelModEditPage::enter() {
    _showDetail = false;
}

void VelModEditPage::exit() {
}

void VelModEditPage::draw(Canvas &canvas) {
    WindowPainter::clear(canvas);

    // header: VEL / MOD instead of STEPS, the MOD curve's CC number as flag
    FixedStringBuilder<8> flags;
    if (_kind == VelModSection::Kind::Mod) {
        flags("CC%d", _project.velMod().midiCc(_project.selectedTrackIndex()));
    }
    WindowPainter::drawHeader(canvas, _model, _engine, VelModSection::kindName(_kind), _kind == VelModSection::Kind::Mod ? (const char *)flags : nullptr);
    WindowPainter::drawActiveFunction(canvas, layerName(_layer));
    WindowPainter::drawFooter(canvas, functionNames, pageKeyState(), int(_layer));

    const auto &trackEngine = _engine.selectedTrackEngine().as<NoteTrackEngine>();
    int currentStep = playingStep();
    int length = settings().length();
    const auto &steps = sequence();

    const int stepWidth = Width / StepCount;
    const int stepOffset = this->stepOffset();
    const int loopY = 16;
    const int curveY = 24;
    const int curveHeight = 20;

    // loop points: the curve's own length
    canvas.setBlendMode(BlendMode::Set);
    canvas.setColor(Color::Bright);
    SequencePainter::drawLoopStart(canvas, (0 - stepOffset) * stepWidth + 1, loopY, stepWidth - 2);
    SequencePainter::drawLoopEnd(canvas, (length - 1 - stepOffset) * stepWidth + 1, loopY, stepWidth - 2);

    // grid
    canvas.setColor(Color::Low);
    for (int i = 1; i < StepCount; ++i) {
        for (int y = 0; y <= curveHeight; y += 2) {
            canvas.point(i * stepWidth, curveY + y);
        }
    }

    bool bothLevels = globalKeyState()[MatrixMap::fromFunction(int(_layer))];
    float lastY = -1.f;
    for (int i = 0; i < StepCount; ++i) {
        int stepIndex = stepOffset + i;
        const auto &step = steps[stepIndex];
        int x = i * stepWidth;
        float min = VelModSection::minValue(_kind, step) / 127.f;
        float max = VelModSection::maxValue(_kind, step) / 127.f;

        canvas.setBlendMode(BlendMode::Set);
        // steps beyond the length are not played: dimmed
        bool active = stepIndex < length;
        if (stepIndex > 0 && active) {
            canvas.setColor(Color::Bright);
            canvas.point(x, loopY);
        }

        // step number
        canvas.setColor(_stepSelection[stepIndex] ? Color::Bright : active ? Color::Medium : Color::Low);
        FixedStringBuilder<8> str("%d", stepIndex + 1);
        canvas.drawText(x + (stepWidth - canvas.textWidth(str) + 1) / 2, 18, str);

        // curve
        canvas.setColor(active ? Color::Bright : Color::Low);
        canvas.setBlendMode(BlendMode::Add);
        drawCurve(canvas, x, curveY, stepWidth, curveHeight, lastY, Curve::function(VelModSection::shapeCurve(step.shape())), min, max);

        // levels being edited
        if (_layer == Layer::Min || _layer == Layer::Max) {
            canvas.setColor(Color::MediumLow);
            if (_layer == Layer::Min || bothLevels) {
                drawLevel(canvas, x, curveY, stepWidth, curveHeight, min);
            }
            if (_layer == Layer::Max || bothLevels) {
                drawLevel(canvas, x, curveY, stepWidth, curveHeight, max);
            }
        }
    }

    // cursor: the curve's playhead
    if (currentStep >= stepOffset && currentStep < stepOffset + StepCount) {
        canvas.setBlendMode(BlendMode::Set);
        canvas.setColor(Color::Bright);
        int x = int(((currentStep - stepOffset) + trackEngine.velModFraction(_kind)) * stepWidth);
        canvas.vline(std::min(x, Width - 1), curveY, curveHeight);
    }

    if (_showDetail && (_stepSelection.none() || (_stepSelection.isPersisted() && os::ticks() > _showDetailTicks + os::time::ms(500)))) {
        _showDetail = false;
    }
    if (_showDetail) {
        drawDetail(canvas, steps[_stepSelection.first()]);
    }
}

void VelModEditPage::updateLeds(Leds &leds) {
    const auto &noteSequence = _project.selectedNoteSequence();
    int currentStep = playingStep();
    int length = settings().length();

    for (int i = 0; i < StepCount; ++i) {
        int stepIndex = stepOffset() + i;
        bool red = stepIndex == currentStep || _stepSelection[stepIndex];
        bool green = stepIndex != currentStep && (stepIndex < length || _stepSelection[stepIndex]);
        leds.set(MatrixMap::fromStep(i), red, green);
    }

    LedPainter::drawSelectedSequenceSection(leds, noteSequence.section());

    // show quick edit keys
    if (globalKeyState()[Key::Page] && !globalKeyState()[Key::Shift]) {
        for (int i = 0; i < 8; ++i) {
            int index = MatrixMap::fromStep(i + 8);
            leds.unmask(index);
            leds.set(index, false, quickEditItems[i] != VelModListModel::Item::Last);
            leds.mask(index);
        }
    }
}

void VelModEditPage::keyDown(KeyEvent &event) {
    _stepSelection.keyDown(event, stepOffset());
}

void VelModEditPage::keyUp(KeyEvent &event) {
    _stepSelection.keyUp(event, stepOffset());
}

void VelModEditPage::keyPress(KeyPressEvent &event) {
    const auto &key = event.key();
    auto &noteSequence = _project.selectedNoteSequence();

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

    _stepSelection.keyPress(event, stepOffset());

    if (key.isFunction() && key.function() < int(Layer::Last)) {
        _layer = Layer(key.function());
        event.consume();
    }

    if (key.isEncoder()) {
        event.consume();
    }

    // sections are shared with the note step page
    if (key.isLeft()) {
        noteSequence.setSecion(std::max(0, noteSequence.section() - 1));
        event.consume();
    }
    if (key.isRight()) {
        noteSequence.setSecion(std::min(3, noteSequence.section() + 1));
        event.consume();
    }
}

void VelModEditPage::encoder(EncoderEvent &event) {
    if (!_stepSelection.any()) {
        // no step held: the encoder selects the function, like the function keys
        _layer = Layer(clamp(int(_layer) + event.value(), 0, int(Layer::Last) - 1));
        event.consume();
        return;
    }

    _showDetail = true;
    _showDetailTicks = os::ticks();

    bool shift = globalKeyState()[Key::Shift];
    bool bothLevels = globalKeyState()[MatrixMap::fromFunction(int(_layer))];
    // min: 1 level (2 MIDI values) per detent, max: 1 MIDI value; shift or pressed encoder: 8 levels / 16 values
    bool coarse = shift || event.pressed();
    int levelOffset = event.value() * (coarse ? 8 : 1);
    int valueOffset = event.value() * (coarse ? 16 : 1);
    int lowest = VelModSection::lowestValue(_kind);

    auto &steps = sequence();
    for (int stepIndex = 0; stepIndex < CONFIG_STEP_COUNT; ++stepIndex) {
        if (!_stepSelection[stepIndex]) {
            continue;
        }
        auto &step = steps[stepIndex];
        switch (_layer) {
        case Layer::Shape:
            step.setShape(step.shape() + event.value());
            break;
        case Layer::Min:
        case Layer::Max:
            if (bothLevels) {
                // holding the function key: move min and max together by min levels, keeping their distance
                int min = VelModSection::minValue(_kind, step);
                int max = VelModSection::maxValue(_kind, step);
                int level = clamp(step.minLevel() + levelOffset, 0, VelModSection::LevelCount - 1);
                int offset = VelModSection::levelToValue(_kind, level) - min;
                // stop at the end of the range
                while (offset != 0 && (max + offset < lowest || max + offset > 127)) {
                    level += offset > 0 ? -1 : 1;
                    offset = VelModSection::levelToValue(_kind, level) - min;
                }
                step.setMinLevel(level);
                step.setMaxValue(max + offset);
            } else if (_layer == Layer::Min) {
                step.setMinLevel(step.minLevel() + levelOffset);
            } else {
                step.setMaxValue(clamp(VelModSection::maxValue(_kind, step) + valueOffset, lowest, 127));
            }
            break;
        case Layer::Last:
            break;
        }
    }

    event.consume();
}

void VelModEditPage::drawDetail(Canvas &canvas, const VelModSection::Step &step) {
    FixedStringBuilder<16> str;

    WindowPainter::drawFrame(canvas, 64, 16, 128, 32);

    canvas.setBlendMode(BlendMode::Set);
    canvas.setColor(Color::Bright);
    canvas.vline(64 + 32, 16, 32);

    canvas.setFont(Font::Small);
    str("%d", _stepSelection.first() + 1);
    if (_stepSelection.count() > 1) {
        str("*");
    }
    canvas.drawTextCentered(64, 16, 32, 32, str);

    // real MIDI values, not levels
    int min = VelModSection::minValue(_kind, step);
    int max = VelModSection::maxValue(_kind, step);
    str.reset();
    switch (_layer) {
    case Layer::Shape: {
        // the shape over the whole range
        float lastY = -1.f;
        drawCurve(canvas, 64 + 32 + 8, 16 + 6, 40, 20, lastY, Curve::function(VelModSection::shapeCurve(step.shape())), 0.f, 1.f);
        // flat: only the max value is played
        if (step.shape() == VelModSection::Flat) {
            str("%d", max);
        } else {
            str("%d-%d", min, max);
        }
        canvas.drawTextCentered(64 + 32 + 48, 16, 48, 32, str);
        break;
    }
    case Layer::Min:
    case Layer::Max:
        if (globalKeyState()[MatrixMap::fromFunction(int(_layer))]) {
            str("%d-%d", min, max);
        } else {
            str("%s %d", _layer == Layer::Min ? "MIN" : "MAX", _layer == Layer::Min ? min : max);
        }
        canvas.drawTextCentered(64 + 32, 16, 96, 32, str);
        break;
    case Layer::Last:
        break;
    }
}

void VelModEditPage::contextShow(bool doubleClick) {
    showContextMenu(ContextMenu(
        contextMenuItems,
        int(ContextAction::Last),
        [&] (int index) { contextAction(index); },
        [&] (int index) { return contextActionEnabled(index); },
        doubleClick
    ));
}

void VelModEditPage::contextAction(int index) {
    switch (ContextAction(index)) {
    case ContextAction::Init:
        initSequence();
        break;
    case ContextAction::Copy:
        copySequence();
        break;
    case ContextAction::Paste:
        pasteSequence();
        break;
    case ContextAction::Generate:
        generateSequence();
        break;
    case ContextAction::Last:
        break;
    }
}

bool VelModEditPage::contextActionEnabled(int index) const {
    switch (ContextAction(index)) {
    case ContextAction::Paste:
        return _model.clipBoard().canPasteVelModSteps();
    default:
        return true;
    }
}

void VelModEditPage::initSequence() {
    // the selected steps, or all steps
    auto &steps = sequence();
    for (int i = 0; i < CONFIG_STEP_COUNT; ++i) {
        if (_stepSelection.none() || _stepSelection[i]) {
            steps[i].clear(_kind);
        }
    }
    showMessage("STEPS INITIALIZED");
}

void VelModEditPage::copySequence() {
    _model.clipBoard().copyVelModSteps(sequence(), _stepSelection.selected());
    showMessage("STEPS COPIED");
}

void VelModEditPage::pasteSequence() {
    _model.clipBoard().pasteVelModSteps(sequence(), _stepSelection.selected());
    showMessage("STEPS PASTED");
}

void VelModEditPage::generateSequence() {
    // the curve generators (Init Layer, Euclidean, Random) on the shown curve and function only; shapes only ever
    // come from the five VEL / MOD shapes
    _manager.pages().generatorSelect.show([this] (bool success, Generator::Mode mode) {
        if (success) {
            auto builder = _builderContainer.create<VelModSequenceBuilder>(
                sequence(), _kind, VelModSequenceBuilder::Layer(_layer), settings().length());
            if (_stepSelection.none()) {
                _stepSelection.selectAll();
            }
            auto generator = Generator::execute(mode, *builder, _stepSelection.selected());
            if (generator) {
                _manager.pages().generator.show(generator, &_stepSelection);
            }
        }
    }, false);
}
