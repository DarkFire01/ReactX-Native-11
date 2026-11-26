nt_add_console_exe(mftcheck
    auddec.cpp
    common.cpp
    h264dec.cpp
    h264enc.cpp
    main.cpp
    mpeg2dec.cpp
    probe.cpp
    vproc.cpp)

target_link_libraries(mftcheck PRIVATE dxguid ole32 mfplat mfuuid strmiids wmcodecdspuuid propsys)
add_dependencies(mftcheck d3d11 dxgi)
