nt_add_usermode_dll(mfreadwrite
    DEF mfreadwrite.def
    SOURCES
        main.cpp
        mediatype.cpp
        reader.cpp
        readerstream.cpp
        transform.cpp
        writer.cpp
        writerstream.cpp)

# Plain .lib names so the Windows import libraries are used even where ReactX has a target of the same name
target_link_libraries(mfreadwrite PRIVATE
    rxmfshared mfplat.lib mf.lib mfuuid.lib strmiids.lib wmcodecdspuuid.lib ole32 oleaut32 propsys)

set_target_properties(mfreadwrite PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
