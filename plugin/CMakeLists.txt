set(PLUGIN_NAME "trayiconplugin")
set(LIB_NAME "trayicon")

add_library(${PLUGIN_NAME} SHARED ${PLUGIN_NAME}.cpp ${LIB_NAME}.cpp scriptconfig.cpp configmigration.cpp rules.cpp nativetray.cpp applicationidentity.cpp translation.cpp sessiontermination.cpp)
find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS DBus Gui Qml Widgets Concurrent LinguistTools)
find_package(KF6 ${KF6_MIN_VERSION} REQUIRED COMPONENTS Config CoreAddons KCMUtils StatusNotifierItem Service XmlGui ColorScheme I18n)

target_link_libraries(${PLUGIN_NAME} PRIVATE
    Qt6::Qml
    Qt6::Concurrent
    KF6::I18n
    Qt6::DBus
    Qt6::Gui
    Qt6::Widgets
    KF6::ConfigCore
    KF6::CoreAddons
    KF6::KCMUtils
    KF6::XmlGui
    KF6::StatusNotifierItem
    KF6::Service
    ${CMAKE_DL_LIBS}
)

install(TARGETS ${PLUGIN_NAME} DESTINATION ${KDE_INSTALL_QMLDIR}/io/github/phobosk/windows2tray)
install(FILES qmldir DESTINATION ${KDE_INSTALL_QMLDIR}/io/github/phobosk/windows2tray)

add_library(kcm_windows2tray MODULE configmodule.cpp configmigration.cpp rules.cpp configbackup.cpp nativetray.cpp applicationidentity.cpp translation.cpp)
set_target_properties(kcm_windows2tray PROPERTIES PREFIX "")
# Keep resident legacy plugins from interposing identically named C++ classes.
set_target_properties(${PLUGIN_NAME} kcm_windows2tray PROPERTIES
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN YES)
target_link_libraries(kcm_windows2tray PRIVATE
    Qt6::Widgets Qt6::DBus Qt6::Concurrent KF6::I18n KF6::ColorScheme KF6::KCMUtils KF6::ConfigCore KF6::CoreAddons KF6::Service
)
install(TARGETS kcm_windows2tray DESTINATION ${KDE_INSTALL_PLUGINDIR}/kwin/effects/configs)

# Keep KWin's version-specific ABI out of the QML plugin. This optional adapter
# is inspected before loading and only used with the exact SDK version it targets.
option(BUILD_SESSION_TERMINATION "Build native Wayland close/logout support when the KWin SDK is available" ON)
if(BUILD_SESSION_TERMINATION)
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles("#include <sys/socket.h>
#include <sys/ioctl.h>
#include <linux/pidfd.h>
#include <sys/syscall.h>
int main() { pidfd_info info{}; unsigned long request = PIDFD_GET_INFO; int option = SO_PEERPIDFD; long signal = SYS_pidfd_send_signal; return request && option && signal && sizeof(info) ? 0 : 1; }"
        WINDOWS2TRAY_HAVE_PIDFD_API)
    set(_windows2tray_module_path "${CMAKE_MODULE_PATH}")
    find_package(KWin 6.8 QUIET)
    set(CMAKE_MODULE_PATH "${_windows2tray_module_path}")
    if(KWin_FOUND AND WINDOWS2TRAY_HAVE_PIDFD_API)
        find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Quick)
        find_package(KF6WindowSystem ${KF6_MIN_VERSION} REQUIRED)
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/sessionprocess-metadata.json" "{\"KWinVersion\": \"${KWin_VERSION}\"}\n")
        add_library(sessionprocess MODULE sessionprocess.cpp sessionpeer.cpp)
        set_target_properties(sessionprocess PROPERTIES PREFIX ""
            CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN YES)
        target_include_directories(sessionprocess PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
        target_link_libraries(sessionprocess PRIVATE KWin::kwin)
        target_link_options(sessionprocess PRIVATE "-Wl,--no-undefined")
        install(TARGETS sessionprocess DESTINATION ${KDE_INSTALL_QMLDIR}/io/github/phobosk/windows2tray)
    else()
        message(STATUS "KWin 6.8+ SDK or Linux 6.13+ process-handle headers unavailable; native close/logout adapter is disabled (ordinary tray and window features remain available)")
    endif()
endif()

target_compile_definitions(${PLUGIN_NAME} PRIVATE WINDOWS2TRAY_HAS_SESSION_PROCESS=$<TARGET_EXISTS:sessionprocess>)
target_compile_definitions(kcm_windows2tray PRIVATE WINDOWS2TRAY_HAS_SESSION_PROCESS=$<TARGET_EXISTS:sessionprocess>)

# Optional, short-lived X11 worker for stale XEmbed containers inside Wayland sessions.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(TRAY_RECOVERY QUIET IMPORTED_TARGET xcb xcb-shape xcb-res)
    if(TRAY_RECOVERY_FOUND)
        add_executable(windows2tray-tray-recovery trayrecovery.cpp)
        target_link_libraries(windows2tray-tray-recovery PRIVATE PkgConfig::TRAY_RECOVERY)
        install(TARGETS windows2tray-tray-recovery DESTINATION ${KDE_INSTALL_QMLDIR}/io/github/phobosk/windows2tray)
    endif()
endif()

foreach(target trayiconplugin kcm_windows2tray)
    target_compile_definitions(${target} PRIVATE WINDOWS2TRAY_HAS_TRAY_RECOVERY=$<TARGET_EXISTS:windows2tray-tray-recovery>)
endforeach()

qt_add_lrelease(trayiconplugin TS_FILES "${CMAKE_SOURCE_DIR}/translations/windows2tray_bg.ts" QM_FILES_OUTPUT_VARIABLE TRANSLATION_FILES)
install(FILES ${TRANSLATION_FILES} DESTINATION ${KDE_INSTALL_DATADIR}/kwin-windows2tray/translations)

