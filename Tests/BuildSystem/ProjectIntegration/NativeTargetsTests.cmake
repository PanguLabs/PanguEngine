cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/ProjectTestHelpers.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/SharedHostFixture.cmake")

_pangu_prepare_engine_producer()
file(MAKE_DIRECTORY "${producer}/Projects/OriginGame")
file(WRITE "${producer}/Projects/OriginGame/Project.toml" "invalid manifest = [")
_pangu_run_project_command(PASS "" ${configureProducer})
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
set(staticBuild "${PANGU_TEST_ROOT}/M")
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

set(fixture "${PANGU_TEST_ROOT}/Engine")
file(MAKE_DIRECTORY "${fixture}/Projects")
foreach(name IN ITEMS OriginGame X1Game X2Game)
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/${name}" DESTINATION "${fixture}/Projects" PATTERN Build EXCLUDE)
endforeach()
function(_pangu_write_test_module projectRoot module)
    set(dir "${projectRoot}/Source/${module}")
    file(MAKE_DIRECTORY "${dir}")
    file(
        WRITE "${dir}/${module}Module.h"
        "#pragma once\n#include <ModuleDescriptor.h>\nnamespace pg::project::${module} {\n"
        "inline constexpr module::ModuleId kModuleId{.Bytes = {std::byte{1}}};\n"
        "const module::ModuleDefinition* QueryModule() noexcept;\n}\n"
    )
    file(
        WRITE "${dir}/${module}Module.cpp"
        "#include \"${module}Module.h\"\nnamespace pg::project::${module} {\n"
        "const module::ModuleDefinition* QueryModule() noexcept { return nullptr; }\n}\n"
    )
endfunction()
foreach(pair IN ITEMS "A_B/C" "A/B_C" "OFF/Logic")
    string(
        REPLACE "/"
        ";"
        fields
        "${pair}"
    )
    list(GET fields 0 name)
    list(GET fields 1 module)
    set(projectRoot "${fixture}/Projects/${name}")
    _pangu_write_test_module("${projectRoot}" "${module}")
    file(WRITE "${projectRoot}/Project.toml" "[project]\nname='${name}'\n[modules]\ngame='${module}'\n")
endforeach()
_pangu_write_test_module("${projectRoot}" OFF)
file(APPEND "${projectRoot}/Project.toml" "editor='OFF'\n")
file(
    WRITE "${fixture}/CMakeLists.txt"
    [=[
cmake_minimum_required(VERSION 4.0)
project(NativeProjects LANGUAGES C CXX)
add_subdirectory("${PANGU_ENGINE_SOURCE_DIR}" Engine EXCLUDE_FROM_ALL)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguProjects.cmake")
if(DEFINED SELECTION)
    pangu_add_projects(ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}" PROJECT "${SELECTION}")
else()
    pangu_add_projects(ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/module-suffix.txt" "${CMAKE_SHARED_LIBRARY_SUFFIX}")
]=]
)
foreach(kind IN ITEMS Game Editor)
    set(binary "${PANGU_TEST_ROOT}/${kind}")
    _pangu_run_project_command(
        PASS
        ""
        "${CMAKE_COMMAND}"
        -S
        "${fixture}"
        -B
        "${binary}"
        -G
        Ninja
        ${projectCompilerArgs}
        "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
        "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
        -DCMAKE_BUILD_TYPE=Release
        -DBUILD_TESTING=OFF
        -DPANGU_LINK_MODE=Modular
        "-DPANGU_TARGET_KIND=${kind}"
    )
    set(build
        "${CMAKE_COMMAND}"
        --build
        "${binary}"
    )
    _pangu_run_project_command(PASS "" ${build})
    file(READ "${binary}/module-suffix.txt" suffix)
    foreach(
        module
        IN
        ITEMS
            OriginGame
            X1Game
            X2Game
            OriginEditor
            C
            B_C
            OFF
    )
        file(GLOB_RECURSE products "${binary}/Projects/*Pangu${kind}-${module}${suffix}")
        if(kind STREQUAL Game AND (module STREQUAL OriginEditor OR module STREQUAL "OFF"))
            if(products)
                message(FATAL_ERROR "Editor module in Game build: ${products}")
            endif()
        elseif(NOT products)
            message(FATAL_ERROR "Missing built Pangu${kind}-${module}")
        endif()
    endforeach()
    _pangu_run_project_command(
        PASS
        ""
        ${build}
        --target
        "Pangu${kind}"
        "OriginGameFor${kind}"
        "X1GameFor${kind}"
        "X2GameFor${kind}"
    )
endforeach()
set(originSource "${fixture}/Projects/OriginGame/Source/OriginGame")
file(WRITE "${originSource}/Additional.cpp" "static_assert(true);\n")
file(APPEND "${fixture}/Projects/X2Game/Source/X2Game/X2GameModule.cpp" "\n#error X2_neighbor_must_fail\n")
_pangu_run_project_command(
    PASS
    ""
    ${build}
    --target
    OriginGameForEditor
)
file(
    GLOB_RECURSE objects
    "${binary}/Projects/*Additional.cpp.o"
    "${binary}/Projects/*Additional.cpp.obj"
)
if(NOT objects)
    message(FATAL_ERROR "Incremental build did not compile Additional.cpp")
endif()
_pangu_run_project_command(
    FAIL
    X2_neighbor_must_fail
    ${build}
    --target
    PanguEditor
)
file(REMOVE "${originSource}/Additional.cpp")
_pangu_run_project_command(
    PASS
    ""
    ${build}
    --target
    OriginGameForEditor
)
file(READ "${binary}/build.ninja" graph)
if(graph MATCHES "Additional[.]cpp")
    message(FATAL_ERROR "Removed source still present in Ninja graph")
endif()
set(selected "${fixture}/Selected")
_pangu_write_test_module("${selected}" Before)
_pangu_write_test_module("${selected}" After)
set(manifest "${selected}/Custom.toml")
file(WRITE "${manifest}" "[project]\nname='2-Game'\n[modules]\ngame='Before'\n")
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    -S
    "${fixture}"
    -B
    "${binary}"
    "-DSELECTION=${manifest}"
)
_pangu_run_project_command(
    PASS
    ""
    ${build}
    --target
    2-GameForEditor
)
file(WRITE "${manifest}" "[project]\nname='2-Game'\n[modules]\ngame='After'\n")
_pangu_run_project_command(
    PASS
    ""
    ${build}
    --target
    2-GameForEditor
)
file(GLOB_RECURSE products "${binary}/Projects/2-Game/*PanguEditor-After${suffix}")
if(NOT products)
    message(FATAL_ERROR "Changing selected Custom.toml did not build its new module")
endif()
