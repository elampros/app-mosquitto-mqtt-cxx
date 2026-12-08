include(FetchContent)

# Catch2 v2 on purpose: v3 requires C++14, and these tests exist partly to show
# that the library really does build and behave under C++11.
#
# Fetched unconditionally rather than probed for with find_package: a v3 install
# satisfies find_package(Catch2) and defines the same Catch2::Catch2 target,
# which then shadows the v2 one and sends the compiler to the wrong headers.
FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v2.13.10
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(Catch2)

add_executable(mqttw_tests
    test_main.cpp
    test_basics.cpp
    test_topic.cpp
    test_config.cpp
    test_client.cpp
    test_settings.cpp
    test_json.cpp)

target_link_libraries(mqttw_tests PRIVATE mqttw Catch2::Catch2)
target_include_directories(mqttw_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(mqttw_tests PRIVATE -Wall -Wextra)
endif()

add_test(NAME unit COMMAND mqttw_tests)

# The integration tests need a broker, so they are a separate binary with their
# own CTest label and are left out of the default run:
#
#   docker compose -f docker/compose.yml up -d
#   cmake -S . -B build -DMQTTW_INTEGRATION_TESTS=ON && cmake --build build
#   ctest --test-dir build -L integration -V
add_executable(mqttw_integration test_main.cpp test_integration.cpp
                               test_vault_integration.cpp)
target_link_libraries(mqttw_integration PRIVATE mqttw Catch2::Catch2)
target_include_directories(mqttw_integration PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(mqttw_integration PRIVATE -Wall -Wextra)
endif()

if(MQTTW_INTEGRATION_TESTS)
    add_test(NAME integration COMMAND mqttw_integration)
    set_tests_properties(integration PROPERTIES LABELS integration TIMEOUT 120)
endif()
