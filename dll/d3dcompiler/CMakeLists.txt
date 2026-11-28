# One set of sources, built once per d3dcompiler version it stands in for
foreach(_version 47 43)
    set(_target d3dcompiler_${_version})
    nt_add_usermode_dll(${_target}
        DEF d3dcompiler_${_version}.def
        SOURCES
            compile.cpp
            compress.cpp
            container.cpp
            disasm.cpp
            main.cpp
            reflect.cpp)

    target_compile_definitions(${_target} PRIVATE DC_COMPILER_VERSION=${_version})
    target_link_libraries(${_target} PRIVATE vkd3dshader rxcommon dxguid)
    set_target_properties(${_target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
endforeach()
