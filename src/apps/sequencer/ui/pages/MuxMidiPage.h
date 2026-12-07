#pragma once

#include "ListPage.h"

#include "ui/model/MuxMidiListModel.h"

// Mux MIDI sync settings (doc/MUX_MIDI_SYNC_SPEC.md, 5), page + S6.
// The header shows the group of the selected row (SEND / RECEIVE / OCTA CC48, OCTA LOOP! when octa in and out
// share port and channel), conflicts are listed in the last row and reported when the page is entered.
class MuxMidiPage : public ListPage {
public:
    MuxMidiPage(PageManager &manager, PageContext &context);

    virtual void enter() override;
    virtual void draw(Canvas &canvas) override;

private:
    MuxMidiListModel _listModel;
};
