set(_clips "${CMAKE_SOURCE_DIR}/tests/maketestclips")

# The pattern comes from the clip generator, so the A/V clip it writes shows the same frames
nt_add_console_exe(mfenginecheck
    main.cpp
    clips.cpp
    engine.cpp
    evr.cpp
    ${_clips}/pattern.cpp)

target_include_directories(mfenginecheck PRIVATE ${_clips})
target_link_libraries(mfenginecheck PRIVATE
    d3d11.lib dxgi.lib d3d9.lib mfplat.lib mf.lib mfreadwrite.lib mfuuid.lib strmiids.lib
    ole32 oleaut32 user32 windowscodecs uuid)
add_dependencies(mfenginecheck mfmediaengine evr)
