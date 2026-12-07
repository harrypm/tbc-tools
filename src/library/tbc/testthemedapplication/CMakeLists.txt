# Headless regression test for tbc::ui::ThemedApplication: applying or
# re-asserting a stock theme must settle (no ApplicationPaletteChange churn at
# idle) and a foreign palette change must still be re-asserted.
add_executable(testthemedapplication
    testthemedapplication.cpp
)

target_link_libraries(testthemedapplication PRIVATE
    Qt::Core Qt::Gui Qt::Widgets
    tbc-library
)

add_test(NAME testthemedapplication COMMAND testthemedapplication)
# Headless: no display required (CI runners, Nix sandbox builds).
set_tests_properties(testthemedapplication PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
