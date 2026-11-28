nt_add_usermode_dll(d3dcompiler_47
    DEF d3dcompiler_47.def
    SOURCES
        blob.cpp
        checksum.cpp
        container.cpp
        diag.cpp
        directive.cpp
        disasm.cpp
        disasm4.cpp
        disasm9.cpp
        disasminfo.cpp
        disasmpdb.cpp
        disasmtext.cpp
        include.cpp
        lexer.cpp
        parts.cpp
        preproc.cpp
        preprocess.cpp
        rdef.cpp
        reflect.cpp
        sm4decode.cpp
        stubs.cpp)

target_link_libraries(d3dcompiler_47 PRIVATE dxguid uuid)

# Kept out of bin/ itself so the tests beside it load the system compiler unless asked
set_target_properties(d3dcompiler_47 PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
