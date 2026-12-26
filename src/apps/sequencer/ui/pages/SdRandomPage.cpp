#include "SdRandomPage.h"

#include "Pages.h"

#include "ui/Leds.h"
#include "ui/MatrixMap.h"
#include "ui/painters/WindowPainter.h"

#include "engine/generators/SdRandom.h"

#include "core/math/Math.h"

#include "os/os.h"

enum class Function {
    All     = 0,
    None    = 1,
    Options = 2,
    Revert  = 3,
    Go      = 4,
};

static const char *functionNames[] = { "ALL", "NONE", "OPTIONS", "REVERT", "GO" };

static const char *shortModeName(Track::TrackMode mode) {
    switch (mode) {
    case Track::TrackMode::Note:        return "NOTE";
    case Track::TrackMode::Curve:       return "CURVE";
    case Track::TrackMode::MidiCv:      return "MIDI";
    case Track::TrackMode::Stochastic:  return "STOCH";
    case Track::TrackMode::Logic:       return "LOGIC";
    case Track::TrackMode::Arp:         return "ARP";
    case Track::TrackMode::Last:        break;
    }
    return "";
}

SdRandomPage::SdRandomPage(PageManager &manager, PageContext &context) :
    BasePage(manager, context)
{}

void SdRandomPage::enter() {
}

void SdRandomPage::exit() {
}

uint8_t SdRandomPage::selectedTracks() const {
    return _selected & SdRandom::availableTracks(_project);
}

void SdRandomPage::draw(Canvas &canvas) {
    WindowPainter::clear(canvas);
    WindowPainter::drawHeader(canvas, _model, _engine, "SD RANDOM");
    WindowPainter::drawFooter(canvas, functionNames, pageKeyState());

    canvas.setBlendMode(BlendMode::Set);
    canvas.setFont(Font::Tiny);

    // tracks 1-4 on the first row, 5-8 on the second: "1 NOTE [x]", "6 NOTE  --" (wrong type)
    uint8_t available = SdRandom::availableTracks(_project);
    for (int track = 0; track < CONFIG_TRACK_COUNT; ++track) {
        int x = 8 + (track % 4) * 62;
        int y = 22 + (track / 4) * 12;
        bool isAvailable = available & (1 << track);
        bool isSelected = isAvailable && (_selected & (1 << track));
        FixedStringBuilder<16> str("%d %s", track + 1, shortModeName(_project.track(track).trackMode()));
        canvas.setColor(isSelected ? Color::Bright : isAvailable ? Color::Medium : Color::Low);
        canvas.drawText(x, y, str);
        canvas.drawText(x + 42, y, isAvailable ? (isSelected ? "[x]" : "[ ]") : " --");
    }
}

void SdRandomPage::updateLeds(Leds &leds) {
    // selected: yellow, available: off, wrong type: red
    uint8_t available = SdRandom::availableTracks(_project);
    for (int track = 0; track < CONFIG_TRACK_COUNT; ++track) {
        bool isAvailable = available & (1 << track);
        bool isSelected = isAvailable && (_selected & (1 << track));
        leds.set(MatrixMap::fromTrack(track), isSelected || !isAvailable, isSelected);
    }
}

void SdRandomPage::keyPress(KeyPressEvent &event) {
    const auto &key = event.key();

    if (key.pageModifier()) {
        return;
    }

    if (key.isTrack()) {
        int track = key.track();
        if (SdRandom::trackAvailable(_project, track)) {
            _selected ^= 1 << track;
        } else {
            showMessage(track < 4 ? "Tracks 1-4: note tracks only" : "Tracks 5-8: curve tracks only");
        }
        event.consume();
        return;
    }

    if (key.isFunction()) {
        switch (Function(key.function())) {
        case Function::All:
            _selected = SdRandom::availableTracks(_project);
            break;
        case Function::None:
            _selected = 0;
            break;
        case Function::Options:
            _manager.pages().sdRandomOptions.show();
            break;
        case Function::Revert:
            revert();
            break;
        case Function::Go:
            go();
            break;
        }
        event.consume();
        return;
    }
}

// "T1 T2: gates, VEL, MOD", one line for all tracks with the same changes; false if nothing changes
bool SdRandomPage::describe(uint8_t tracks) {
    const auto &options = _project.sdRandomOptions();
    auto changes = [&] (int track) {
        if (track >= SdRandomOptions::NoteTrackCount) {
            return options.curveTrack(track).curves ? 16 : 0;
        }
        const auto &o = options.noteTrack(track);
        return (o.gates ? 1 : 0) | (o.notes ? 2 : 0) | (o.vel ? 4 : 0) | (o.mod ? 8 : 0);
    };
    static const char *names[] = { "gates", "notes", "VEL", "MOD(P)", "curves" };

    _confirmText.reset();
    _confirmText("Randomize?");
    bool any = false;
    for (int first = 0; first < CONFIG_TRACK_COUNT; ++first) {
        int change = changes(first);
        if (!(tracks & (1 << first)) || change == 0) {
            continue;
        }
        any = true;
        _confirmText("\n");
        for (int track = first; track < CONFIG_TRACK_COUNT; ++track) {
            if ((tracks & (1 << track)) && changes(track) == change) {
                _confirmText(track == first ? "T%d" : " T%d", track + 1);
                tracks &= ~(1 << track);
            }
        }
        const char *separator = ": ";
        for (int i = 0; i < 5; ++i) {
            if (change & (1 << i)) {
                _confirmText("%s%s", separator, names[i]);
                separator = ", ";
            }
        }
    }
    return any;
}

void SdRandomPage::go() {
    uint8_t tracks = selectedTracks();
    if (tracks == 0) {
        showMessage("No tracks selected");
        return;
    }
    if (!describe(tracks)) {
        showMessage("All options are off");
        return;
    }

    _manager.pages().confirmation.show(_confirmText, [this, tracks] (bool result) {
        if (result) {
            // with a snapshot active, its own REVERT (pattern page) brings the patterns back
            _project.playState().createBackup(tracks);
            uint32_t seed = SdRandom::newBaseSeed(os::ticks());
            SdRandom::randomize(_project, tracks, seed, _project.sdRandomOptions());
            FixedStringBuilder<32> str("Randomized, seed %04X", unsigned(seed & 0xffff));
            showMessage(str);
        }
    }, true);
}

void SdRandomPage::revert() {
    auto &playState = _project.playState();
    if (playState.snapshotActive()) {
        showMessage("Snapshot: revert on Pattern page");
    } else if (playState.backupTracks() == 0) {
        showMessage("Nothing to revert");
    } else {
        playState.restoreBackup();
        showMessage("Reverted");
    }
}
