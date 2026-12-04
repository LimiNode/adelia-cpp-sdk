function(adelia_enable_sanitizers target)
    if(NOT ADELIA_ENABLE_SANITIZERS)
        return()
    endif()

    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        include(CheckCXXSourceCompiles)
        if(NOT DEFINED ADELIA_SANITIZER_RUNTIME_AVAILABLE)
            set(_adelia_required_flags "${CMAKE_REQUIRED_FLAGS}")
            set(CMAKE_REQUIRED_FLAGS
                "${CMAKE_REQUIRED_FLAGS} -fsanitize=address,undefined")
            check_cxx_source_compiles(
                "int main() { return 0; }"
                ADELIA_SANITIZER_RUNTIME_AVAILABLE
            )
            set(CMAKE_REQUIRED_FLAGS "${_adelia_required_flags}")
        endif()
        if(NOT ADELIA_SANITIZER_RUNTIME_AVAILABLE)
            message(FATAL_ERROR
                "ADELIA_ENABLE_SANITIZERS is ON, but this compiler installation "
                "cannot link the address/undefined sanitizer runtimes")
        endif()
        target_compile_options(${target} PRIVATE
            -fsanitize=address,undefined -fno-omit-frame-pointer
        )
        # Static libraries must propagate the sanitizer runtime to final
        # executables; otherwise instrumented objects fail to link.
        target_link_options(${target} PUBLIC -fsanitize=address,undefined)
    else()
        message(WARNING "Sanitizers requested but not configured for this compiler")
    endif()
endfunction()
