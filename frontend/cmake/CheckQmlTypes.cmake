# The qml-service-types test (M1 9b): the committed tooling metadata must
# match what the app's registered C++ types say today.
#   cmake -DAPP=<archivist-qt> -DEXPECTED=<plugins.qmltypes> -P CheckQmlTypes.cmake
execute_process(
    COMMAND "${APP}" --qml-types
    OUTPUT_VARIABLE generated
    ERROR_VARIABLE errors
    RESULT_VARIABLE result
)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "archivist-qt --qml-types failed (${result}): ${errors}")
endif()
file(READ "${EXPECTED}" expected)
string(REPLACE "\r\n" "\n" generated "${generated}")
string(REPLACE "\r\n" "\n" expected "${expected}")
if(NOT generated STREQUAL expected)
    message(FATAL_ERROR
        "${EXPECTED} no longer matches the registered C++ types.\n"
        "Run `npm run qml:types` and commit the result.")
endif()
message(STATUS "plugins.qmltypes matches the registered C++ types")
