file(MAKE_DIRECTORY "${producer}/Projects/OriginGame")
file(WRITE "${producer}/Projects/OriginGame/Project.toml" "invalid manifest = [")
_pangu_run_project_command(PASS "" ${configureProducer}
    -UPANGU_ENGINE_PLUGINS -UPANGU_ENGINE_MODULES -UPANGU_ENGINE_META_REQUESTS)
file(READ "${producerBuild}/compile_commands.json" commands)
_pangu_reject_test_text("${commands}" "OriginGame_")
set(consumer "${PANGU_TEST_ROOT}/EmptyConsumer")
file(MAKE_DIRECTORY "${consumer}")
file(WRITE "${consumer}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 4.0)
project(EmptyConsumer LANGUAGES C CXX)
include("${PANGU_ENGINE_BUILD_ROOT}/Generated/Engine/Config.cmake")
if(NOT TARGET Pangu::Module)
    message(FATAL_ERROR "Missing Engine imports")
endif()
get_target_property(type Pangu::Module TYPE)
if(PANGU_LINK_MODE STREQUAL "Modular")
    if(NOT TARGET PanguProjectHost OR NOT type STREQUAL "SHARED_LIBRARY")
        message(FATAL_ERROR "Missing shared Engine host or Module")
    endif()
    add_library(UsageCheck OBJECT "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/Foundation/Private/Error.cpp")
    target_link_libraries(UsageCheck PRIVATE PanguMetaUsage_PanguModule)
elseif(TARGET PanguProjectHost OR NOT type STREQUAL "STATIC_LIBRARY")
    message(FATAL_ERROR "Expected shareable static Engine libraries")
endif()
]=])
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -G Ninja -S "${consumer}" -B "${consumer}/Build"
    ${projectCompilerArgs} -DCMAKE_BUILD_TYPE=Release -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular
    "-DPANGU_ENGINE_BUILD_ROOT=${producerBuild}" "-DPANGU_ENGINE_SOURCE_DIR=${producer}")
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${producerBuild}")
include("${CMAKE_CURRENT_LIST_DIR}/EnginePluginSdkFixture.cmake")
_pangu_test_engine_plugin_sdk()
set(staticBuild "${PANGU_TEST_ROOT}/MonolithicBuild")
_pangu_run_project_command(PASS "" ${configureProducer} -B "${staticBuild}" -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE=Monolithic)
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -G Ninja -S "${consumer}" -B "${consumer}/Static"
    ${projectCompilerArgs} -DCMAKE_BUILD_TYPE=Release -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE=Monolithic
    "-DPANGU_ENGINE_BUILD_ROOT=${staticBuild}" "-DPANGU_ENGINE_SOURCE_DIR=${producer}")

foreach(argument IN ITEMS NAME ENGINE_ROOT)
    if(argument STREQUAL NAME)
        set(call
            [=[pangu_add_project_directory(SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/Project" BUILD_ROOT "${CMAKE_BINARY_DIR}/Out" NAME "")]=]
        )
        set(diagnostic "pangu_add_project_directory requires SOURCE_DIR")
    else()
        set(call [=[pangu_add_projects(ENGINE_ROOT "")]=])
        set(diagnostic "pangu_add_projects requires ENGINE_ROOT")
    endif()
    set(probe "${PANGU_TEST_ROOT}/Empty${argument}")
    file(MAKE_DIRECTORY "${probe}/Project")
    file(
        WRITE "${probe}/CMakeLists.txt"
        "cmake_minimum_required(VERSION 4.0)\nproject(EmptyArgument LANGUAGES NONE)\ninclude([=[${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguProjects.cmake]=])\n${call}\n"
    )
    _pangu_run_project_command(
        FAIL
        "${diagnostic}"
        "${CMAKE_COMMAND}"
        -G
        Ninja
        -S
        "${probe}"
        -B
        "${probe}/Build"
    )
endforeach()
