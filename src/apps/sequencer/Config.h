#pragma once

#include "SystemConfig.h"

// Version tag
#define CONFIG_VERSION_MAGIC            0xfadebabe
#define CONFIG_VERSION_NAME             "PER|FORMER SEQUENCER"
#define CONFIG_VERSION_MAJOR            0
#define CONFIG_VERSION_MINOR            0
#define CONFIG_VERSION_REVISION         1

// Task priorities
#define CONFIG_DRIVER_TASK_PRIORITY     5
#define CONFIG_ENGINE_TASK_PRIORITY     4
#define CONFIG_USBH_TASK_PRIORITY       3
#define CONFIG_UI_TASK_PRIORITY         2
#define CONFIG_FILE_TASK_PRIORITY       1
#define CONFIG_PROFILER_TASK_PRIORITY   0

// Task stack sizes
#define CONFIG_DRIVER_TASK_STACK_SIZE   1024
#define CONFIG_ENGINE_TASK_STACK_SIZE   4096
#define CONFIG_USBH_TASK_STACK_SIZE     2048
#define CONFIG_UI_TASK_STACK_SIZE       4096
// file task: worst case about 2.35 KB (static analysis of the call graph: project load 2076 B + task entry + a
// context switch with FPU registers; measured high-water mark on hardware 2112 B), 3 KB leaves ~700 B margin
#define CONFIG_FILE_TASK_STACK_SIZE     3072
#define CONFIG_PROFILER_TASK_STACK_SIZE 2048

// Settings flash storage
#define CONFIG_SETTINGS_FLASH_SECTOR    3
#define CONFIG_SETTINGS_FLASH_ADDR      0x0800C000

// Parts per quarter note
#define CONFIG_PPQN                     192

// Sequence parts per quarter note resolution
#define CONFIG_SEQUENCE_PPQN            48

// Default UI frames per second
#define CONFIG_DEFAULT_UI_FPS           50

// CV/Gate channels
#define CONFIG_CHANNEL_COUNT            8

// CV inputs
#define CONFIG_CV_INPUT_CHANNELS        4

// CV outputs
#define CONFIG_CV_OUTPUT_CHANNELS       8

// Model
#define CONFIG_PATTERN_COUNT            16
#define CONFIG_SNAPSHOT_COUNT           1
#define CONFIG_SONG_SLOT_COUNT          64
#define CONFIG_TRACK_COUNT              8
#define CONFIG_STEP_COUNT               64
#define CONFIG_ROUTE_COUNT              16
#define CONFIG_MIDI_OUTPUT_COUNT        16
#define CONFIG_USER_SCALE_COUNT         4
#define CONFIG_USER_SCALE_SIZE          32

// MIDI recording into sequences (doc/GATE_FREEZE_SPEC.md, 3): set to 1 to bring back
// live record, step record and setting a held step's note from a played MIDI note.
// MIDI/CV tracks, MIDI monitoring, the arp keyboard, MIDI routes, sync and mux MIDI are not affected.
#define CONFIG_MIDI_RECORDING           0

// Note monitoring (doc/GATE_FREEZE_RATIOS_SPEC.md, 2): set to 1 to bring back the Monitor Mode setting, live
// monitoring (incoming MIDI and CV/Gate input notes played by the selected track) and step monitoring (a held step
// played while stopped, Curve CV included). Off: the saved Monitor Mode is ignored and loaded as Off.
// MIDI/CV tracks, the arp keyboard, mux MIDI, octa freeze, clock and transport are not affected.
#define CONFIG_NOTE_MONITORING          0


// Mux debug (MuxSlave "stops reacting" investigation): set to 0 to remove the MUX mode (F5) of the Monitor page
// (page + S8), which shows the mux receive / send counters live. The counters themselves are always kept.
#define CONFIG_ENABLE_MUX_DEBUG         1

// Asteroids easter egg (Project page, page + S16): removed to save RAM and flash. To bring it back, define this
// and add asteroids/Asteroids.cpp and ui/pages/AsteroidsPage.cpp back to CMakeLists.txt.
// #define CONFIG_ENABLE_ASTEROIDS
// #define CONFIG_ENABLE_INTRO
