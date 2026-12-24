cmake_minimum_required(VERSION 3.24)

project(reolink-client
    VERSION 0.3.6
    DESCRIPTION "Native Linux client for Reolink cameras and NVRs"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS
    Core Gui Widgets Qml Quick QuickControls2 Sql Multimedia Concurrent Network DBus LinguistTools Test ShaderTools)
qt_standard_project_setup(REQUIRES 6.5)

find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
    libavformat libavcodec libavutil libswscale libswresample)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(SECRET REQUIRED IMPORTED_TARGET libsecret-1)

# ---------------------------------------------------------------------------
# Core library: protocol, storage, media — everything testable without a GUI
# ---------------------------------------------------------------------------
add_library(reolink_core STATIC
    src/core/Log.h src/core/Log.cpp
    src/core/Language.h src/core/Language.cpp
    src/core/Paths.h src/core/Paths.cpp
    src/core/Database.h src/core/Database.cpp
    src/core/CredentialStore.h src/core/CredentialStore.cpp
    src/core/Notifier.h src/core/Notifier.cpp
    src/core/Updater.h src/core/Updater.cpp
    src/core/SingleInstance.h src/core/SingleInstance.cpp
    src/protocol/Json.h
    src/protocol/ReolinkApi.h src/protocol/ReolinkApi.cpp
    src/protocol/ReolinkHttpClient.h src/protocol/ReolinkHttpClient.cpp
    src/protocol/BcCrypto.h src/protocol/BcCrypto.cpp
    src/protocol/BaichuanClient.h src/protocol/BaichuanClient.cpp
    src/protocol/BaichuanControl.h src/protocol/BaichuanControl.cpp
    src/protocol/BaichuanPtz.h src/protocol/BaichuanPtz.cpp
    src/protocol/BaichuanSettings.h src/protocol/BaichuanSettings.cpp
    src/protocol/BaichuanRecording.h src/protocol/BaichuanRecording.cpp
    src/protocol/BaichuanSession.h src/protocol/BaichuanSession.cpp
    src/device/DeviceManager.h src/device/DeviceManager.cpp
    src/device/NativePtzLink.h src/device/NativePtzLink.cpp
    src/device/DeviceDiscovery.h src/device/DeviceDiscovery.cpp
    src/device/EventManager.h src/device/EventManager.cpp
    src/media/StreamPlayer.h src/media/StreamPlayer.cpp
    src/media/ClipExporter.h src/media/ClipExporter.cpp
    src/media/BcMediaParser.h src/media/BcMediaParser.cpp
)
target_include_directories(reolink_core PUBLIC src third_party)
target_link_libraries(reolink_core PUBLIC
    Qt6::Core Qt6::Gui Qt6::Sql Qt6::Multimedia Qt6::Concurrent Qt6::Network Qt6::DBus
    PkgConfig::FFMPEG PkgConfig::CURL PkgConfig::SECRET)

# ---------------------------------------------------------------------------
# Application
# ---------------------------------------------------------------------------
qt_add_executable(reolink-client src/main.cpp src/ui/TrayIcon.h src/ui/TrayIcon.cpp
    src/ui/AppControl.h src/ui/AppControl.cpp)

set(APP_QML_FILES
    src/ui/qml/Main.qml
    src/ui/qml/Theme.qml
    src/ui/qml/components/SideBar.qml
    src/ui/qml/components/NavBar.qml
    src/ui/qml/components/ThemedMenu.qml
    src/ui/qml/components/ThemedMenuItem.qml
    src/ui/qml/components/ThemedMenuSeparator.qml
    src/ui/qml/components/LivePane.qml
    src/ui/qml/components/PlaybackPane.qml
    src/ui/qml/components/PtzPad.qml
    src/ui/qml/components/PtzStick.qml
    src/ui/qml/components/PtzPanel.qml
    src/ui/qml/components/Timeline.qml
    src/ui/qml/components/MonthCalendar.qml
    src/ui/qml/components/SettingRow.qml
    src/ui/qml/components/SettingsCard.qml
    src/ui/qml/components/SettingsItem.qml
    src/ui/qml/components/ToggleSwitch.qml
    src/ui/qml/components/CameraComboBox.qml
    src/ui/qml/components/DoorbellOverlay.qml
    src/ui/qml/components/PoppedWindow.qml
    src/ui/qml/components/LogWindow.qml
    src/ui/qml/components/FisheyeView.qml
    src/ui/qml/pages/LiveViewPage.qml
    src/ui/qml/pages/PlaybackPage.qml
    src/ui/qml/pages/EventsPage.qml
    src/ui/qml/pages/DeviceSettingsPage.qml
    src/ui/qml/dialogs/AddDeviceDialog.qml
    src/ui/qml/dialogs/PropertiesDialog.qml
    src/ui/qml/dialogs/UserEditDialog.qml
    src/ui/qml/dialogs/ConfirmDialog.qml
    src/ui/qml/dialogs/NoticeDialog.qml
    src/ui/qml/dialogs/ExportDialog.qml
    src/ui/qml/dialogs/DetectionZoneDialog.qml
    src/ui/qml/dialogs/ScheduleDialog.qml
)
# Strip the src/ui/qml/ prefix so module paths are clean (Main.qml, pages/..., etc.)
foreach(qml_file IN LISTS APP_QML_FILES)
    string(REPLACE "src/ui/qml/" "" qml_alias "${qml_file}")
    set_source_files_properties(${qml_file} PROPERTIES QT_RESOURCE_ALIAS "${qml_alias}")
endforeach()
set_source_files_properties(src/ui/qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(reolink-client
    URI ReolinkApp
    VERSION 1.0
    QML_FILES ${APP_QML_FILES}
)

# Fisheye dewarp shader → compiled .qsb, exposed under the module's qml resource
# path so FisheyeView can reference it as qrc:/qt/qml/ReolinkApp/shaders/...
qt_add_shaders(reolink-client "reolink_shaders"
    PREFIX "/qt/qml/ReolinkApp"
    FILES src/ui/shaders/dewarp.frag
    OUTPUTS shaders/dewarp.frag.qsb
)

# App-icon PNGs, embedded so main.cpp can set the window/taskbar icon from
# :/icons/reolink-<size>.png without depending on an installed theme or the
# Qt SVG plugin. BASE strips the path so the alias is just the file name.
qt_add_resources(reolink-client "app_icons"
    PREFIX "/icons"
    BASE "packaging/icons"
    FILES
        packaging/icons/reolink-16.png
        packaging/icons/reolink-24.png
        packaging/icons/reolink-32.png
        packaging/icons/reolink-48.png
        packaging/icons/reolink-64.png
        packaging/icons/reolink-128.png
        packaging/icons/reolink-256.png
)
# Toolbar icons (Material Symbols Rounded, Apache-2.0; see src/ui/icons/README.md),
# white PNGs at 1x/2x/3x tinted at runtime: :/icons/ui/<name>.png.
file(GLOB UI_ICON_PNGS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "src/ui/icons/*.png")
qt_add_resources(reolink-client "ui_icons"
    PREFIX "/icons/ui"
    BASE "src/ui/icons"
    FILES ${UI_ICON_PNGS}
)

target_link_libraries(reolink-client PRIVATE reolink_core Qt6::QuickControls2 Qt6::Widgets)

qt_add_translations(reolink-client
    TS_FILES i18n/reolink-client_en.ts i18n/reolink-client_es.ts i18n/reolink-client_de.ts i18n/reolink-client_ru.ts
    LUPDATE_OPTIONS -no-obsolete)

install(TARGETS reolink-client RUNTIME DESTINATION bin)
install(FILES packaging/io.github.todesengelx.ReolinkLinux.desktop
        DESTINATION share/applications)
install(FILES packaging/io.github.todesengelx.ReolinkLinux.metainfo.xml
        DESTINATION share/metainfo)
install(FILES packaging/io.github.todesengelx.ReolinkLinux.svg
        DESTINATION share/icons/hicolor/scalable/apps)
# Rasterized icon sizes for the hicolor theme (desktop menus, dock, tray) —
# installed under the theme's app-id name so the .desktop Icon= key resolves.
foreach(sz 16 24 32 48 64 128 256 512)
    install(FILES packaging/icons/reolink-${sz}.png
            DESTINATION share/icons/hicolor/${sz}x${sz}/apps
            RENAME io.github.todesengelx.ReolinkLinux.png)
endforeach()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()
foreach(t IN ITEMS test_protocol test_database test_singleinstance test_tls test_baichuan test_rtsp_teardown test_logging test_events)
    qt_add_executable(${t} tests/${t}.cpp)
    target_link_libraries(${t} PRIVATE reolink_core Qt6::Test)
    add_test(NAME ${t} COMMAND ${t})
    set_tests_properties(${t} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endforeach()
# test_tls stands up a TLS server and drives a real FFmpeg open on a worker
# thread; it needs longer than the default and its own network permission.
set_tests_properties(test_tls PROPERTIES TIMEOUT 90)
