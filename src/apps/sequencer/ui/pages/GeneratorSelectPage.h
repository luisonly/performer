#pragma once

#include "ListPage.h"

#include "ui/model/GeneratorSelectListModel.h"

class GeneratorSelectPage : public ListPage {
public:
    GeneratorSelectPage(PageManager &manager, PageContext &context);

    typedef std::function<void(bool, Generator::Mode)> ResultCallback;

    using ListPage::show;
    // noteGenerators false: note-only generators (Range Random) are not listed, e.g. on the VEL / MOD pages
    void show(ResultCallback callback, bool noteGenerators = true);

    virtual void enter() override;
    virtual void exit() override;

    virtual void draw(Canvas &canvas) override;
    virtual void updateLeds(Leds &leds) override;

    virtual bool isModal() const override { return true; }

    virtual void keyPress(KeyPressEvent &event) override;

private:
    void closeWithResult(bool result);

    ResultCallback _callback;
    bool _noteGenerators = true;
    GeneratorSelectListModel _listModel;
};
