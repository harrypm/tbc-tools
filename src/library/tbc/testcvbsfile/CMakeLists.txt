add_executable(testcvbsfile
    testcvbsfile.cpp
)

target_link_libraries(testcvbsfile PRIVATE Qt::Core Qt::Sql tbc-library)

add_test(NAME testcvbsfile COMMAND testcvbsfile)
