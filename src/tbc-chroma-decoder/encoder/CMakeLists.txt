# For M_PI constant
add_compile_definitions(_USE_MATH_DEFINES)


# The window's icon (Graphics/make_icon.py draws the images on
# tbc-analyse's), and the Windows executable's
qt_add_resources(TBC_CHROMA_ENCODER_RESOURCES tbc-chroma-encoder.qrc)
set(TBC_CHROMA_ENCODER_ICON_RESOURCE)
if(WIN32)
    set(TBC_CHROMA_ENCODER_ICON_RESOURCE appicon.rc)
endif()

add_executable(tbc-chroma-encoder
    main.cpp
    encoder.cpp
    encoderdialog.cpp
    encoderdialog.h
    mediainput.cpp
    ntscencoder.cpp
    palencoder.cpp
    vbigenerator.cpp
    ${TBC_CHROMA_ENCODER_RESOURCES}
    ${TBC_CHROMA_ENCODER_ICON_RESOURCE}
)

target_link_libraries(tbc-chroma-encoder PRIVATE Qt::Core Qt::Gui Qt::Widgets tbc-library)
if(WIN32)
    # CommandLineToArgvW, for files dropped on the program in Explorer
    target_link_libraries(tbc-chroma-encoder PRIVATE shell32)
endif()

install(TARGETS tbc-chroma-encoder)

if(UNIX AND NOT APPLE)
    # Desktop menu entry for the encoder window, and its icon at each size
    # under the name the window looks up (QIcon::fromTheme)
    foreach(size 16 32 64 128 256)
        install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/Graphics/${size}-encoder.png
            DESTINATION share/icons/hicolor/${size}x${size}/apps
            RENAME tbc-chroma-encoder.png)
    endforeach()
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/install/tbc-chroma-encoder.desktop
        DESTINATION share/applications)
endif()

if(BUILD_TESTING)
    # VITC and CTA-608 lines from the encoder, read back with the decoders
    # tbc-process-vbi uses
    add_executable(testvbigenerator
        testvbigenerator/testvbigenerator.cpp
        encoder.cpp
        ntscencoder.cpp
        palencoder.cpp
        vbigenerator.cpp
        ../../tbc-process-vbi/vitccode.cpp
    )
    target_include_directories(testvbigenerator PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/../../tbc-process-vbi
    )
    target_link_libraries(testvbigenerator PRIVATE Qt::Core tbc-library)
    add_test(NAME testvbigenerator COMMAND testvbigenerator)

    # Video files with timecode and captions, through the encoder,
    # tbc-process-vbi and tbc-export-metadata (skipped without ffmpeg)
    add_test(
        NAME chroma-encoder-vbi
        COMMAND python3 ${CMAKE_SOURCE_DIR}/scripts/test-encoder-vbi
            --build ${CMAKE_BINARY_DIR}
            --work-dir ${CMAKE_BINARY_DIR}/test-artifacts/encoder-vbi
    )
    set_tests_properties(chroma-encoder-vbi PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 900
    )
endif()
