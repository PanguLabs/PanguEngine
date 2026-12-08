cmake_minimum_required(VERSION 4.0)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
pangu_require_googletest(RTTI ON)
add_executable(MyGameGameplayPluginTests PluginBehaviorTests.cpp)
set_target_properties(
    MyGameGameplayPluginTests
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${CMAKE_CURRENT_BINARY_DIR}"
)
target_link_libraries(
    MyGameGameplayPluginTests
    PRIVATE
        PanguBuildOptions
        MyGameGameplay
        ThirdParty::GoogleTestMain
)
pangu_stage_host_runtime(TARGET MyGameGameplayPluginTests)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/MyGameGameplayPluginTests.path"
    CONTENT "$<TARGET_FILE:MyGameGameplayPluginTests>\n")
