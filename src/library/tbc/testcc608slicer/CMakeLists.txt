add_executable(testcc608slicer
    testcc608slicer.cpp
)

target_link_libraries(testcc608slicer PRIVATE Qt::Core tbc-library)

add_test(NAME testcc608slicer COMMAND testcc608slicer)
