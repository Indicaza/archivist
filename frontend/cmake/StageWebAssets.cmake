# Copies a web folder (SOURCE, must hold index.html) to DESTINATION,
# replacing what was there. Run with cmake -P from a POST_BUILD step.
if(NOT EXISTS "${SOURCE}/index.html")
    message(FATAL_ERROR "Cannot stage ${DESTINATION}: ${SOURCE}/index.html is missing. ${HINT}")
endif()
file(REMOVE_RECURSE "${DESTINATION}")
file(MAKE_DIRECTORY "${DESTINATION}")
file(COPY "${SOURCE}/" DESTINATION "${DESTINATION}")
