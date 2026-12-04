cmake_minimum_required(VERSION 3.20)

project(
    adelia
    VERSION 0.1.0
    DESCRIPTION "Embeddable C++17 library for systems of interacting nodes with typed messages and deterministic execution"
    LANGUAGES CXX
)

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(cmake/AdeliaOptions.cmake)
include(cmake/AdeliaWarnings.cmake)
include(cmake/AdeliaSanitizers.cmake)
include(cmake/AdeliaDependencies.cmake)
find_package(Threads REQUIRED)

# Documentation qualification belongs to the producer source tree and does
# not add a runtime dependency on Doxygen to the public SDK.
if(ADELIA_ENABLE_DOXYGEN_BUDGET)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/AdeliaDoxygenBudgetCheck.cmake"
       OR NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/AdeliaDoxygenBudgetSelfTest.cmake")
        message(FATAL_ERROR
            "ADELIA_ENABLE_DOXYGEN_BUDGET is a producer-only qualification option "
            "and is unavailable in this public SDK/source export. Configure with "
            "-DADELIA_ENABLE_DOXYGEN_BUDGET=OFF; run this gate in the producer repository.")
    endif()
    find_package(Doxygen REQUIRED)
    add_custom_target(adelia_doxygen_budget
        COMMAND ${CMAKE_COMMAND}
            -DADELIA_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DADELIA_DOXYGEN_EXECUTABLE=${DOXYGEN_EXECUTABLE}
            -DADELIA_DOXYGEN_BUDGET_RECEIPT=${CMAKE_CURRENT_BINARY_DIR}/doxygen-budget/receipt.json
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/AdeliaDoxygenBudgetCheck.cmake
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Checking the public Doxygen warning budget")
endif()

add_library(adelia_core STATIC
    src/adelia/GraphBuilder.cpp
    src/adelia/core/digest.cpp
    src/adelia/core/graph.cpp
    src/adelia/core/time.cpp
)
add_library(adelia::core ALIAS adelia_core)
set_target_properties(adelia_core PROPERTIES EXPORT_NAME core)
target_compile_features(adelia_core PUBLIC cxx_std_17)
target_include_directories(adelia_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
adelia_set_warnings(adelia_core)
adelia_enable_sanitizers(adelia_core)

add_library(adelia_graph_config STATIC
    src/adelia/graph_config.cpp
)
add_library(adelia::graph_config ALIAS adelia_graph_config)
set_target_properties(adelia_graph_config PROPERTIES EXPORT_NAME graph_config)
target_link_libraries(adelia_graph_config PUBLIC adelia::core)
target_compile_features(adelia_graph_config PUBLIC cxx_std_17)
target_include_directories(adelia_graph_config
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
adelia_set_warnings(adelia_graph_config)
adelia_enable_sanitizers(adelia_graph_config)

add_library(adelia_durable STATIC
    src/adelia/durable/protocol.cpp
    src/adelia/durable/file_store.cpp
)
add_library(adelia::durable ALIAS adelia_durable)
set_target_properties(adelia_durable PROPERTIES EXPORT_NAME durable)
target_link_libraries(adelia_durable PUBLIC adelia::core Threads::Threads)
target_compile_features(adelia_durable PUBLIC cxx_std_17)
target_include_directories(adelia_durable
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
adelia_set_warnings(adelia_durable)
adelia_enable_sanitizers(adelia_durable)

add_library(adelia_workflow STATIC
    src/adelia/workflow/ir.cpp
    src/adelia/workflow/checkpoint_codec.cpp
    src/adelia/workflow/coordinator.cpp
    src/adelia/workflow/join.cpp
)
add_library(adelia::workflow ALIAS adelia_workflow)
set_target_properties(adelia_workflow PROPERTIES EXPORT_NAME workflow)
target_link_libraries(adelia_workflow PUBLIC adelia::core)
target_compile_features(adelia_workflow PUBLIC cxx_std_17)
target_include_directories(adelia_workflow
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
adelia_set_warnings(adelia_workflow)
adelia_enable_sanitizers(adelia_workflow)

add_library(adelia_authority STATIC
    src/adelia/authority/AuthorityLedger.cpp
    src/adelia/authority/PartitionSimulator.cpp
    src/adelia/authority/detail/canonical_profiles.cpp
)
add_library(adelia::authority ALIAS adelia_authority)
set_target_properties(adelia_authority PROPERTIES EXPORT_NAME authority)
target_link_libraries(adelia_authority PUBLIC adelia::core)
target_compile_features(adelia_authority PUBLIC cxx_std_17)
target_include_directories(adelia_authority
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
adelia_set_warnings(adelia_authority)
adelia_enable_sanitizers(adelia_authority)

add_library(adelia_runtime STATIC
    src/adelia/runtime/DeterministicRuntime.cpp
    src/adelia/runtime/checkpoint_codec.cpp
    src/adelia/runtime/action_intent.cpp
)
add_library(adelia::runtime ALIAS adelia_runtime)
set_target_properties(adelia_runtime PROPERTIES EXPORT_NAME runtime)
target_link_libraries(adelia_runtime PUBLIC adelia::core)
target_compile_features(adelia_runtime PUBLIC cxx_std_17)
target_include_directories(adelia_runtime
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
adelia_set_warnings(adelia_runtime)
adelia_enable_sanitizers(adelia_runtime)

add_library(adelia_embedded_host STATIC
    src/adelia/embedded_host.cpp
)
add_library(adelia::embedded_host ALIAS adelia_embedded_host)
set_target_properties(adelia_embedded_host PROPERTIES EXPORT_NAME embedded_host)
target_link_libraries(adelia_embedded_host PUBLIC
    adelia::graph_config
    adelia::runtime
)
target_compile_features(adelia_embedded_host PUBLIC cxx_std_17)
target_include_directories(adelia_embedded_host
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
adelia_set_warnings(adelia_embedded_host)
adelia_enable_sanitizers(adelia_embedded_host)

add_library(adelia_integration STATIC
    src/adelia/integration/BoundedWorkflowSession.cpp
    src/adelia/integration/ProviderAttempt.cpp
)
add_library(adelia::integration ALIAS adelia_integration)
set_target_properties(adelia_integration PROPERTIES EXPORT_NAME integration)
target_link_libraries(adelia_integration PUBLIC adelia::runtime adelia::workflow adelia::durable)
target_compile_features(adelia_integration PUBLIC cxx_std_17)
target_include_directories(adelia_integration
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
adelia_set_warnings(adelia_integration)
adelia_enable_sanitizers(adelia_integration)

add_library(adelia_standard_nodes STATIC
    src/adelia/standard_nodes.cpp
    src/adelia/starter_nodes.cpp
)
add_library(adelia::standard_nodes ALIAS adelia_standard_nodes)
set_target_properties(adelia_standard_nodes PROPERTIES EXPORT_NAME standard_nodes)
target_link_libraries(adelia_standard_nodes PUBLIC adelia::runtime)
target_compile_features(adelia_standard_nodes PUBLIC cxx_std_17)
target_include_directories(adelia_standard_nodes
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
adelia_set_warnings(adelia_standard_nodes)
adelia_enable_sanitizers(adelia_standard_nodes)

add_library(adelia_agent STATIC
    src/adelia/agent/AgentFacadeNode.cpp
    src/adelia/agent/memory.cpp
)
add_library(adelia::agent ALIAS adelia_agent)
set_target_properties(adelia_agent PROPERTIES EXPORT_NAME agent)
target_link_libraries(adelia_agent PUBLIC adelia::runtime)
target_compile_features(adelia_agent PUBLIC cxx_std_17)
target_include_directories(adelia_agent
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
adelia_set_warnings(adelia_agent)
adelia_enable_sanitizers(adelia_agent)

add_library(adelia_observability STATIC
    src/adelia/observability.cpp
)
add_library(adelia::observability ALIAS adelia_observability)
set_target_properties(adelia_observability PROPERTIES EXPORT_NAME observability)
target_link_libraries(adelia_observability PUBLIC adelia::graph_config adelia::runtime)
target_compile_features(adelia_observability PUBLIC cxx_std_17)
target_include_directories(adelia_observability
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
adelia_set_warnings(adelia_observability)
adelia_enable_sanitizers(adelia_observability)

if(ADELIA_BUILD_EXAMPLES)
    add_executable(adelia_static_dialogue_replay
        examples/static_dialogue_replay/main.cpp
    )
    target_link_libraries(adelia_static_dialogue_replay PRIVATE adelia::agent)
    target_include_directories(adelia_static_dialogue_replay PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/static_dialogue_replay
    )
    adelia_set_warnings(adelia_static_dialogue_replay)
    adelia_enable_sanitizers(adelia_static_dialogue_replay)

    add_executable(adelia_embedded_graph_consumer
        examples/embedded_graph_consumer/main.cpp
    )
    target_link_libraries(adelia_embedded_graph_consumer PRIVATE
        adelia::graph_config
    )
    target_include_directories(adelia_embedded_graph_consumer PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/embedded_graph_consumer
    )
    adelia_set_warnings(adelia_embedded_graph_consumer)
    adelia_enable_sanitizers(adelia_embedded_graph_consumer)

    add_executable(adelia_embedded_graph_host
        examples/embedded_graph_host/main.cpp
    )
    target_link_libraries(adelia_embedded_graph_host PRIVATE
        adelia::embedded_host
    )
    adelia_set_warnings(adelia_embedded_graph_host)
    adelia_enable_sanitizers(adelia_embedded_graph_host)

    add_executable(adelia_standard_node_consumer
        examples/standard_node_consumer/main.cpp
    )
    target_link_libraries(adelia_standard_node_consumer PRIVATE
        adelia::standard_nodes
        adelia::embedded_host
    )
    adelia_set_warnings(adelia_standard_node_consumer)
    adelia_enable_sanitizers(adelia_standard_node_consumer)

    add_executable(adelia_mgc_integration_demo
        examples/mgc_integration_demo/main.cpp
    )
    target_link_libraries(adelia_mgc_integration_demo PRIVATE
        adelia::embedded_host
    )
    adelia_set_warnings(adelia_mgc_integration_demo)
    adelia_enable_sanitizers(adelia_mgc_integration_demo)

    add_executable(adelia_recorded_text_loop
        examples/recorded_text_loop/main.cpp
    )
    target_link_libraries(adelia_recorded_text_loop PRIVATE
        adelia::runtime
    )
    adelia_set_warnings(adelia_recorded_text_loop)
    adelia_enable_sanitizers(adelia_recorded_text_loop)

    foreach(adelia_guide_example IN ITEMS hello_world hello_graph temperature_sensor logical_time
             run_report observability workflow_definition_plan workflow_coordinator snapshot_replay
             fake_http memory_recall memory_maintenance durable_workflow coding_agent starter_components)
        if(adelia_guide_example STREQUAL observability)
            set(adelia_guide_target adelia_observability_demo)
        else()
            set(adelia_guide_target adelia_${adelia_guide_example})
        endif()
        add_executable(${adelia_guide_target}
            examples/developer_guide/${adelia_guide_example}.cpp)
        if(adelia_guide_example STREQUAL observability)
            target_link_libraries(${adelia_guide_target} PRIVATE adelia::observability)
        else()
        target_link_libraries(${adelia_guide_target} PRIVATE adelia::standard_nodes)
        endif()
        target_compile_features(${adelia_guide_target} PRIVATE cxx_std_17)
        adelia_set_warnings(${adelia_guide_target})
        adelia_enable_sanitizers(${adelia_guide_target})
    endforeach()
    target_link_libraries(adelia_workflow_definition_plan PRIVATE adelia::workflow)
    target_link_libraries(adelia_workflow_coordinator PRIVATE adelia::workflow)
    target_link_libraries(adelia_memory_recall PRIVATE adelia::agent)
    target_link_libraries(adelia_memory_maintenance PRIVATE adelia::agent adelia::workflow)
    target_link_libraries(adelia_durable_workflow PRIVATE adelia::integration)
    target_link_libraries(adelia_fake_http PRIVATE adelia::integration)
    target_link_libraries(adelia_coding_agent PRIVATE adelia::integration)
endif()

if(ADELIA_BUILD_TESTS)
    include(CTest)
    enable_testing()

    if(ADELIA_ENABLE_DOXYGEN_BUDGET)
        add_test(NAME adelia.doxygen_budget
            COMMAND ${CMAKE_COMMAND}
                -DADELIA_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DADELIA_DOXYGEN_EXECUTABLE=${DOXYGEN_EXECUTABLE}
                -DADELIA_DOXYGEN_BUDGET_RECEIPT=${CMAKE_CURRENT_BINARY_DIR}/doxygen-budget/receipt.json
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/AdeliaDoxygenBudgetCheck.cmake)
        add_test(NAME adelia.doxygen_budget_self_test
            COMMAND ${CMAKE_COMMAND}
                -DADELIA_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/AdeliaDoxygenBudgetSelfTest.cmake)
    endif()

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/AdeliaPublicSdkTests.cmake")
        # Curated exports carry their reviewed conformance suite explicitly.
        include(cmake/AdeliaPublicSdkTests.cmake)
    else()

    execute_process(
        COMMAND git rev-parse HEAD
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE ADELIA_E0_SOURCE_REVISION
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(NOT ADELIA_E0_SOURCE_REVISION)
        set(ADELIA_E0_SOURCE_REVISION "unknown-source-revision")
    endif()

    add_library(adelia_test_support INTERFACE)
    add_library(adelia::test_support ALIAS adelia_test_support)
    target_include_directories(adelia_test_support INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/support
    )

    add_executable(adelia_core_tests tests/unit/core_tests.cpp)
    target_link_libraries(adelia_core_tests PRIVATE
        adelia::core
        adelia::test_support
    )
    adelia_set_warnings(adelia_core_tests)
    adelia_enable_sanitizers(adelia_core_tests)
    add_test(NAME adelia.core COMMAND adelia_core_tests)

    add_executable(adelia_value_assignment_tests
        tests/unit/value_assignment_tests.cpp
    )
    target_link_libraries(adelia_value_assignment_tests PRIVATE
        adelia::core
        adelia::test_support
    )
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # Witness diagnostic allocations inside the standard library as well.
        target_link_options(adelia_value_assignment_tests PRIVATE -static-libstdc++)
    endif()
    adelia_set_warnings(adelia_value_assignment_tests)
    adelia_enable_sanitizers(adelia_value_assignment_tests)
    add_test(NAME adelia.value_assignment COMMAND adelia_value_assignment_tests)

    add_executable(adelia_empty_test_runner tests/unit/empty_test_runner.cpp)
    target_link_libraries(adelia_empty_test_runner PRIVATE
        adelia::test_support
    )
    adelia_set_warnings(adelia_empty_test_runner)
    adelia_enable_sanitizers(adelia_empty_test_runner)
    add_test(NAME adelia.test_runner_empty COMMAND adelia_empty_test_runner)

    add_executable(adelia_graph_config_tests tests/unit/graph_config_tests.cpp)
    target_link_libraries(adelia_graph_config_tests PRIVATE
        adelia::graph_config
        adelia::test_support
    )
    target_include_directories(adelia_graph_config_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/embedded_graph_consumer
    )
    adelia_set_warnings(adelia_graph_config_tests)
    adelia_enable_sanitizers(adelia_graph_config_tests)
    add_test(NAME adelia.graph_config COMMAND adelia_graph_config_tests)

    add_executable(adelia_observability_tests tests/unit/observability_tests.cpp)
    target_link_libraries(adelia_observability_tests PRIVATE
        adelia::observability
        adelia::test_support
    )
    adelia_set_warnings(adelia_observability_tests)
    adelia_enable_sanitizers(adelia_observability_tests)
    add_test(NAME adelia.observability COMMAND adelia_observability_tests)

    add_executable(adelia_d1_durable_protocol_tests
        tests/unit/d1_durable_protocol_tests.cpp
    )
    target_link_libraries(adelia_d1_durable_protocol_tests PRIVATE
        adelia::durable
        adelia::test_support
    )
    adelia_set_warnings(adelia_d1_durable_protocol_tests)
    adelia_enable_sanitizers(adelia_d1_durable_protocol_tests)
    add_test(NAME adelia.d1_durable_protocol
        COMMAND adelia_d1_durable_protocol_tests)

    add_executable(adelia_d1_file_store_tests
        tests/unit/d1_file_store_tests.cpp
    )
    target_link_libraries(adelia_d1_file_store_tests PRIVATE
        adelia::durable
        adelia::test_support
    )
    target_compile_features(adelia_d1_file_store_tests PRIVATE cxx_std_17)
    adelia_set_warnings(adelia_d1_file_store_tests)
    adelia_enable_sanitizers(adelia_d1_file_store_tests)
    add_test(NAME adelia.d1_file_store
        COMMAND adelia_d1_file_store_tests)

    add_executable(adelia_d1_publication_exception_tests
        tests/unit/d1_publication_exception_tests.cpp
    )
    target_link_libraries(adelia_d1_publication_exception_tests PRIVATE
        adelia::durable
        adelia::test_support
    )
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # Intercept payload allocations inside the standard library as well.
        target_link_options(adelia_d1_publication_exception_tests PRIVATE -static-libstdc++)
    endif()
    adelia_set_warnings(adelia_d1_publication_exception_tests)
    adelia_enable_sanitizers(adelia_d1_publication_exception_tests)
    add_test(NAME adelia.d1_publication_exceptions
        COMMAND adelia_d1_publication_exception_tests)

    add_executable(adelia_workflow_ir_tests
        tests/unit/workflow_ir_tests.cpp
    )
    target_link_libraries(adelia_workflow_ir_tests PRIVATE
        adelia::workflow
        adelia::test_support
    )
    adelia_set_warnings(adelia_workflow_ir_tests)
    adelia_enable_sanitizers(adelia_workflow_ir_tests)
    add_test(NAME adelia.workflow_ir COMMAND adelia_workflow_ir_tests)

    add_executable(adelia_a8_coordinator_tests
        tests/unit/a8_coordinator_tests.cpp
    )
    target_link_libraries(adelia_a8_coordinator_tests PRIVATE
        adelia::workflow
        adelia::test_support
    )
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # The test allocator must also intercept string allocations in libstdc++.
        target_link_options(adelia_a8_coordinator_tests PRIVATE -static-libstdc++)
    endif()
    adelia_set_warnings(adelia_a8_coordinator_tests)
    adelia_enable_sanitizers(adelia_a8_coordinator_tests)
    add_test(NAME adelia.a8_coordinator COMMAND adelia_a8_coordinator_tests)

    add_executable(adelia_a8_join_tests
        tests/unit/a8_join_tests.cpp
    )
    target_link_libraries(adelia_a8_join_tests PRIVATE
        adelia::workflow
        adelia::test_support
    )
    adelia_set_warnings(adelia_a8_join_tests)
    adelia_enable_sanitizers(adelia_a8_join_tests)
    add_test(NAME adelia.a8_join COMMAND adelia_a8_join_tests)

    add_executable(adelia_a8_coordinator_scaling
        tests/experiments/a8_coordinator_scaling.cpp
    )
    target_link_libraries(adelia_a8_coordinator_scaling PRIVATE
        adelia::workflow
    )
    adelia_set_warnings(adelia_a8_coordinator_scaling)
    adelia_enable_sanitizers(adelia_a8_coordinator_scaling)

    add_executable(adelia_d0_canonical_vector_tests
        tests/unit/d0_canonical_vectors_tests.cpp
    )
    target_link_libraries(adelia_d0_canonical_vector_tests PRIVATE
        adelia::authority
        adelia::runtime
        adelia::test_support
    )
    target_compile_definitions(adelia_d0_canonical_vector_tests PRIVATE
        ADELIA_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    adelia_set_warnings(adelia_d0_canonical_vector_tests)
    adelia_enable_sanitizers(adelia_d0_canonical_vector_tests)
    add_test(NAME adelia.d0_canonical_vectors
        COMMAND adelia_d0_canonical_vector_tests)

    add_executable(adelia_d0_vector_checker
        tests/tools/d0_vector_checker.cpp
    )
    target_compile_features(adelia_d0_vector_checker PRIVATE cxx_std_17)
    target_compile_definitions(adelia_d0_vector_checker PRIVATE
        ADELIA_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    adelia_set_warnings(adelia_d0_vector_checker)
    adelia_enable_sanitizers(adelia_d0_vector_checker)
    add_test(NAME adelia.d0_vector_checker
        COMMAND adelia_d0_vector_checker
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors/d0_canonical_vectors.txt")

    add_executable(adelia_d0_identity_coverage_tests
        tests/unit/d0_identity_coverage_tests.cpp
    )
    target_link_libraries(adelia_d0_identity_coverage_tests PRIVATE
        adelia::authority
        adelia::runtime
        adelia::test_support
    )
    adelia_set_warnings(adelia_d0_identity_coverage_tests)
    adelia_enable_sanitizers(adelia_d0_identity_coverage_tests)
    add_test(NAME adelia.d0_identity_coverage
        COMMAND adelia_d0_identity_coverage_tests)

    add_executable(adelia_runtime_tests tests/unit/runtime_tests.cpp)
    target_link_libraries(adelia_runtime_tests PRIVATE
        adelia::runtime
        adelia::test_support
    )
    adelia_set_warnings(adelia_runtime_tests)
    adelia_enable_sanitizers(adelia_runtime_tests)
    add_test(NAME adelia.runtime COMMAND adelia_runtime_tests)

    add_executable(adelia_embedded_host_tests
        tests/unit/embedded_host_tests.cpp
    )
    target_link_libraries(adelia_embedded_host_tests PRIVATE
        adelia::embedded_host
        adelia::test_support
    )
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # This test replaces global new/delete with a malloc/free probe.
        # GCC 16 diagnoses the test-only pair at -O3; keep Werror elsewhere.
        target_compile_options(adelia_embedded_host_tests PRIVATE
            -Wno-mismatched-new-delete)
    endif()
    adelia_set_warnings(adelia_embedded_host_tests)
    adelia_enable_sanitizers(adelia_embedded_host_tests)
    add_test(NAME adelia.embedded_host COMMAND adelia_embedded_host_tests)

    add_executable(adelia_standard_nodes_tests
        tests/unit/standard_nodes_tests.cpp
    )
    target_link_libraries(adelia_standard_nodes_tests PRIVATE
        adelia::standard_nodes
        adelia::test_support
    )
    adelia_set_warnings(adelia_standard_nodes_tests)
    adelia_enable_sanitizers(adelia_standard_nodes_tests)
    add_test(NAME adelia.standard_nodes COMMAND adelia_standard_nodes_tests)

    add_executable(adelia_starter_nodes_tests
        tests/unit/starter_nodes_tests.cpp
    )
    target_link_libraries(adelia_starter_nodes_tests PRIVATE
        adelia::standard_nodes
        adelia::test_support
    )
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_link_options(adelia_starter_nodes_tests PRIVATE -static-libstdc++)
    endif()
    adelia_set_warnings(adelia_starter_nodes_tests)
    adelia_enable_sanitizers(adelia_starter_nodes_tests)
    add_test(NAME adelia.starter_nodes COMMAND adelia_starter_nodes_tests)

    add_executable(adelia_port_emission_tests tests/unit/port_emission_tests.cpp)
    target_link_libraries(adelia_port_emission_tests PRIVATE adelia::standard_nodes adelia::test_support)
    adelia_set_warnings(adelia_port_emission_tests)
    adelia_enable_sanitizers(adelia_port_emission_tests)
    add_test(NAME adelia.port_emission COMMAND adelia_port_emission_tests)

    add_executable(adelia_runtime_checkpoint_tests tests/unit/runtime_checkpoint_tests.cpp)
    target_link_libraries(adelia_runtime_checkpoint_tests PRIVATE adelia::runtime adelia::test_support)
    adelia_set_warnings(adelia_runtime_checkpoint_tests)
    adelia_enable_sanitizers(adelia_runtime_checkpoint_tests)
    add_test(NAME adelia.runtime_checkpoint COMMAND adelia_runtime_checkpoint_tests)

    add_executable(adelia_runtime_reports_tests tests/unit/runtime_reports_tests.cpp)
    target_link_libraries(adelia_runtime_reports_tests PRIVATE adelia::runtime adelia::test_support)
    adelia_set_warnings(adelia_runtime_reports_tests)
    adelia_enable_sanitizers(adelia_runtime_reports_tests)
    add_test(NAME adelia.runtime_reports COMMAND adelia_runtime_reports_tests)

    add_executable(adelia_typed_nodes_tests tests/unit/typed_nodes_tests.cpp)
    target_link_libraries(adelia_typed_nodes_tests PRIVATE adelia::standard_nodes adelia::test_support)
    adelia_set_warnings(adelia_typed_nodes_tests)
    adelia_enable_sanitizers(adelia_typed_nodes_tests)
    add_test(NAME adelia.typed_nodes COMMAND adelia_typed_nodes_tests)

    add_executable(adelia_graph_builder_tests tests/unit/graph_builder_tests.cpp)
    target_link_libraries(adelia_graph_builder_tests PRIVATE adelia::standard_nodes adelia::test_support)
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # Witness builder string allocations inside the standard library too.
        target_link_options(adelia_graph_builder_tests PRIVATE -static-libstdc++)
    endif()
    adelia_set_warnings(adelia_graph_builder_tests)
    adelia_enable_sanitizers(adelia_graph_builder_tests)
    add_test(NAME adelia.graph_builder COMMAND adelia_graph_builder_tests)

    add_executable(adelia_fixed_workflow_recovery_tests tests/unit/fixed_workflow_recovery_tests.cpp)
    target_link_libraries(adelia_fixed_workflow_recovery_tests PRIVATE adelia::workflow adelia::test_support)
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_link_options(adelia_fixed_workflow_recovery_tests PRIVATE -static-libstdc++)
    endif()
    adelia_set_warnings(adelia_fixed_workflow_recovery_tests)
    adelia_enable_sanitizers(adelia_fixed_workflow_recovery_tests)
    add_test(NAME adelia.fixed_workflow_recovery COMMAND adelia_fixed_workflow_recovery_tests)

    add_executable(adelia_durable_workflow_tests tests/unit/durable_workflow_tests.cpp)
    target_link_libraries(adelia_durable_workflow_tests PRIVATE adelia::integration adelia::test_support)
    adelia_set_warnings(adelia_durable_workflow_tests)
    adelia_enable_sanitizers(adelia_durable_workflow_tests)
    add_test(NAME adelia.durable_workflow COMMAND adelia_durable_workflow_tests)

    add_executable(adelia_provider_attempt_tests tests/unit/provider_attempt_tests.cpp)
    target_link_libraries(adelia_provider_attempt_tests PRIVATE
        adelia::integration
        adelia::test_support
    )
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_link_options(adelia_provider_attempt_tests PRIVATE -static-libstdc++)
    endif()
    adelia_set_warnings(adelia_provider_attempt_tests)
    adelia_enable_sanitizers(adelia_provider_attempt_tests)
    add_test(NAME adelia.provider_attempt COMMAND adelia_provider_attempt_tests)

    add_executable(adelia_authority_tests tests/unit/authority_tests.cpp)
    target_link_libraries(adelia_authority_tests PRIVATE
        adelia::authority
        adelia::test_support
    )
    adelia_set_warnings(adelia_authority_tests)
    adelia_enable_sanitizers(adelia_authority_tests)
    add_test(NAME adelia.authority COMMAND adelia_authority_tests)

    add_executable(adelia_agent_tests tests/unit/agent_tests.cpp)
    target_link_libraries(adelia_agent_tests PRIVATE
        adelia::agent
        adelia::test_support
    )
    adelia_set_warnings(adelia_agent_tests)
    adelia_enable_sanitizers(adelia_agent_tests)
    add_test(NAME adelia.agent COMMAND adelia_agent_tests)

    add_executable(adelia_dialogue_replay_tests
        tests/integration/dialogue_replay_tests.cpp
    )
    target_link_libraries(adelia_dialogue_replay_tests PRIVATE
        adelia::agent
        adelia::test_support
    )
    target_include_directories(adelia_dialogue_replay_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/static_dialogue_replay
    )
    adelia_set_warnings(adelia_dialogue_replay_tests)
    adelia_enable_sanitizers(adelia_dialogue_replay_tests)
    add_test(NAME adelia.dialogue_replay COMMAND adelia_dialogue_replay_tests)

    if(ADELIA_BUILD_EXAMPLES)
        add_test(NAME adelia.example.static_dialogue_replay
            COMMAND adelia_static_dialogue_replay)
        add_test(NAME adelia.example.embedded_graph_consumer
            COMMAND adelia_embedded_graph_consumer)
        add_test(NAME adelia.example.embedded_graph_host
            COMMAND adelia_embedded_graph_host)
        add_test(NAME adelia.example.standard_node_consumer
            COMMAND adelia_standard_node_consumer)
        add_test(NAME adelia.example.mgc_integration_demo
            COMMAND adelia_mgc_integration_demo)
        add_test(NAME adelia.example.recorded_text_loop
            COMMAND adelia_recorded_text_loop)
        foreach(adelia_guide_example IN ITEMS hello_world hello_graph temperature_sensor logical_time
                run_report observability workflow_definition_plan workflow_coordinator snapshot_replay
                fake_http memory_recall memory_maintenance durable_workflow coding_agent starter_components)
            if(adelia_guide_example STREQUAL observability)
                set(adelia_guide_test_target adelia_observability_demo)
            else()
                set(adelia_guide_test_target adelia_${adelia_guide_example})
            endif()
            add_test(NAME adelia.guide.${adelia_guide_example} COMMAND ${adelia_guide_test_target})
        endforeach()
    endif()

    add_executable(adelia_i1_interruption_policy_harness
        tests/experiments/i1_interruption_policy_harness.cpp
    )
    target_link_libraries(adelia_i1_interruption_policy_harness PRIVATE
        adelia::core
        adelia::test_support
    )
    adelia_set_warnings(adelia_i1_interruption_policy_harness)
    adelia_enable_sanitizers(adelia_i1_interruption_policy_harness)
    add_test(NAME adelia.i1_interruption_policy_harness
        COMMAND adelia_i1_interruption_policy_harness)

    add_executable(adelia_circuit_flow_e0_harness
        tests/experiments/circuit_flow_e0_harness.cpp
    )
    target_compile_definitions(adelia_circuit_flow_e0_harness PRIVATE
        ADELIA_E0_SOURCE_REVISION="${ADELIA_E0_SOURCE_REVISION}"
    )
    target_link_libraries(adelia_circuit_flow_e0_harness PRIVATE adelia::core)
    adelia_set_warnings(adelia_circuit_flow_e0_harness)
    adelia_enable_sanitizers(adelia_circuit_flow_e0_harness)
    add_test(NAME adelia.circuit_flow_e0_harness
        COMMAND adelia_circuit_flow_e0_harness
            --receipt ${CMAKE_CURRENT_BINARY_DIR}/circuit-flow-e0-receipts.jsonl)

    file(GLOB_RECURSE ADELIA_PUBLIC_HEADERS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
    )
    file(GLOB_RECURSE ADELIA_INTERNAL_HEADERS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/adelia/*/detail/*.hpp"
    )
    list(REMOVE_ITEM ADELIA_PUBLIC_HEADERS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/adelia/durable/file_store_test_support.hpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/adelia/integration/session_test_support.hpp")
    list(REMOVE_ITEM ADELIA_PUBLIC_HEADERS ${ADELIA_INTERNAL_HEADERS})
    set(ADELIA_HEADER_SELF_SUFFICIENCY_HEADERS
        ${ADELIA_PUBLIC_HEADERS} ${ADELIA_INTERNAL_HEADERS})
    add_custom_target(adelia_header_self_sufficiency ALL)
    set(adelia_header_source_dir
        "${CMAKE_CURRENT_BINARY_DIR}/header-self-sufficiency")
    file(MAKE_DIRECTORY "${adelia_header_source_dir}")
    foreach(adelia_header IN LISTS ADELIA_HEADER_SELF_SUFFICIENCY_HEADERS)
        file(RELATIVE_PATH adelia_header_relative
            "${CMAKE_CURRENT_SOURCE_DIR}/src" "${adelia_header}")
        string(MAKE_C_IDENTIFIER "${adelia_header_relative}" adelia_header_id)
        set(adelia_header_target "adelia_header_${adelia_header_id}")
        set(adelia_header_source
            "${adelia_header_source_dir}/${adelia_header_id}.cpp")
        file(WRITE "${adelia_header_source}"
            "#include <${adelia_header_relative}>\n")
        add_library(${adelia_header_target} OBJECT "${adelia_header_source}")
        target_compile_features(${adelia_header_target} PRIVATE cxx_std_17)
        target_include_directories(${adelia_header_target} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        adelia_set_warnings(${adelia_header_target})
        adelia_enable_sanitizers(${adelia_header_target})
        add_dependencies(adelia_header_self_sufficiency ${adelia_header_target})
    endforeach()

    add_test(
        NAME adelia.package_consumer
        COMMAND ${CMAKE_COMMAND}
            -DADELIA_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DADELIA_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}
            -DADELIA_PACKAGE_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/package-install
            -DADELIA_CONSUMER_BUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/package-consumer-ctest
            -DADELIA_TEST_CONFIG=$<CONFIG>
            -DADELIA_CONSUMER_GENERATOR=${CMAKE_GENERATOR}
            -DADELIA_CONSUMER_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}
            -DADELIA_CONSUMER_GENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}
            -DADELIA_CONSUMER_GENERATOR_INSTANCE=${CMAKE_GENERATOR_INSTANCE}
            -DADELIA_CONSUMER_CXX_COMPILER=${CMAKE_CXX_COMPILER}
            -DADELIA_CONSUMER_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}
            -DADELIA_CONSUMER_SYSROOT=${CMAKE_SYSROOT}
            -DADELIA_CONSUMER_BUILD_TYPE=${CMAKE_BUILD_TYPE}
            -DADELIA_CONSUMER_CXX_FLAGS=${CMAKE_CXX_FLAGS}
            -DADELIA_CONSUMER_CXX_FLAGS_DEBUG=${CMAKE_CXX_FLAGS_DEBUG}
            -DADELIA_CONSUMER_CXX_FLAGS_RELEASE=${CMAKE_CXX_FLAGS_RELEASE}
            -DADELIA_CONSUMER_CXX_FLAGS_RELWITHDEBINFO=${CMAKE_CXX_FLAGS_RELWITHDEBINFO}
            -DADELIA_CONSUMER_CXX_FLAGS_MINSIZEREL=${CMAKE_CXX_FLAGS_MINSIZEREL}
            -DADELIA_CONSUMER_MSVC_RUNTIME_LIBRARY=${CMAKE_MSVC_RUNTIME_LIBRARY}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/AdeliaPackageConsumerTest.cmake
    )

    add_test(
        NAME adelia.add_subdirectory_consumer
        COMMAND ${CMAKE_COMMAND}
            -DADELIA_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DADELIA_CONSUMER_BUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/add-subdirectory-consumer-ctest
            -DADELIA_TEST_CONFIG=$<CONFIG>
            -DADELIA_CONSUMER_GENERATOR=${CMAKE_GENERATOR}
            -DADELIA_CONSUMER_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}
            -DADELIA_CONSUMER_GENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}
            -DADELIA_CONSUMER_GENERATOR_INSTANCE=${CMAKE_GENERATOR_INSTANCE}
            -DADELIA_CONSUMER_CXX_COMPILER=${CMAKE_CXX_COMPILER}
            -DADELIA_CONSUMER_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}
            -DADELIA_CONSUMER_SYSROOT=${CMAKE_SYSROOT}
            -DADELIA_CONSUMER_BUILD_TYPE=${CMAKE_BUILD_TYPE}
            -DADELIA_CONSUMER_CXX_FLAGS=${CMAKE_CXX_FLAGS}
            -DADELIA_CONSUMER_CXX_FLAGS_DEBUG=${CMAKE_CXX_FLAGS_DEBUG}
            -DADELIA_CONSUMER_CXX_FLAGS_RELEASE=${CMAKE_CXX_FLAGS_RELEASE}
            -DADELIA_CONSUMER_CXX_FLAGS_RELWITHDEBINFO=${CMAKE_CXX_FLAGS_RELWITHDEBINFO}
            -DADELIA_CONSUMER_CXX_FLAGS_MINSIZEREL=${CMAKE_CXX_FLAGS_MINSIZEREL}
            -DADELIA_CONSUMER_MSVC_RUNTIME_LIBRARY=${CMAKE_MSVC_RUNTIME_LIBRARY}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/AdeliaAddSubdirectoryConsumerTest.cmake
    )
    endif()
endif()

install(
    TARGETS adelia_core adelia_graph_config adelia_durable adelia_workflow adelia_authority adelia_runtime adelia_embedded_host adelia_standard_nodes adelia_agent adelia_integration adelia_observability
    EXPORT adeliaTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(
    DIRECTORY src/adelia
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    COMPONENT PublicHeaders
    FILES_MATCHING
        PATTERN "*.hpp"
        PATTERN "detail" EXCLUDE
        PATTERN "file_store_test_support.hpp" EXCLUDE
        PATTERN "session_test_support.hpp" EXCLUDE
)
install(FILES src/adelia.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} COMPONENT PublicHeaders)
# The extracted SDK carries only reviewed documentation. Preserve its relative
# links to examples and the three source fixtures cited by these guides.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/adelia-sdk-provenance.json"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/docs/INTRODUCTION.md")
    install(DIRECTORY docs examples DESTINATION ${CMAKE_INSTALL_DOCDIR}
        COMPONENT Documentation)
    install(FILES LICENSE THIRD_PARTY_NOTICES.md README.md README-RU.md
        DESTINATION ${CMAKE_INSTALL_DOCDIR} COMPONENT Documentation)
    install(FILES tests/unit/graph_builder_tests.cpp tests/unit/typed_nodes_tests.cpp
        DESTINATION ${CMAKE_INSTALL_DOCDIR}/tests/unit COMPONENT Documentation)
    install(FILES src/adelia/integration/ProviderAttempt.hpp
        DESTINATION ${CMAKE_INSTALL_DOCDIR}/src/adelia/integration
        COMPONENT Documentation)
endif()
install(
    EXPORT adeliaTargets
    NAMESPACE adelia::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/adelia
)
configure_package_config_file(
    cmake/adeliaConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/adeliaConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/adelia
)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/adeliaConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    # The 0.1 beta line promises compatibility only within the 0.1 minor
    # line; a future 0.2 release may change the public API.
    COMPATIBILITY SameMinorVersion
)
install(
    FILES
        ${CMAKE_CURRENT_BINARY_DIR}/adeliaConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/adeliaConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/adelia
)
