#include "StartupPage.h"

#include "ui/pages/Pages.h"

#include "model/FileManager.h"

#include "os/os.h"

StartupPage::StartupPage(PageManager &manager, PageContext &context) :
    BasePage(manager, context)
{
    _startTicks = os::ticks();
}

void StartupPage::draw(Canvas &canvas) {
    if (_state == State::Initial) {
        _state = State::Loading;
        _engine.suspend();
        FileManager::task([this] () {
            return FileManager::readLastProject(_model.project());
        }, [this] (fs::Error result) {
            _engine.resume();
            _state = State::Ready;
        });
    }

    if (relTime() > 1.f && _state == State::Ready) {
        close();
    }

    canvas.setColor(Color::None);
    canvas.fill();

    canvas.setColor(Color::Bright);

    canvas.setFont(Font::Small);
    canvas.drawTextCentered(0, 0, Width, 24, "THE MUX");
    canvas.setFont(Font::Tiny);
    canvas.drawTextCentered(0, 18, Width, 8, "Trasto Nueve Vidas Custom Firmware");
    canvas.drawTextCentered(0, 27, Width, 8, "The future is NOW!");

    canvas.setFont(Font::Tiny);
    canvas.drawTextCentered(0, 40, Width, 24, "LOADING ...");

    int w = std::floor(relTime() * Width);
    canvas.fillRect(0, 38 - 2, w, 4);
}

void StartupPage::updateLeds(Leds &leds) {
    leds.clear();

    int progress = std::floor(relTime() * 8.f);
    for (int i = 0; i < 8; ++i) {
        bool active = i <= progress;
        leds.set(MatrixMap::fromTrack(i), active, active);
        leds.set(MatrixMap::fromStep(i), active, active);
        leds.set(MatrixMap::fromStep(i + 8), active, active);
    }
}

float StartupPage::time() const {
    return (os::ticks() - _startTicks) / float(os::time::ms(1000));
}
