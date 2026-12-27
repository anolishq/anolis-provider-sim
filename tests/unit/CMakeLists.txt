add_executable(provider_unit_tests
    config_parser_test.cpp
    configured_faults_test.cpp
    device_physics_test.cpp
    fault_injection_test.cpp
    logger_test.cpp
    ${CMAKE_SOURCE_DIR}/src/config.cpp
    ${CMAKE_SOURCE_DIR}/src/config_schema.cpp
    ${CMAKE_SOURCE_DIR}/src/chaos/configured_faults.cpp
    ${CMAKE_SOURCE_DIR}/src/chaos/fault_injection.cpp
    ${CMAKE_SOURCE_DIR}/src/logging/logger.cpp
    ${CMAKE_SOURCE_DIR}/src/devices/analogsensor/analogsensor_device.cpp
    ${CMAKE_SOURCE_DIR}/src/devices/common/signal_registry.cpp
    ${CMAKE_SOURCE_DIR}/src/devices/tempctl/tempctl_device.cpp
)

target_include_directories(provider_unit_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries(provider_unit_tests PRIVATE
    GTest::gtest_main
    anolis::provider_sdk
    anolis::provider_sdk_config
    protobuf::libprotobuf
    yaml-cpp::yaml-cpp
)

anolis_provider_sim_apply_warnings(provider_unit_tests)

if(WIN32)
    target_compile_definitions(provider_unit_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

include(GoogleTest)
gtest_discover_tests(provider_unit_tests
    TEST_PREFIX provider.unit.
    DISCOVERY_TIMEOUT 30
    PROPERTIES
        LABELS "unit"
        TIMEOUT 30
)
