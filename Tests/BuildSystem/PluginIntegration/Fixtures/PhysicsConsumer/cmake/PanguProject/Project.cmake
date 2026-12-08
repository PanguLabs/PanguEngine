add_executable(PhysicsConsumer "${PANGU_PROJECT_OWNER_SOURCE}/PhysicsConsumer.cpp")
target_link_libraries(PhysicsConsumer PRIVATE PanguBuildOptions FixtureEnginePhysics)
pangu_stage_host_runtime(TARGET PhysicsConsumer)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/PhysicsConsumer.txt" CONTENT "$<TARGET_FILE:PhysicsConsumer>")
