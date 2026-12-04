if("${CMAKE_SOURCE_DIR}" STREQUAL "${PROJECT_SOURCE_DIR}")
    set(ADELIA_IS_TOP_LEVEL ON)
else()
    set(ADELIA_IS_TOP_LEVEL OFF)
endif()

option(ADELIA_BUILD_TESTS "Build ADELIA tests" ${ADELIA_IS_TOP_LEVEL})
option(ADELIA_BUILD_EXAMPLES "Build ADELIA examples" ${ADELIA_IS_TOP_LEVEL})
option(ADELIA_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(ADELIA_ENABLE_SANITIZERS "Enable supported address/undefined sanitizers" OFF)
option(ADELIA_ENABLE_DOXYGEN_BUDGET
    "Enable the public Doxygen warning budget qualification gate" OFF)
option(ADELIA_ENABLE_AGENT_MEMORY_ADAPTER
    "Enable the unsupported agent-memory-cpp adapter path (fails closed until A6a review)" OFF)
set(ADELIA_AGENT_MEMORY_SOURCE_DIR "" CACHE PATH
    "Path to an existing agent-memory-cpp source tree")
mark_as_advanced(ADELIA_ENABLE_AGENT_MEMORY_ADAPTER ADELIA_AGENT_MEMORY_SOURCE_DIR)
