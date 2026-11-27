nt_add_usermode_dll(evr
    DEF evr.def
    SOURCES
        filter.cpp
        guids.cpp
        main.cpp
        mixer.cpp
        presenter.cpp
        sample.cpp)

# Plain .lib names so the Windows import libraries are used even where ReactX has a target of the same name
target_link_libraries(evr PRIVATE rxcommon mfplat.lib mfuuid strmiids d3d9 ole32 uuid advapi32 user32)

set_target_properties(evr PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
