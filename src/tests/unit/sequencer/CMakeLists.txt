include_directories(../../../apps/sequencer)

register_test(TestCurve TestCurve.cpp)
register_test(TestScale TestScale.cpp)

# tests that need the complete sequencer (simulator only)
if(${PLATFORM} STREQUAL "sim")
    register_test(TestMuxSection TestMuxSection.cpp)
    target_link_libraries(TestMuxSection sequencer_shared)

    register_test(TestMuxEngine TestMuxEngine.cpp)
    target_link_libraries(TestMuxEngine sequencer_shared)

    register_test(TestMidiParser TestMidiParser.cpp)
    target_link_libraries(TestMidiParser sequencer_shared)

    register_test(TestSdRandom TestSdRandom.cpp)
    target_link_libraries(TestSdRandom sequencer_shared)
endif()
