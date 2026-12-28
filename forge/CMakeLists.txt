# Archivist Forge (FORGE.md): the internal application that builds, installs,
# verifies, promotes and recovers Archivist installations. Its own project:
# it shares Qt and SQLite with Archivist but none of Archivist's code,
# database or startup, so it keeps working when an Archivist build doesn't.
cmake_minimum_required(VERSION 3.24)

project(ArchivistForge VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT DEFINED QT_DEPLOY_USE_PATCHELF)
    find_program(QT_DEPLOY_PATCHELF_EXECUTABLE patchelf)
    if(QT_DEPLOY_PATCHELF_EXECUTABLE)
        set(QT_DEPLOY_USE_PATCHELF ON)
    endif()
endif()

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Quick QuickControls2 Svg)
find_package(SQLite3 REQUIRED)
qt_standard_project_setup(REQUIRES 6.8)
qt_policy(SET QTP0004 NEW)

if(TARGET SQLite3::SQLite3)
    set(FORGE_SQLITE_TARGET SQLite3::SQLite3)
else()
    set(FORGE_SQLITE_TARGET SQLite::SQLite3)
endif()

# The shared management implementation: Qt Core and SQLite only. The
# window, the command line and the tests all use it.
qt_add_library(forge-core STATIC
    src/Core/forge_support.cpp src/Core/forge_support.h
    src/Core/forge_records.cpp src/Core/forge_records.h
    src/Core/forge_sources.cpp src/Core/forge_sources.h
    src/Core/forge_backup.cpp src/Core/forge_backup.h
    src/Core/forge_install.cpp src/Core/forge_install.h
    src/Core/forge_jobs.cpp src/Core/forge_jobs.h
    src/Core/forge_promotion.cpp
    src/Core/forge_service.cpp src/Core/forge_service.h
)
target_include_directories(forge-core PUBLIC src)
target_link_libraries(forge-core PUBLIC Qt6::Core ${FORGE_SQLITE_TARGET})
if(WIN32)
    target_link_libraries(forge-core PUBLIC Advapi32 User32)
endif()

# The structured interface (and the worker every long operation runs in).
qt_add_executable(archivist-forge-cli src/cli/main.cpp)
target_link_libraries(archivist-forge-cli PRIVATE forge-core)
set_target_properties(archivist-forge-cli PROPERTIES MACOSX_BUNDLE FALSE WIN32_EXECUTABLE FALSE)

# The window.
qt_add_executable(archivist-forge
    src/main.cpp
    src/App/forge_store.cpp src/App/forge_store.h
)
target_link_libraries(archivist-forge PRIVATE forge-core Qt6::Gui Qt6::Quick Qt6::QuickControls2 Qt6::Svg)
target_compile_definitions(archivist-forge PRIVATE FORGE_VERSION="${PROJECT_VERSION}")
file(GLOB_RECURSE FORGE_QML RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS qml/Forge/*.qml qml/Forge/*.js)
file(GLOB FORGE_ASSETS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS assets/*.svg)
set_source_files_properties(qml/Forge/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(archivist-forge
    URI Forge
    VERSION 1.0
    QML_FILES ${FORGE_QML}
    RESOURCES ${FORGE_ASSETS}
)
add_dependencies(archivist-forge archivist-forge-cli)

set_target_properties(archivist-forge PROPERTIES
    OUTPUT_NAME "archivist-forge"
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_BUNDLE_NAME "Archivist Forge"
    MACOSX_BUNDLE_GUI_IDENTIFIER com.archivist.forge
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    WIN32_EXECUTABLE TRUE
)
if(APPLE)
    set_target_properties(archivist-forge-cli PROPERTIES INSTALL_RPATH "@executable_path/../Frameworks")
    set(FORGE_ICNS "${CMAKE_CURRENT_SOURCE_DIR}/assets/forge.icns")
    if(EXISTS "${FORGE_ICNS}")
        set_target_properties(archivist-forge PROPERTIES MACOSX_BUNDLE_ICON_FILE forge.icns)
        target_sources(archivist-forge PRIVATE "${FORGE_ICNS}")
        set_source_files_properties("${FORGE_ICNS}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    endif()
    # The worker sits beside the window inside the bundle.
    add_custom_command(TARGET archivist-forge POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:archivist-forge-cli> $<TARGET_FILE_DIR:archivist-forge>/
        VERBATIM)
endif()
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/forge.rc")
    target_sources(archivist-forge PRIVATE assets/forge.rc)
endif()

# `cmake --install` makes a self-contained Forge (npm run forge:install).
include(GNUInstallDirs)
if(APPLE)
    install(TARGETS archivist-forge BUNDLE DESTINATION .)
    install(TARGETS archivist-forge-cli RUNTIME DESTINATION "archivist-forge.app/Contents/MacOS")
elseif(WIN32)
    install(TARGETS archivist-forge archivist-forge-cli RUNTIME DESTINATION .)
else()
    install(TARGETS archivist-forge archivist-forge-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES assets/forge-icon.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/archivist-forge)
endif()
if(APPLE)
    # Qt's own QML app script, with Homebrew's linked QML files replaced
    # by real files before macdeployqt reads them. The qt6_ function, not
    # the qt_ macro, so the escaped variables reach the script unexpanded.
    # The worker beside the window gets the bundled frameworks too, the
    # offscreen platform is added for headless runs, and the bundle is
    # signed ad hoc (packaging/macos/DeployBundle.cmake).
    set(forge_qml_root "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_QML}")
    set(forge_plugins_root "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}")
    qt6_generate_deploy_script(TARGET archivist-forge OUTPUT_SCRIPT forge_deploy_script CONTENT "
include(\"${CMAKE_CURRENT_SOURCE_DIR}/../packaging/macos/DeployBundle.cmake\")
qt6_deploy_qml_imports(TARGET archivist-forge PLUGINS_FOUND plugins_found)
archivist_resolve_qml_links(\"\${QT_DEPLOY_PREFIX}/archivist-forge.app\" \"${forge_qml_root}\")
archivist_add_offscreen_platform(\"\${QT_DEPLOY_PREFIX}/archivist-forge.app\" \"${forge_plugins_root}\")
qt6_deploy_runtime_dependencies(EXECUTABLE \"archivist-forge.app\"
    ADDITIONAL_EXECUTABLES \"archivist-forge.app/Contents/PlugIns/platforms/libqoffscreen.dylib\" \"archivist-forge.app/Contents/MacOS/archivist-forge-cli\" ADDITIONAL_MODULES \${plugins_found} NO_TRANSLATIONS)
archivist_sign_bundle(\"\${QT_DEPLOY_PREFIX}/archivist-forge.app\" \"\" Contents/MacOS/archivist-forge-cli)
")
else()
    # What qt_generate_deploy_qml_app_script writes, with the program's path
    # quoted: Qt 6.8 leaves it bare, so a build folder with a space in it
    # (Forge's default home on Windows is "Archivist Forge") fails to deploy.
    qt6_generate_deploy_script(TARGET archivist-forge OUTPUT_SCRIPT forge_deploy_script CONTENT "
qt6_deploy_qml_imports(TARGET archivist-forge PLUGINS_FOUND plugins_found)
qt6_deploy_runtime_dependencies(EXECUTABLE \"$<TARGET_FILE:archivist-forge>\"
    ADDITIONAL_MODULES \${plugins_found} GENERATE_QT_CONF NO_TRANSLATIONS)
")
endif()
if(WIN32)
    install(CODE "set(QT_DEPLOY_BIN_DIR .)")
    # windeployqt copies Qt only. SQLite's DLL sits beside the built
    # programs (vcpkg puts it there); without it the installed programs
    # load whichever sqlite3.dll is on PATH, or none.
    install(CODE "
file(GLOB forge_sqlite_dlls \"$<TARGET_FILE_DIR:archivist-forge-cli>/sqlite3*.dll\")
if(forge_sqlite_dlls)
    file(INSTALL \${forge_sqlite_dlls} DESTINATION \"\${CMAKE_INSTALL_PREFIX}\")
endif()
")
endif()
install(SCRIPT "${forge_deploy_script}")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(forge_plugins "${QT6_INSTALL_PLUGINS}")
    if(NOT IS_ABSOLUTE "${forge_plugins}")
        set(forge_plugins "${QT6_INSTALL_PREFIX}/${forge_plugins}")
    endif()
    install(FILES "${forge_plugins}/platforms/libqoffscreen.so" DESTINATION plugins/platforms)
    install(FILES "${forge_plugins}/imageformats/libqsvg.so" DESTINATION plugins/imageformats)
    foreach(group platforms xcbglintegrations wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client)
        install(DIRECTORY "${forge_plugins}/${group}" DESTINATION plugins OPTIONAL
                FILES_MATCHING PATTERN "libqxcb*.so" PATTERN "*wayland*.so")
    endforeach()
endif()

option(FORGE_BUILD_TESTS "Build Forge's tests" OFF)
if(FORGE_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    # A stand-in for the Archivist app: answers --installation-info and
    # --upgrade-database like the real one, from a fixture file.
    qt_add_executable(forge-fake-app tests/fake_app.cpp)
    target_link_libraries(forge-fake-app PRIVATE Qt6::Core ${FORGE_SQLITE_TARGET})
    set_target_properties(forge-fake-app PROPERTIES MACOSX_BUNDLE FALSE WIN32_EXECUTABLE FALSE)
    qt_add_executable(forge-core-test tests/forge_core_test.cpp)
    target_link_libraries(forge-core-test PRIVATE forge-core Qt6::Test)
    set_target_properties(forge-core-test PROPERTIES MACOSX_BUNDLE FALSE WIN32_EXECUTABLE FALSE)
    target_compile_definitions(forge-core-test PRIVATE FORGE_FAKE_APP="$<TARGET_FILE:forge-fake-app>"
        FORGE_CLI="$<TARGET_FILE:archivist-forge-cli>")
    add_dependencies(forge-core-test forge-fake-app archivist-forge-cli)
    add_test(NAME forge-core-test COMMAND forge-core-test)
    set_tests_properties(forge-core-test PROPERTIES TIMEOUT 300)
endif()
