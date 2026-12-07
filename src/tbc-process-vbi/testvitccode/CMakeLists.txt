add_executable(testvitccode
    testvitccode.cpp
    ../vitccode.cpp
)

target_include_directories(testvitccode PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(testvitccode PRIVATE Qt::Core tbc-library)

add_test(NAME testvitccode COMMAND testvitccode)
