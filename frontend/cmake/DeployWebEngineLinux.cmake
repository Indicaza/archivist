# Adds Qt WebEngine's runtime pieces to a Linux installation made with
# ARCHIVIST_DEPLOY_RUNTIME (frontend/CMakeLists.txt). Qt's deployment script
# copies the libraries, plugins and QML imports, but not WebEngine's helper
# process, its resources or its locales, which WebEngine looks up through
# qt.conf (doc.qt.io "Deploying Qt WebEngine Applications"):
#
#   <prefix>/libexec/QtWebEngineProcess      LibraryExecutables
#   <prefix>/resources/*.pak, icudtl.dat ... Data/resources
#   <prefix>/translations/qtwebengine_locales
#
# Runs at install time with ARCHIVIST_QT_* set by an install(CODE) before it.
set(prefix "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}")

function(archivist_first_existing out)
    foreach(candidate IN LISTS ARGN)
        if(EXISTS "${candidate}")
            set(${out} "${candidate}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(${out} "" PARENT_SCOPE)
endfunction()

# Qt's install paths may be relative to its prefix.
foreach(name LIBEXECS DATA TRANSLATIONS PLUGINS)
    if(NOT IS_ABSOLUTE "${ARCHIVIST_QT_${name}}")
        set(ARCHIVIST_QT_${name} "${ARCHIVIST_QT_PREFIX_DIR}/${ARCHIVIST_QT_${name}}")
    endif()
endforeach()

archivist_first_existing(helper
    "${ARCHIVIST_QT_LIBEXECS}/QtWebEngineProcess"
    "${ARCHIVIST_QT_PREFIX_DIR}/libexec/QtWebEngineProcess"
    "${ARCHIVIST_QT_PREFIX_DIR}/lib/qt6/QtWebEngineProcess")
if(NOT helper)
    message(FATAL_ERROR "QtWebEngineProcess was not found under ${ARCHIVIST_QT_PREFIX_DIR}; the installation would have no web views.")
endif()
file(INSTALL "${helper}" DESTINATION "${prefix}/libexec" USE_SOURCE_PERMISSIONS FOLLOW_SYMLINK_CHAIN)

archivist_first_existing(resources
    "${ARCHIVIST_QT_DATA}/resources"
    "${ARCHIVIST_QT_PREFIX_DIR}/resources"
    "${ARCHIVIST_QT_PREFIX_DIR}/share/qt6/resources")
if(NOT resources)
    message(FATAL_ERROR "Qt WebEngine's resources (qtwebengine_resources.pak) were not found under ${ARCHIVIST_QT_PREFIX_DIR}.")
endif()
file(GLOB web_resources "${resources}/qtwebengine*" "${resources}/icudtl.dat" "${resources}/v8_context_snapshot*.bin")
file(INSTALL ${web_resources} DESTINATION "${prefix}/resources")
# Chromium creates resources/locales on first run when it is missing, which
# would change an installed artifact after it was hashed. Ship it.
file(MAKE_DIRECTORY "${prefix}/resources/locales")

archivist_first_existing(locales
    "${ARCHIVIST_QT_TRANSLATIONS}/qtwebengine_locales"
    "${ARCHIVIST_QT_PREFIX_DIR}/translations/qtwebengine_locales"
    "${ARCHIVIST_QT_PREFIX_DIR}/share/qt6/translations/qtwebengine_locales")
if(locales)
    file(INSTALL "${locales}" DESTINATION "${prefix}/translations")
else()
    message(WARNING "qtwebengine_locales was not found; web views fall back to English.")
endif()

# Qt's script deploys the xcb platform plugin only. Add offscreen, which
# headless verification (Forge, CI) runs with, and Wayland with its
# companion plugins, so the same installation works on a Wayland desktop.
# Their RPATH ($ORIGIN/../../..) already points at <prefix>/lib.
set(plugin_target "${prefix}/lib/qt6/plugins")
if(NOT EXISTS "${plugin_target}/platforms")
    file(GLOB_RECURSE existing_xcb "${prefix}/*/libqxcb.so")
    if(existing_xcb)
        list(GET existing_xcb 0 first_xcb)
        get_filename_component(platforms_dir "${first_xcb}" DIRECTORY)
        get_filename_component(plugin_target "${platforms_dir}" DIRECTORY)
    endif()
endif()
foreach(platform libqoffscreen.so libqwayland.so libqwayland-egl.so libqwayland-generic.so)
    if(EXISTS "${ARCHIVIST_QT_PLUGINS}/platforms/${platform}")
        file(INSTALL "${ARCHIVIST_QT_PLUGINS}/platforms/${platform}" DESTINATION "${plugin_target}/platforms")
    endif()
endforeach()
if(NOT EXISTS "${plugin_target}/platforms/libqoffscreen.so")
    message(WARNING "The offscreen platform plugin was not found under ${ARCHIVIST_QT_PLUGINS}; headless verification of this installation will fail.")
endif()
foreach(group wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client)
    if(EXISTS "${ARCHIVIST_QT_PLUGINS}/${group}")
        file(INSTALL "${ARCHIVIST_QT_PLUGINS}/${group}" DESTINATION "${plugin_target}")
    endif()
endforeach()

# The helper is a Qt program of its own: it finds its libraries through its
# RPATH and Qt's folders through a qt.conf beside it.
file(WRITE "${prefix}/libexec/qt.conf" "[Paths]\nPrefix=..\nLibraries=lib\nPlugins=lib/qt6/plugins\nQmlImports=lib/qt6/qml\nData=.\nTranslations=translations\nLibraryExecutables=libexec\n")
find_program(patchelf_program patchelf)
if(patchelf_program)
    execute_process(COMMAND "${patchelf_program}" --set-rpath "\$ORIGIN/../lib" "${prefix}/libexec/QtWebEngineProcess"
        RESULT_VARIABLE patch_result)
    if(NOT patch_result EQUAL 0)
        message(FATAL_ERROR "patchelf could not set QtWebEngineProcess's RPATH.")
    endif()
else()
    message(WARNING "patchelf not found: QtWebEngineProcess keeps its original RPATH and may load Qt from the build machine. Install patchelf (apt install patchelf).")
endif()

# Fonts come from the system. A bundled fontconfig reads its configuration
# from the build machine's Qt prefix, which isn't there on another computer,
# so text falls back to a default serif; and a bundled freetype next to the
# system's fontconfig would load two copies. Every Linux desktop has both
# (the same rule AppImage's exclude list follows).
file(GLOB system_font_libraries "${prefix}/lib/libfontconfig.so*" "${prefix}/lib/libfreetype.so*")
if(system_font_libraries)
    file(REMOVE ${system_font_libraries})
endif()
