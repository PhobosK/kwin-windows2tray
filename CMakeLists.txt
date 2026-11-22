cmake_minimum_required(VERSION 3.19)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_CURRENT_BINARY_DIR)
    message(FATAL_ERROR "Use an out-of-source build: cmake -B build -S .")
endif()

option(CMAKE_EXPORT_COMPILE_COMMANDS "Generate compile_commands.json" ON)
project(kwin-windows2tray LANGUAGES CXX)

# Set a version here, or leave empty to use Git or metadata. -D takes precedence.
if(NOT WINDOWS2TRAY_VERSION)
    set(WINDOWS2TRAY_VERSION "")
endif()

option(BUILD_PLUGIN "Build the plugin" ON)
option(INSTALL_SCRIPT "Install KWin Script" ON)
option(PACKAGE_SCRIPT "Package KWin Script" OFF)

set(QT_MIN_VERSION "6.6.0")
set(KF6_MIN_VERSION "6.0.0")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(ECM ${KF6_MIN_VERSION} REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})
include(KDEInstallDirs)

# Use a release tag only when it identifies this checkout. An ancestor may belong to the old project.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/package/metadata.json" METADATA)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/package/metadata.json")
string(JSON PLUGIN_ID GET "${METADATA}" KPlugin Id)
if(NOT WINDOWS2TRAY_VERSION AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    find_package(Git QUIET)
    if(Git_FOUND)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" describe --tags --exact-match --match "v[0-9]*.[0-9]*.[0-9]*" --match "[0-9]*.[0-9]*.[0-9]*"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            RESULT_VARIABLE GIT_RESULT
            OUTPUT_VARIABLE WINDOWS2TRAY_VERSION
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(GIT_RESULT EQUAL 0)
            string(REGEX REPLACE "^v" "" WINDOWS2TRAY_VERSION "${WINDOWS2TRAY_VERSION}")
        else()
            set(WINDOWS2TRAY_VERSION "")
        endif()
    endif()
endif()
if(NOT WINDOWS2TRAY_VERSION)
    string(JSON WINDOWS2TRAY_VERSION GET "${METADATA}" KPlugin Version)
endif()
if(NOT WINDOWS2TRAY_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+([-+][A-Za-z0-9-][A-Za-z0-9.+-]*)?$")
    message(FATAL_ERROR "Invalid version: '${WINDOWS2TRAY_VERSION}'")
endif()

# Keep generated metadata and staged script resources in a build-owned directory.
string(JSON METADATA SET "${METADATA}" KPlugin Version "\"${WINDOWS2TRAY_VERSION}\"")
set(script_stage "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/windows2tray-script")
file(CONFIGURE OUTPUT "${script_stage}/metadata.json" CONTENT "@METADATA@\n" @ONLY)
message(STATUS "Plugin Id: ${PLUGIN_ID}")
message(STATUS "Version: ${WINDOWS2TRAY_VERSION}")

if(INSTALL_SCRIPT OR PACKAGE_SCRIPT)
    set(script_manifest "${CMAKE_CURRENT_SOURCE_DIR}/source-files.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${script_manifest}")
    file(STRINGS "${script_manifest}" script_files REGEX "^package/contents/")
    if(NOT "package/contents/ui/main.qml" IN_LIST script_files)
        message(FATAL_ERROR "Missing KWin script entry point in ${script_manifest}: package/contents/ui/main.qml")
    endif()
    set(SCRIPT_INSTALL_DIR "${KDE_INSTALL_DATADIR}/kwin/scripts/${PLUGIN_ID}")
    foreach(source_file IN LISTS script_files)
        string(REGEX REPLACE "^package/" "" relative_file "${source_file}")
        get_filename_component(directory "${relative_file}" DIRECTORY)
        if(INSTALL_SCRIPT)
            install(FILES "${source_file}" DESTINATION "${SCRIPT_INSTALL_DIR}/${directory}")
        endif()
        if(PACKAGE_SCRIPT)
            list(APPEND script_directories "${directory}")
            list(APPEND script_copy_commands COMMAND "${CMAKE_COMMAND}" -E copy
                "${CMAKE_CURRENT_SOURCE_DIR}/${source_file}" "${relative_file}")
        endif()
    endforeach()
endif()

if(INSTALL_SCRIPT)
    install(FILES "${script_stage}/metadata.json" DESTINATION "${SCRIPT_INSTALL_DIR}")
endif()

if(PACKAGE_SCRIPT)
    set(SCRIPT_FILE "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}-v${WINDOWS2TRAY_VERSION}.kwinscript")
    list(REMOVE_DUPLICATES script_directories)
    add_custom_command(OUTPUT "${SCRIPT_FILE}"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf contents
        COMMAND "${CMAKE_COMMAND}" -E make_directory ${script_directories}
        ${script_copy_commands}
        COMMAND "${CMAKE_COMMAND}" -E tar cf "${SCRIPT_FILE}.tmp" --format=zip metadata.json contents
        COMMAND "${CMAKE_COMMAND}" -E rename "${SCRIPT_FILE}.tmp" "${SCRIPT_FILE}"
        DEPENDS "${script_manifest}" "${script_stage}/metadata.json" ${script_files}
        WORKING_DIRECTORY "${script_stage}"
        COMMENT "Generating ${SCRIPT_FILE}"
        VERBATIM
    )
    add_custom_target(kwinscript ALL DEPENDS "${SCRIPT_FILE}")
endif()

if(BUILD_PLUGIN OR INSTALL_SCRIPT)
    add_subdirectory(data)
endif()

if(BUILD_PLUGIN)
    include(KDECMakeSettings)
    add_subdirectory(plugin)
    add_subdirectory(handbook)
endif()
