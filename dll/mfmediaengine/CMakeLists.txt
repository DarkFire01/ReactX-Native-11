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

# Plain .lib names so the Windows import libraries are used even where ReactX has a target of the same name
target_link_libraries(mfmediaengine PRIVATE rxcommon mfplat.lib mf.lib mfreadwrite.lib mfuuid d3d11 dxgi windowscodecs
    ole32 oleaut32 uuid)

set_target_properties(mfmediaengine PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
