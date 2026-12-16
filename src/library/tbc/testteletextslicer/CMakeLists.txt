add_executable(testteletextslicer
    testteletextslicer.cpp
)

target_link_libraries(testteletextslicer PRIVATE Qt::Core tbc-library)

add_test(NAME testteletextslicer COMMAND testteletextslicer)
