#include "SdRandomOptionsPage.h"

#include "ui/MatrixMap.h"
#include "ui/PageKeyMap.h"
#include "ui/painters/WindowPainter.h"

#include "core/utils/StringBuilder.h"

typedef SdRandomListModel::View View;

static const char *functionNames[] = { "TRACK", "V/M SHP", "CRV SHP", nullptr, "BACK" };

SdRandomOptionsPage::SdRandomOptionsPage(PageManager &manager, PageContext &context) :
    ListPage(manager, context, _listModel),
    _listModel(context.model.project().sdRandomOptions())
{}

void SdRandomOptionsPage::setView(View view, int track) {
    // the same row of another track of the same kind stays selected
    bool sameRows = view == _listModel.view() && (view != View::Track ||
        (track < SdRandomOptions::NoteTrackCount) == (_listModel.track() < SdRandomOptions::NoteTrackCount));
    _listModel.setView(view);
    _listModel.setTrack(track);
    if (!sameRows) {
        setListModel(_listModel);
    }
}

void SdRandomOptionsPage::draw(Canvas &canvas) {
    WindowPainter::clear(canvas);
    WindowPainter::drawHeader(canvas, _model, _engine, "SD RANDOM OPT");

    const auto &options = _project.sdRandomOptions();
    FixedStringBuilder<24> title;
    switch (_listModel.view()) {
    case View::Track:
        title("TRACK %d", _listModel.track() + 1);
        break;
    // no shape enabled: randomizing keeps the shapes
    case View::VelModShapes:
        title(options.anyVelModShape() ? "VEL/MOD SHAPES" : "NONE: SHAPES KEPT");
        break;
    case View::CurveShapes:
        title(options.anyCurveShape() ? "CURVE SHAPES" : "NONE: SHAPES KEPT");
        break;
    }
    WindowPainter::drawActiveFunction(canvas, title);
    WindowPainter::drawFooter(canvas, functionNames, pageKeyState(), int(_listModel.view()));

    ListPage::draw(canvas);
}

void SdRandomOptionsPage::drawCell(Canvas &canvas, int row, int column, int x, int y, int w, int h) {
    ListPage::drawCell(canvas, row, column, x, y, w, h);

    auto curve = _listModel.shapeCurve(row);
    if (column == 1 && curve != Curve::Last) {
        const int width = 20;
        const int height = 6;
        int left = x + 40;
        int last = -1;
        for (int i = 0; i < width; ++i) {
            int py = y + 1 + int((1.f - Curve::eval(curve, float(i) / width)) * height + 0.5f);
            canvas.line(left + i, last < 0 ? py : last, left + i, py);
            last = py;
        }
    }
}

void SdRandomOptionsPage::updateLeds(Leds &leds) {
    for (int track = 0; track < CONFIG_TRACK_COUNT; ++track) {
        bool shown = _listModel.view() == View::Track && track == _listModel.track();
        leds.set(MatrixMap::fromTrack(track), shown, shown);
    }
}

void SdRandomOptionsPage::keyPress(KeyPressEvent &event) {
    const auto &key = event.key();

    if (key.pageModifier()) {
        // another page was chosen: it replaces the SD Random page below, so this one has to go
        if (PageKeyMap::isPageKey(key.code())) {
            close();
        }
        return;
    }

    if (key.isTrack()) {
        setView(View::Track, key.track());
        event.consume();
        return;
    }

    if (key.isFunction()) {
        if (key.function() <= int(View::CurveShapes)) {
            setView(View(key.function()), _listModel.track());
        } else if (key.function() == 4) {
            close();
        }
        event.consume();
        return;
    }

    ListPage::keyPress(event);
}
