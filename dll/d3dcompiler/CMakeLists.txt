# One source tree for every d3dcompiler_NN; version.cpp picks the behavior of each
nt_add_usermode_lib(d3dcompiler_core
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
        oldapi.cpp
        opt.cpp
        parse.cpp
        parts.cpp
        preproc.cpp
        preprocess.cpp
        rdef.cpp
        reflect.cpp
        reflect10.cpp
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

target_link_libraries(d3dcompiler_core PUBLIC dxguid uuid)

function(add_d3dcompiler_version VERSION FILE_VERSION DESCRIPTION)
    set(_target d3dcompiler_${VERSION})
    # x86 builds of 40 and later number a few exports differently
    set(_def ${_target}.def)
    if(NT_ARCH STREQUAL "x86" AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${_target}_x86.def)
        set(_def ${_target}_x86.def)
    endif()
    set(_numbers "")
    string(REPLACE "." ";" _parts ${FILE_VERSION})
    foreach(_part ${_parts})
        math(EXPR _part "${_part}")
        list(APPEND _numbers ${_part})
    endforeach()
    string(REPLACE ";" "," _numbers "${_numbers}")
    nt_add_usermode_dll(${_target}
        DEF ${_def}
        SOURCES
            version.cpp
            d3dcompiler.rc)
    target_compile_definitions(${_target} PRIVATE
        HC_COMPILER_VERSION=${VERSION}
        HC_RC_VERSION=${_numbers}
        HC_RC_VERSION_TEXT="${FILE_VERSION}"
        HC_RC_DESCRIPTION="${DESCRIPTION}"
        HC_RC_NAME="${_target}.dll")
    target_link_libraries(${_target} PRIVATE d3dcompiler_core)

    # Kept out of bin/ itself so the tests beside it load the system compiler unless asked
    set_target_properties(${_target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
endfunction()

add_d3dcompiler_version(33 9.18.904.0015 "Microsoft Direct3D")
add_d3dcompiler_version(34 9.19.949.0046 "Microsoft Direct3D")
add_d3dcompiler_version(35 9.19.949.1104 "Microsoft Direct3D")
add_d3dcompiler_version(36 9.19.949.2111 "Microsoft Direct3D")
add_d3dcompiler_version(37 9.22.949.2248 "Microsoft Direct3D")
add_d3dcompiler_version(38 9.23.949.2378 "Microsoft Direct3D")
add_d3dcompiler_version(39 9.24.949.2307 "Microsoft Direct3D")
add_d3dcompiler_version(40 9.24.950.2656 "Direct3D HLSL Compiler")
add_d3dcompiler_version(41 9.26.952.2844 "Direct3D HLSL Compiler")
add_d3dcompiler_version(42 9.27.952.3022 "Direct3D HLSL Compiler")
add_d3dcompiler_version(43 9.29.952.3111 "Direct3D HLSL Compiler")
if(NT_ARCH STREQUAL "x86")
    add_d3dcompiler_version(46 9.30.9200.20499 "Direct3D HLSL Compiler")
else()
    add_d3dcompiler_version(46 9.30.9200.20546 "Direct3D HLSL Compiler")
endif()
add_d3dcompiler_version(47 10.0.26100.9974 "Direct3D HLSL Compiler")
