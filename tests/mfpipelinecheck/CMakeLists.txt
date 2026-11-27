nt_add_console_exe(mfpipelinecheck
    clips.cpp
    dump.cpp
    main.cpp
    readercheck.cpp
    resolvercheck.cpp
    sessioncheck.cpp
    sinkcheck.cpp
    sourcecheck.cpp
    topologycheck.cpp
    writercheck.cpp)

# Plain .lib names so the Windows import libraries are used even where ReactX has a target of the same name
target_link_libraries(mfpipelinecheck PRIVATE
    mfplat.lib mf.lib mfreadwrite.lib mfuuid.lib strmiids.lib wmcodecdspuuid.lib d3d11 dxgi ole32 oleaut32 propsys delayimp)

# Each module is loaded by path at startup, before the first call into it
target_link_options(mfpipelinecheck PRIVATE /DELAYLOAD:mfplat.dll /DELAYLOAD:mf.dll /DELAYLOAD:mfreadwrite.dll)

foreach(_mf_module mf mfreadwrite mfsrcsnk)
    if(TARGET ${_mf_module})
        add_dependencies(mfpipelinecheck ${_mf_module})
    endif()
endforeach()
