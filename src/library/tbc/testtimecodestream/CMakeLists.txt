add_executable(testtimecodestream
    testtimecodestream.cpp
)

target_link_libraries(testtimecodestream PRIVATE Qt::Core tbc-library)

add_test(NAME testtimecodestream COMMAND testtimecodestream)
