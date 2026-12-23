#pragma once

#include "ListPage.h"

#include "ui/model/SdRandomListModel.h"

// Options of SD Random (doc/VEL_MOD_SHAPES_DIV_SPEC.md, 5), opened with F3 on the SD Random page. F1 track options
// (T1-T8 choose the track), F2 the shapes picked for VEL / MOD, F3 the shapes picked for curve tracks, F5 back.
class SdRandomOptionsPage : public ListPage {
public:
    SdRandomOptionsPage(PageManager &manager, PageContext &context);

    virtual void draw(Canvas &canvas) override;
    virtual void updateLeds(Leds &leds) override;

    virtual void keyPress(KeyPressEvent &event) override;

protected:
    virtual void drawCell(Canvas &canvas, int row, int column, int x, int y, int w, int h) override;

private:
    void setView(SdRandomListModel::View view, int track);

    SdRandomListModel _listModel;
};
