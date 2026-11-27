nt_add_usermode_dll(mfmediaengine
    DEF mfmediaengine.def
    SOURCES
        canplay.cpp
        engine.cpp
        extensions.cpp
        factory.cpp
        main.cpp
        objects.cpp
        output.cpp
        pipeline.cpp)

target_link_libraries(mfmediaengine PRIVATE rxcommon mfplat mf mfreadwrite mfuuid d3d11 dxgi windowscodecs
    ole32 oleaut32 uuid)

set_target_properties(mfmediaengine PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
