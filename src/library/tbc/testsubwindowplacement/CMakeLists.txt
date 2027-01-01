# Headless regression test for tbc::ui::centerDialogOverParent: a sub-window
# opens over its parent's window, on the monitor that window is on, with two
# monitors laid out like a real desk (one above the other, not aligned).
add_executable(testsubwindowplacement
    testsubwindowplacement.cpp
)

target_link_libraries(testsubwindowplacement PRIVATE
    Qt::Core Qt::Gui Qt::Widgets
    tbc-library
)

# The test asks for the offscreen platform itself (it needs two screens), so
# no display is required (CI runners, Nix sandbox builds).
add_test(NAME testsubwindowplacement COMMAND testsubwindowplacement)
