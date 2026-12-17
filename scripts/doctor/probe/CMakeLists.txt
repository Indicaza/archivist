# Read-only probe used by `npm run doctor`. It configures in a temporary
# build directory and reports, through ARCHIVIST_PROBE lines, the compiler,
# SQLite and Qt that a real Archivist configure would find with the same
# CMAKE_PREFIX_PATH. It never builds Archivist and writes nothing in the
# repository.
cmake_minimum_required(VERSION 3.24)
project(ArchivistDoctorProbe LANGUAGES CXX)

function(report key value)
    message(STATUS "ARCHIVIST_PROBE ${key}=${value}")
endfunction()

report(compiler_id "${CMAKE_CXX_COMPILER_ID}")
report(compiler_version "${CMAKE_CXX_COMPILER_VERSION}")
report(compiler_path "${CMAKE_CXX_COMPILER}")
report(system_processor "${CMAKE_SYSTEM_PROCESSOR}")

# C++20: the features Archivist relies on, compiled with the same standard
# settings as frontend/CMakeLists.txt.
file(WRITE "${CMAKE_BINARY_DIR}/cxx20.cpp" [=[
#include <concepts>
#include <span>
#include <string_view>
template <std::integral T> constexpr T twice(T value) { return value * 2; }
int main() {
    int values[] = {1, 2, 3};
    std::span<int> view(values);
    constexpr std::string_view name = "archivist";
    return (twice(static_cast<int>(view.size())) == 6 && name.starts_with("arch")) ? 0 : 1;
}
]=])
try_compile(cxx20_ok
    SOURCES "${CMAKE_BINARY_DIR}/cxx20.cpp"
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    OUTPUT_VARIABLE cxx20_output)
report(cxx20 "${cxx20_ok}")

# SQLite: the same find_package call as the app, then FTS5 at runtime in the
# library that was found.
find_package(SQLite3 QUIET)
report(sqlite_found "${SQLite3_FOUND}")
if(SQLite3_FOUND)
    report(sqlite_version "${SQLite3_VERSION}")
    report(sqlite_library "${SQLite3_LIBRARIES}")
    file(WRITE "${CMAKE_BINARY_DIR}/fts5.cpp" [=[
#include <sqlite3.h>
#include <cstdio>
int main() {
    sqlite3* db = nullptr;
    if (sqlite3_open(":memory:", &db) != SQLITE_OK) return 2;
    int rc = sqlite3_exec(db, "CREATE VIRTUAL TABLE t USING fts5(body);", nullptr, nullptr, nullptr);
    std::printf("runtime_version=%s\n", sqlite3_libversion());
    sqlite3_close(db);
    return rc == SQLITE_OK ? 0 : 1;
}
]=])
    try_run(fts5_run fts5_compiles
        SOURCES "${CMAKE_BINARY_DIR}/fts5.cpp"
        CMAKE_FLAGS "-DINCLUDE_DIRECTORIES=${SQLite3_INCLUDE_DIRS}"
        LINK_LIBRARIES ${SQLite3_LIBRARIES}
        RUN_OUTPUT_VARIABLE fts5_output)
    report(sqlite_fts5_compiles "${fts5_compiles}")
    report(sqlite_fts5_exit "${fts5_run}")
    string(REGEX MATCH "runtime_version=([^\n]*)" _ "${fts5_output}")
    report(sqlite_runtime_version "${CMAKE_MATCH_1}")
endif()

# Qt: each module the app and tests use, probed separately so the report
# can name exactly which ones are missing.
find_package(Qt6 QUIET COMPONENTS Core)
report(qt_found "${Qt6_FOUND}")
if(Qt6_FOUND)
    report(qt_version "${Qt6_VERSION}")
    report(qt_dir "${Qt6_DIR}")
    foreach(component Network Pdf Quick QuickControls2 QuickDialogs2 WebChannel WebEngineQuick Test)
        find_package(Qt6 QUIET COMPONENTS ${component})
        report(qt_module_${component} "${Qt6${component}_FOUND}")
    endforeach()
endif()
