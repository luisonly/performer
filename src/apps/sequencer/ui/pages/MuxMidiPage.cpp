#include "MuxMidiPage.h"

#include "ui/painters/WindowPainter.h"

#include "core/utils/StringBuilder.h"

MuxMidiPage::MuxMidiPage(PageManager &manager, PageContext &context) :
    ListPage(manager, context, _listModel),
    _listModel(context.model.project())
{
}

void MuxMidiPage::enter() {
    ListPage::enter();
    if (_project.muxSection().midi().octaLoopRisk()) {
        showMessage("OCTA IN/OUT SAME PORT+CH: LOOP RISK", 2000);
    } else if (MuxMidiListModel::conflicts(_project).count > 0) {
        showMessage("MUX MIDI CONFLICT, SEE LAST ROW", 2000);
    } else if (mirroring()) {
        showMirrorHint(false);
    }
}

void MuxMidiPage::draw(Canvas &canvas) {
    WindowPainter::clear(canvas);
    WindowPainter::drawHeader(canvas, _model, _engine, "MUX MIDI");

    int row = selectedRow();
    const char *group = MuxMidiListModel::isSendItem(row) ? (mirroring() ? "SEND (MIRROR)" : "SEND") :
                        MuxMidiListModel::isReceiveItem(row) ? "RECEIVE" :
                        MuxMidiListModel::isPatternItem(row) ? "PATTERN" :
                        MuxMidiListModel::isOctaItem(row) ? (_project.muxSection().midi().octaLoopRisk() ? "OCTA LOOP!" : "OCTA CC48") :
                        "CONFLICTS";
    WindowPainter::drawActiveFunction(canvas, group);
    WindowPainter::drawFooter(canvas);

    ListPage::draw(canvas);
}

void MuxMidiPage::keyPress(KeyPressEvent &event) {
    bool wasMirroring = mirroring();
    ListPage::keyPress(event);
    showMirrorHint(wasMirroring);
}

void MuxMidiPage::encoder(EncoderEvent &event) {
    bool wasMirroring = mirroring();
    ListPage::encoder(event);
    showMirrorHint(wasMirroring);
}

bool MuxMidiPage::mirroring() const {
    return _project.muxSection().midi().sendsMirror(_project.clockSetup().mode() == ClockSetup::Mode::MuxSlave);
}

void MuxMidiPage::showMirrorHint(bool wasMirroring) {
    if (mirroring() && !wasMirroring) {
        showMessage("DON'T CHAIN THE LAST UNIT BACK TO THE FIRST", 3000);
    }
}
