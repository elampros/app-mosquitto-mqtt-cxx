# Three programs. The first two use the interface directly - one publishes, one
# listens - and the third is the one to copy from: everything out of a
# configuration file, including the password, from the file or from Vault.
# All three are small enough to read in a minute.

add_executable(mqttw_publish publish_demo.cpp)
target_link_libraries(mqttw_publish PRIVATE mqttw)

add_executable(mqttw_subscribe subscribe_demo.cpp)
target_link_libraries(mqttw_subscribe PRIVATE mqttw)

add_executable(mqttw_config config_demo.cpp)
target_link_libraries(mqttw_config PRIVATE mqttw)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(mqttw_publish   PRIVATE -Wall -Wextra)
    target_compile_options(mqttw_subscribe PRIVATE -Wall -Wextra)
    target_compile_options(mqttw_config    PRIVATE -Wall -Wextra)
endif()
