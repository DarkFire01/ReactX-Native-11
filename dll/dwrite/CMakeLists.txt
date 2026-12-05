# One source tree for dwrite.dll and DWriteCore.dll; each entry file picks the module's behavior
nt_add_usermode_lib(dwrite_common
        facetables.cpp
        fallback.cpp
        factory.cpp
        factorymisc.cpp
        family_stubs.cpp
        factory_stubs.cpp
        fontface.cpp
        fontface_stubs.cpp
        font_stubs.cpp
        fontfile.cpp
        fontgdi.cpp
        fontmode.cpp
        fontreference.cpp
        fontresource.cpp
        gdiinterop.cpp
        glyphraster.cpp
        glyphrun.cpp
        gpos.cpp
        collection.cpp
        collection1.cpp
        collection_stubs.cpp
        hinter.cpp
        layoutengine.cpp
        linebreak.cpp
        names.cpp
        params.cpp
        params_stubs.cpp
        scan.cpp
        sfnt.cpp
        stylenames.cpp
        textformat.cpp
        textlayout.cpp
        variations.cpp)

target_link_libraries(dwrite_common PUBLIC rxcommon user32 advapi32 dxguid)

nt_add_usermode_dll(dwrite
    DEF dwrite.def
    SOURCES
        dwmain.cpp)

target_link_libraries(dwrite PRIVATE dwrite_common)

nt_add_usermode_dll(DWriteCore
    DEF dwritecore.def
    SOURCES
        dwcore.cpp)

target_link_libraries(DWriteCore PRIVATE dwrite_common)

set_target_properties(dwrite DWriteCore PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
