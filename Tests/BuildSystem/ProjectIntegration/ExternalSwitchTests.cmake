cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/ProjectTestHelpers.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/SharedHostFixture.cmake")
set(common
    -G
    Ninja
    ${projectCompilerArgs}
    -DCMAKE_BUILD_TYPE=Release
    -DBUILD_TESTING=OFF
    "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
    "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
)
if(CMAKE_HOST_WIN32)
    set(suffix .exe)
else()
    set(ENV{HOME} "${PANGU_TEST_ROOT}")
endif()
_pangu_prepare_shared_host_fixture(Editor)
set(host "${sharedBinary}/Bin/PanguEditor${suffix}")
file(SHA256 "${sharedBinary}/build.ninja" engineGraph)
file(TIMESTAMP "${host}" hostStamp "%s%f" UTC)
foreach(name IN ITEMS OriginGame X2Game)
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/${name}" DESTINATION "${PANGU_TEST_ROOT}" PATTERN Build EXCLUDE)
    set(projectRoot "${PANGU_TEST_ROOT}/${name}")
    _pangu_configure_shared_host_project("${projectRoot}" "${name}")
    set(binary "${projectBinary}")
    _pangu_build_project_fixture("${name}ForEditor")
    _pangu_run_project_command(
        PASS
        "${name} activated"
        "${host}"
        --project
        "${projectRoot}/Project.toml"
    )
endforeach()
file(SHA256 "${sharedBinary}/build.ninja" afterGraph)
file(TIMESTAMP "${host}" afterHost "%s%f" UTC)
if(NOT afterGraph STREQUAL engineGraph OR NOT afterHost STREQUAL hostStamp)
    message(FATAL_ERROR "Building external projects modified the shared Engine graph or host")
endif()
file(GLOB_RECURSE manifests "${PANGU_TEST_ROOT}/Project.run.json")
foreach(manifest IN LISTS manifests)
    file(READ "${manifest}" json)
    string(JSON owner GET "${json}" project)
    if(owner STREQUAL X2Game)
        _pangu_reject_test_text("${json}" "Origin")
        set(foundB TRUE)
    endif()
endforeach()
if(NOT foundB)
    message(FATAL_ERROR "Missing X2Game manifest")
endif()
_pangu_run_project_command(
    PASS
    "OriginEditor registered for OriginGame"
    "${host}"
    --project
    "${PANGU_TEST_ROOT}/OriginGame/Project.toml"
)

file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Templates/PanguProject/CMakeLists.txt" DESTINATION "${projectRoot}")
file(WRITE "${projectRoot}/Engine.commit" "${engineHead}\n")
set(binary "${PANGU_TEST_ROOT}/M")

set(mono
    "${CMAKE_COMMAND}"
    -S
    "${projectRoot}"
    -B
    "${binary}"
    ${common}
    "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
    "-DPANGU_ENGINE_BUILD_ROOT=${binary}/Engine"
)
_pangu_run_project_command(
    FAIL
    "PANGU_ENGINE_SOURCE_DIR"
    ${mono}
    "-DPANGU_ENGINE_SOURCE_DIR=${projectRoot}"
)
_pangu_require_test_text("${commandOutput}" "${engineHead}")
file(WRITE "${projectRoot}/Engine.commit" "0000000000000000000000000000000000000000\n")
_pangu_run_project_command(
    FAIL
    "Git lock mismatch"
    ${mono}
    -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=
)
_pangu_run_project_command(
    FAIL
    "Git lock mismatch"
    ${mono}
    -UPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE
)
file(WRITE "${projectRoot}/Engine.commit" "${engineHead}\n")
_pangu_run_project_command(PASS "" ${mono})
_pangu_build_project_fixture(X2GameForGame)
file(GLOB_RECURSE executables "${PANGU_TEST_ROOT}/X2Game${suffix}")
if(NOT executables)
    message(FATAL_ERROR "Missing X2Game executable")
endif()
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    --build
    "${binary}"
    --target
    help
)
foreach(other IN ITEMS X1GameForGame OriginGameForGame)
    _pangu_reject_test_text("${commandOutput}" "${other}")
endforeach()

# 配置独立图并从实际 Foundation 对象目录核对模板的默认引擎平台根。
set(defaultBinary "${PANGU_TEST_ROOT}/Default")
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    -S
    "${projectRoot}"
    -B
    "${defaultBinary}"
    ${common}
    "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
)
file(
    STRINGS "${defaultBinary}/CMakeFiles/TargetDirectories.txt"
    foundation
    REGEX "/Targets/Source/Runtime/Foundation/CMakeFiles/PanguFoundation[.]dir$"
)
if(CMAKE_HOST_WIN32)
    set(platformRoot "${PANGU_ENGINE_SOURCE_DIR}/Build/Windows")
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    set(platformRoot "$ENV{HOME}/PanguEngineBuild/macOS")
else()
    set(platformRoot "$ENV{HOME}/PanguEngineBuild/Linux")
endif()
file(REAL_PATH "${platformRoot}/Game/Monolithic/Release" expectedParent)
string(
    REGEX REPLACE "/Targets/Source/Runtime/Foundation/CMakeFiles/PanguFoundation[.]dir$"
    ""
    engineRoot
    "${foundation}"
)
file(REAL_PATH "${engineRoot}" engineRoot)
cmake_path(GET engineRoot PARENT_PATH parent)
cmake_path(GET engineRoot FILENAME context)
if(NOT parent STREQUAL expectedParent OR NOT context MATCHES "^External-[0-9a-f]+$")
    message(FATAL_ERROR "Unexpected Foundation object directory: ${foundation}; expected under ${expectedParent}")
endif()
file(READ "${engineRoot}/Generated/BuildContext/CurrentProject.json" ownership)
string(JSON owner GET "${ownership}" project_build)
file(REAL_PATH "${defaultBinary}" expectedOwner)
if(NOT owner STREQUAL expectedOwner)
    message(FATAL_ERROR "Default Engine root belongs to another build: ${owner}")
endif()
file(REMOVE_RECURSE "${engineRoot}")
