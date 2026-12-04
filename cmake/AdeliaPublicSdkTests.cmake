# Exported as cmake/AdeliaPublicSdkTests.cmake by the reviewed DX profile.
# This is the public conformance subset; private experiments are not exported.
message(STATUS "ADELIA public SDK conformance test profile")

add_library(adelia_test_support INTERFACE)
add_library(adelia::test_support ALIAS adelia_test_support)
target_include_directories(adelia_test_support INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/support")

function(adelia_sdk_test name source)
    add_executable(adelia_sdk_${name} "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
    target_link_libraries(adelia_sdk_${name} PRIVATE adelia::test_support ${ARGN})
    adelia_set_warnings(adelia_sdk_${name})
    adelia_enable_sanitizers(adelia_sdk_${name})
    add_test(NAME adelia.sdk.${name} COMMAND adelia_sdk_${name})
endfunction()

adelia_sdk_test(core tests/unit/core_tests.cpp adelia::core)
adelia_sdk_test(value_assignment tests/unit/value_assignment_tests.cpp adelia::core)
adelia_sdk_test(runtime tests/unit/runtime_tests.cpp adelia::runtime)
adelia_sdk_test(graph_config tests/unit/graph_config_tests.cpp adelia::graph_config)
target_include_directories(adelia_sdk_graph_config PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/examples/embedded_graph_consumer")
adelia_sdk_test(standard_nodes tests/unit/standard_nodes_tests.cpp adelia::standard_nodes)
adelia_sdk_test(embedded_host tests/unit/embedded_host_tests.cpp adelia::embedded_host)
adelia_sdk_test(workflow_ir tests/unit/workflow_ir_tests.cpp adelia::workflow)
adelia_sdk_test(coordinator tests/unit/a8_coordinator_tests.cpp adelia::workflow)
adelia_sdk_test(join tests/unit/a8_join_tests.cpp adelia::workflow)
adelia_sdk_test(durable_protocol tests/unit/d1_durable_protocol_tests.cpp adelia::durable)
adelia_sdk_test(durable_file tests/unit/d1_file_store_tests.cpp adelia::durable)
adelia_sdk_test(durable_exceptions tests/unit/d1_publication_exception_tests.cpp adelia::durable)
adelia_sdk_test(agent tests/unit/agent_tests.cpp adelia::agent)
adelia_sdk_test(authority tests/unit/authority_tests.cpp adelia::authority)
adelia_sdk_test(port_emission tests/unit/port_emission_tests.cpp adelia::standard_nodes)
adelia_sdk_test(runtime_checkpoint tests/unit/runtime_checkpoint_tests.cpp adelia::runtime)
adelia_sdk_test(runtime_reports tests/unit/runtime_reports_tests.cpp adelia::runtime)
adelia_sdk_test(typed_nodes tests/unit/typed_nodes_tests.cpp adelia::standard_nodes)
adelia_sdk_test(graph_builder tests/unit/graph_builder_tests.cpp adelia::standard_nodes)
adelia_sdk_test(fixed_workflow_recovery tests/unit/fixed_workflow_recovery_tests.cpp adelia::workflow)
adelia_sdk_test(durable_workflow tests/unit/durable_workflow_tests.cpp adelia::integration)
adelia_sdk_test(provider_attempt tests/unit/provider_attempt_tests.cpp adelia::integration)
adelia_sdk_test(starter_nodes tests/unit/starter_nodes_tests.cpp adelia::standard_nodes)
adelia_sdk_test(observability tests/unit/observability_tests.cpp adelia::observability)

if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # These tests witness allocations inside the standard library as well.
    foreach(adelia_allocation_test IN ITEMS value_assignment durable_exceptions coordinator graph_builder fixed_workflow_recovery provider_attempt starter_nodes)
        target_link_options(adelia_sdk_${adelia_allocation_test} PRIVATE -static-libstdc++)
    endforeach()
endif()

if(ADELIA_BUILD_EXAMPLES)
    foreach(adelia_example IN ITEMS static_dialogue_replay embedded_graph_consumer
            embedded_graph_host standard_node_consumer mgc_integration_demo recorded_text_loop
            hello_world hello_graph temperature_sensor logical_time run_report workflow_definition_plan
            workflow_coordinator snapshot_replay fake_http memory_recall memory_maintenance durable_workflow
            starter_components observability coding_agent)
        if(adelia_example STREQUAL observability)
            add_test(NAME adelia.sdk.example.${adelia_example}
                COMMAND $<TARGET_FILE:adelia_observability_demo>)
        else()
            add_test(NAME adelia.sdk.example.${adelia_example}
                COMMAND $<TARGET_FILE:adelia_${adelia_example}>)
        endif()
    endforeach()
endif()
