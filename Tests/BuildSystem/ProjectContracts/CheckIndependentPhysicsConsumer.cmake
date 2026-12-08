set(physicsSource "${behaviorEngine}/Projects/PhysicsConsumer")
set(physicsRoot "${PANGU_TEST_ROOT}/PhysicsConsumer")
set(physicsBinary "${physicsRoot}/Build")
set(physicsProducer "${physicsRoot}/EngineBuild")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/../PluginIntegration/Fixtures/PhysicsConsumer/"
    DESTINATION "${physicsSource}")
file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/X2Game/Source/X2Game" DESTINATION "${physicsSource}/Source")
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -S "${physicsSource}" -B "${physicsBinary}"
    -G Ninja ${projectCompilerArgs} ${behaviorToolArgs} -DCMAKE_BUILD_TYPE=Release
    "-DPANGU_ENGINE_SOURCE_DIR=${behaviorEngine}" "-DPANGU_ENGINE_BUILD_ROOT=${physicsProducer}"
    -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE=Modular -DBUILD_TESTING=OFF)
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${physicsBinary}"
    --parallel "${PANGU_TEST_BUILD_JOBS}" --target PhysicsConsumer)
file(READ "${physicsBinary}/PhysicsConsumer.txt" executable)
_pangu_run_project_command(PASS "" "${executable}")
file(GLOB_RECURSE unrelated
    "${physicsBinary}/*X2GameModule.cpp.obj" "${physicsBinary}/*X2GameModule.cpp.o"
    "${physicsProducer}/Bin/*PanguRenderer*" "${physicsProducer}/Lib/*PanguRenderer*"
    "${physicsProducer}/Bin/*FixtureUnselected*" "${physicsProducer}/Lib/*FixtureUnselected*")
if(unrelated)
    message(FATAL_ERROR "The independent Physics consumer built unrelated runtime or Game artifacts: ${unrelated}")
endif()
