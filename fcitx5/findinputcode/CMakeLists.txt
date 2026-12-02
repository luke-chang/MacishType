set(CMAKE_AUTOMOC ON)

add_executable(macishtype-find-input-code
    FlowLayout.cpp
    LookupWindow.cpp
    Main.cpp
    ../src/I18n.cpp
)
target_include_directories(macishtype-find-input-code PRIVATE
    "${PROJECT_SOURCE_DIR}/src")
target_compile_definitions(macishtype-find-input-code PRIVATE
    FCITX_INSTALL_LOCALEDIR="${FCITX_INSTALL_LOCALEDIR}")
target_link_libraries(macishtype-find-input-code PRIVATE
    Qt6::Widgets Qt6::DBus Fcitx5::Utils)
# Beside the addon, which finds it relative to its own library.
set(find_input_code_dir "${FCITX_INSTALL_LIBDIR}/fcitx5/libexec")
install(TARGETS macishtype-find-input-code DESTINATION "${find_input_code_dir}")

# Named after the window's app id, which is how GNOME finds the window's name
# and icon; NoDisplay keeps it out of the application list.
set(desktop_id net.lukechang.inputmethod.MacishType.FindInputCode)
set(FIND_INPUT_CODE_EXEC "${find_input_code_dir}/macishtype-find-input-code")
configure_file("${desktop_id}.desktop.in"
    "${CMAKE_CURRENT_BINARY_DIR}/${desktop_id}.desktop.in" @ONLY)
fcitx5_translate_desktop_file(
    "${CMAKE_CURRENT_BINARY_DIR}/${desktop_id}.desktop.in"
    "${desktop_id}.desktop")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${desktop_id}.desktop"
    DESTINATION share/applications)
