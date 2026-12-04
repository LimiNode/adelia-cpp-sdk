if(ADELIA_ENABLE_AGENT_MEMORY_ADAPTER)
    if(ADELIA_AGENT_MEMORY_SOURCE_DIR)
        if(NOT EXISTS "${ADELIA_AGENT_MEMORY_SOURCE_DIR}/CMakeLists.txt")
            message(FATAL_ERROR
                "ADELIA_AGENT_MEMORY_SOURCE_DIR has no CMakeLists.txt: "
                "${ADELIA_AGENT_MEMORY_SOURCE_DIR}")
        endif()
        message(FATAL_ERROR
            "agent-memory-cpp was located, but its real exported target and API "
            "must be inspected before enabling the adapter")
    else()
        find_package(agent_memory CONFIG QUIET)
        if(NOT agent_memory_FOUND)
            message(FATAL_ERROR
                "The optional adapter was requested, but agent-memory-cpp was "
                "not found. Set ADELIA_AGENT_MEMORY_SOURCE_DIR after verifying "
                "the real upstream API.")
        endif()
        message(FATAL_ERROR
            "An agent_memory package was found, but adapter target mapping has "
            "not yet been verified against its real API")
    endif()
endif()

