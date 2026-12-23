#include "ConfirmationPage.h"

#include "ui/painters/WindowPainter.h"

#include "core/utils/StringBuilder.h"

#include <algorithm>

enum class Function {
    No  = 3,
    Yes = 4,
};

static const char *functionNames[] = { nullptr, nullptr, nullptr, "NO", "YES" };


ConfirmationPage::ConfirmationPage(PageManager &manager, PageContext &context) :
    BasePage(manager, context)
{}

void ConfirmationPage::show(const char *text, ResultCallback callback, bool encoderConfirms) {
    _text = text;
    _callback = callback;
    _encoderConfirms = encoderConfirms;
    BasePage::show();
}

void ConfirmationPage::enter() {
}

void ConfirmationPage::exit() {
}

void ConfirmationPage::draw(Canvas &canvas) {
    WindowPainter::clear(canvas);
    WindowPainter::drawFooter(canvas, functionNames, pageKeyState());

    canvas.setFont(Font::Tiny);
    canvas.setBlendMode(BlendMode::Set);
    canvas.setColor(Color::Bright);

    // one centered line per line of the text
    int lines = 1;
    for (const char *c = _text; *c; ++c) {
        lines += *c == '\n' ? 1 : 0;
    }
    // many lines move up, clear of the footer
    int y = std::min(32 - lines * 4, 52 - lines * 8);
    for (const char *line = _text; ; ) {
        FixedStringBuilder<64> str;
        const char *end = line;
        while (*end && *end != '\n') {
            str("%c", *end++);
        }
        canvas.drawTextCentered(0, y, Width, 8, str);
        y += 8;
        if (!*end) {
            break;
        }
        line = end + 1;
    }
}

void ConfirmationPage::updateLeds(Leds &leds) {
}

void ConfirmationPage::keyPress(KeyPressEvent &event) {
    const auto &key = event.key();

    if (_encoderConfirms) {
        if (key.isEncoder()) {
            closeWithResult(true);
        } else if (key.isFunction() && Function(key.function()) == Function::Yes) {
            closeWithResult(true);
        } else if (!key.isShift() && !key.isPage()) {
            closeWithResult(false);
        }
        event.consume();
        return;
    }

    if (key.isFunction()) {
        switch (Function(key.function())) {
        case Function::No:
            closeWithResult(false);
            break;
        case Function::Yes:
            closeWithResult(true);
            break;
        }
    }
}

void ConfirmationPage::closeWithResult(bool result) {
    BasePage::close();
    if (_callback) {
        _callback(result);
    }
}
