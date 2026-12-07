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
    if (MuxMidiListModel::conflicts(_project).count > 0) {
        showMessage("MUX MIDI CONFLICT, SEE LAST ROW", 2000);
    }
}

void MuxMidiPage::draw(Canvas &canvas) {
    WindowPainter::clear(canvas);
    WindowPainter::drawHeader(canvas, _model, _engine, "MUX MIDI");

    int row = selectedRow();
    const char *group = MuxMidiListModel::isSendItem(row) ? "SEND" : (MuxMidiListModel::isReceiveItem(row) ? "RECEIVE" : "CONFLICTS");
    WindowPainter::drawActiveFunction(canvas, group);
    WindowPainter::drawFooter(canvas);

    ListPage::draw(canvas);
}
