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
