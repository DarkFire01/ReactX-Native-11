nt_add_usermode_dll(d3dcompiler_47
    DEF d3dcompiler_47.def
    SOURCES
        blob.cpp
        checksum.cpp
        compile.cpp
        compress.cpp
        container.cpp
        diag.cpp
        directive.cpp
        double.cpp
        disasm.cpp
        disasm4.cpp
        disasm9.cpp
        disasmfx.cpp
        disasminfo.cpp
        disasmpdb.cpp
        disasmtext.cpp
        disasmtrace.cpp
        dxbcgen.cpp
        effect.cpp
        effect9.cpp
        effect9expr.cpp
        effect9state.cpp
        effectassign.cpp
        effectexpr.cpp
        effectlink.cpp
        effectparse.cpp
        effectstate.cpp
        effectwrite.cpp
        graph.cpp
        hsphase.cpp
        include.cpp
        intrin.cpp
        lexer.cpp
        libreflect.cpp
        link9.cpp
        linkcode.cpp
        linker.cpp
        linkgraph.cpp
        lower.cpp
        module.cpp
        opt.cpp
        parse.cpp
        parts.cpp
        preproc.cpp
        preprocess.cpp
        rdef.cpp
        reflect.cpp
        sema.cpp
        sm2gen.cpp
        sm4decode.cpp
        sm4gen.cpp
        spdbgen.cpp
        spdbmsf.cpp
        spdbsite.cpp
        stubs.cpp
        tbuffer.cpp
        types.cpp
        vector.cpp)

target_link_libraries(d3dcompiler_47 PRIVATE dxguid uuid)

# Kept out of bin/ itself so the tests beside it load the system compiler unless asked
set_target_properties(d3dcompiler_47 PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
