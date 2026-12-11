add_executable(testpictureanalysis
    testpictureanalysis.cpp
    ../pictureanalysis.cpp
)

target_include_directories(testpictureanalysis PRIVATE
    ..
)

target_link_libraries(testpictureanalysis PRIVATE
    Qt::Core
)

add_test(NAME testpictureanalysis COMMAND testpictureanalysis)
