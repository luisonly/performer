#pragma once

#include "Project.h"
#include "Settings.h"
#include "ClipBoard.h"
#include "Serialize.h"

#include "os/os.h"

class Model {
public:
    //----------------------------------------
    // Types
    //----------------------------------------

    class WriteLock : public os::InterruptLock {};

    class ConfigLock {
    public:
        ConfigLock() {
        }

        ~ConfigLock() {
        }
    };

    //----------------------------------------
    // Properties
    //----------------------------------------

    const Project &project() const { return _project; }
          Project &project()       { return _project; }

    const Settings &settings() const { return _settings; }
          Settings &settings()       { return _settings; }

    const ClipBoard &clipBoard() const { return _clipBoard; }
          ClipBoard &clipBoard()       { return _clipBoard; }

    //----------------------------------------
    // Methods
    //----------------------------------------

    // memory for the clipboard, kept outside the model so the STM32 can place it in CCM RAM (the clipboard holds a
    // whole track, about 9.6 KB, and is never used for DMA)
    struct ClipBoardStorage {
        alignas(ClipBoard) uint8_t data[sizeof(ClipBoard)];
    };

    explicit Model(ClipBoardStorage &clipBoardStorage);
    ~Model();

    void init();

private:
    Project _project;
    Settings _settings;
    ClipBoard &_clipBoard;
};
