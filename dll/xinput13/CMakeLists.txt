# One source tree, three libraries: XInput 1.1 and 1.2 are 1.3 with fewer features
set(XINPUT13_SOURCES
    api.cpp
    answers.cpp
    core.cpp
    ../xinput/device.cpp
    ../xinput/driver.cpp
    ../xinput/interface.cpp
    ../xinput/keystroke.cpp)

foreach(XINPUT13_REVISION 1 2 3)
    set(XINPUT13_TARGET xinput1_${XINPUT13_REVISION})

    nt_add_usermode_dll(${XINPUT13_TARGET}
        DEF ${XINPUT13_TARGET}.def
        SOURCES ${XINPUT13_SOURCES})

    target_compile_definitions(${XINPUT13_TARGET} PRIVATE XI_REVISION=1${XINPUT13_REVISION})
    target_link_libraries(${XINPUT13_TARGET} PRIVATE setupapi)
    set_target_properties(${XINPUT13_TARGET} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
endforeach()
