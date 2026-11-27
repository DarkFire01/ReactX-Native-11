nt_add_usermode_dll(msvproc
    DEF msvproc.def
    SOURCES
        d3dpath.cpp
        formats.cpp
        helpers.cpp
        main.cpp
        pixels.cpp
        videoproc.cpp)

target_link_libraries(msvproc PRIVATE rxcommon mfplat mfuuid dxguid ole32 runtimeobject)

set_target_properties(msvproc PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
