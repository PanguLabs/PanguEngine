# 该无窗口宿主在启动时注册自己的 Query，独立拥有 EngineHost 生命周期。
add_executable(InputConsumer "${PANGU_PROJECT_OWNER_SOURCE}/Main.cpp")
target_link_libraries(InputConsumer PRIVATE PanguBuildOptions Pangu::Input Pangu::EngineHost)
set_target_properties(InputConsumer PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Bin/InputConsumer")
pangu_stage_host_runtime(TARGET InputConsumer APPLICATION)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/InputConsumerArtifacts.cmake"
    CONTENT "set(executable [==[$<TARGET_FILE:InputConsumer>]==])\n")
