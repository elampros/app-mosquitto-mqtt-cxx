# Two programs, because between them they use the whole interface: one that
# only publishes, one that only listens. Both are small enough to read in a
# minute and are the thing to copy from when starting something new.

add_executable(mqttw_publish publish_demo.cpp)
target_link_libraries(mqttw_publish PRIVATE mqttw)

add_executable(mqttw_subscribe subscribe_demo.cpp)
target_link_libraries(mqttw_subscribe PRIVATE mqttw)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(mqttw_publish   PRIVATE -Wall -Wextra)
    target_compile_options(mqttw_subscribe PRIVATE -Wall -Wextra)
endif()
