# Runs inside a Qt deploy script, after qt6_deploy_qml_imports and before
# macdeployqt. Qt copies QML modules into the bundle (binaries to PlugIns,
# qmldir and other files to Resources/qml) with file(INSTALL), which keeps
# symbolic links as links. Homebrew's Qt links each file in share/qt/qml to
# its keg in Cellar, so the bundle receives relative links that point
# nowhere: macdeployqt cannot read or patch the plugins, the app cannot load
# the modules, and codesign rejects the bundle. Replace every such link with
# the real file it stands for in the Qt installation; stop the install if
# one has no source.
function(_archivist_replace_link link source)
    file(REAL_PATH "${source}" found)
    if(NOT EXISTS "${found}" OR IS_DIRECTORY "${found}")
        message(FATAL_ERROR "No file in the Qt installation for the bundle link ${link}")
    endif()
    file(REMOVE "${link}")
    file(COPY_FILE "${found}" "${link}")
    file(CHMOD "${link}" PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ)
    message(STATUS "Resolved QML link: ${link}")
endfunction()

# Adds the offscreen platform plugin, which macdeployqt leaves out, so the
# packaged app can run its checks headless (Forge's --installation-info,
# migrations and verification, as on Linux). Pass the plugin to macdeployqt
# with ADDITIONAL_EXECUTABLES so it loads the bundled Qt.
function(archivist_add_offscreen_platform bundle plugins_root)
    file(REAL_PATH "${plugins_root}/platforms/libqoffscreen.dylib" found)
    if(NOT EXISTS "${found}")
        message(FATAL_ERROR "No offscreen platform plugin in ${plugins_root}/platforms")
    endif()
    set(destination "${bundle}/Contents/PlugIns/platforms/libqoffscreen.dylib")
    get_filename_component(directory "${destination}" DIRECTORY)
    file(MAKE_DIRECTORY "${directory}")
    file(COPY_FILE "${found}" "${destination}")
    file(CHMOD "${destination}" PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ)
endfunction()

function(archivist_resolve_qml_links bundle qml_root)
    # Module files keep their path below the QML root.
    set(qml_dir "${bundle}/Contents/Resources/qml")
    file(GLOB_RECURSE links LIST_DIRECTORIES false "${qml_dir}/*")
    foreach(link IN LISTS links)
        if(IS_SYMLINK "${link}" AND NOT EXISTS "${link}")
            file(RELATIVE_PATH relative "${qml_dir}" "${link}")
            _archivist_replace_link("${link}" "${qml_root}/${relative}")
        endif()
    endforeach()

    # Plugin binaries are flattened into PlugIns: find each by file name.
    file(GLOB_RECURSE links LIST_DIRECTORIES false "${bundle}/Contents/PlugIns/*")
    set(sources "")
    foreach(link IN LISTS links)
        if(NOT IS_SYMLINK "${link}" OR EXISTS "${link}")
            continue()
        endif()
        if(NOT sources)
            file(GLOB_RECURSE sources LIST_DIRECTORIES false "${qml_root}/*.dylib")
        endif()
        get_filename_component(name "${link}" NAME)
        set(source "${link}")
        foreach(candidate IN LISTS sources)
            get_filename_component(candidate_name "${candidate}" NAME)
            if(candidate_name STREQUAL name)
                set(source "${candidate}")
                break()
            endif()
        endforeach()
        _archivist_replace_link("${link}" "${source}")
    endforeach()
endfunction()

# Signs a deployed bundle ad hoc, inside out, so `cmake --install` alone
# yields an app macOS will run: no Developer ID needed for a local build
# (scripts/package-mac signs releases). Each nested helper app is signed
# with the entitlements (WebEngine's renderer needs JIT), then the framework
# that seals it, then the listed programs inside the bundle and the bundle
# itself. An empty entitlements path signs without entitlements.
function(_archivist_codesign)
    execute_process(COMMAND codesign --force --sign - ${ARGN} RESULT_VARIABLE status ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "codesign failed: ${output}")
    endif()
endfunction()

function(archivist_sign_bundle bundle entitlements)
    set(options "")
    if(entitlements)
        set(options --entitlements "${entitlements}")
    endif()
    file(GLOB helper_apps LIST_DIRECTORIES true "${bundle}/Contents/Frameworks/*.framework/Versions/*/Helpers/*.app")
    foreach(app IN LISTS helper_apps)
        _archivist_codesign(${options} "${app}")
        string(REGEX REPLACE "/Versions/[^/]+/Helpers/.*$" "" framework "${app}")
        _archivist_codesign("${framework}")
    endforeach()
    foreach(program IN LISTS ARGN)
        _archivist_codesign(${options} "${bundle}/${program}")
    endforeach()
    _archivist_codesign(${options} "${bundle}")
    execute_process(COMMAND codesign --verify --deep --strict "${bundle}" RESULT_VARIABLE status ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "The signed bundle does not verify: ${output}")
    endif()
    message(STATUS "Signed (ad hoc): ${bundle}")
endfunction()
