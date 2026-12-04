cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/ProjectTestHelpers.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/SharedHostFixture.cmake")

function(_pangu_capture_shared_actions build output)
    file(STRINGS "${build}/.ninja_log" entries)
    set(keys)
    foreach(entry IN LISTS entries)
        if(entry MATCHES "^[0-9]+\t[0-9]+\t[0-9]+\t([^\t]+)\t[0-9a-f]+$")
            set(artifact "${CMAKE_MATCH_1}")
            if(artifact MATCHES "[.](o|obj)$|(^|/)(Bin|Lib)/")
                string(SHA256 key "${artifact}")
                set("record_${key}" "${entry}")
                list(APPEND keys "${key}")
            endif()
        endif()
    endforeach()
    list(REMOVE_DUPLICATES keys)
    list(SORT keys)
    set(records)
    foreach(key IN LISTS keys)
        list(APPEND records "${record_${key}}")
    endforeach()
    if(NOT records)
        message(FATAL_ERROR "No Engine artifact actions in ${build}/.ninja_log")
    endif()
    set("${output}" "${records}" PARENT_SCOPE)
endfunction()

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
_pangu_capture_shared_actions("${sharedBinary}" engineActions)
file(SHA256 "${sharedBinary}/compile_commands.json" engineCommands)
file(TIMESTAMP "${host}" hostStamp "%s%f" UTC)
_pangu_run_project_command(PASS "" "${sharedBinary}/BuildTools/PanguBuildTool/PanguBuildTool${suffix}"
    projects --engine-root "${PANGU_ENGINE_SOURCE_DIR}")
set(projects "${commandStdout}")
string(JSON count LENGTH "${projects}")
if(count EQUAL 0)
    message(FATAL_ERROR "Expected built-in project manifests")
endif()
math(EXPR last "${count} - 1")
foreach(index RANGE ${last})
    string(JSON name GET "${projects}" ${index} name)
    string(JSON sourceRoot GET "${projects}" ${index} root)
    set(projectRoot "${PANGU_TEST_ROOT}/${name}")
    file(COPY "${sourceRoot}/" DESTINATION "${projectRoot}" PATTERN Build EXCLUDE)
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
_pangu_capture_shared_actions("${sharedBinary}" afterActions)
file(SHA256 "${sharedBinary}/compile_commands.json" afterCommands)
file(TIMESTAMP "${host}" afterHost "%s%f" UTC)
if(NOT afterActions STREQUAL engineActions OR NOT afterCommands STREQUAL engineCommands OR NOT afterHost STREQUAL hostStamp)
    message(FATAL_ERROR "Building external projects rebuilt shared Engine artifacts or changed their compile commands")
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

set(name X2Game)
set(projectRoot "${PANGU_TEST_ROOT}/${name}")
file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Templates/PanguProject/CMakeLists.txt" DESTINATION "${projectRoot}")
set(label External)
set(module "${projectRoot}/Source/${name}")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/GameEntryFixture.h" DESTINATION "${module}")
configure_file("${CMAKE_CURRENT_LIST_DIR}/GameEntryModule.cpp.in" "${module}/${name}Module.cpp" @ONLY)
file(WRITE "${projectRoot}/Engine.commit" "${engineHead}\n")
set(binary "${PANGU_TEST_ROOT}/M")

set(mono
    "${CMAKE_COMMAND}"
    -S
    "${projectRoot}"
    ${common}
    "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
    "-DPANGU_ENGINE_BUILD_ROOT=${binary}/Engine"
)
_pangu_run_project_command(
    FAIL
    "PANGU_ENGINE_SOURCE_DIR"
    ${mono}
    -B "${PANGU_TEST_ROOT}/WrongCheckout"
    "-DPANGU_ENGINE_SOURCE_DIR=${projectRoot}"
)
_pangu_require_test_text("${commandOutput}" "${engineHead}")
list(APPEND mono -B "${binary}")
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
_pangu_run_project_command(FAIL "game External start X2Game FailStart" "${binary}/Bin/X2Game${suffix}" --scene FailStart)
_pangu_require_test_text("${commandOutput}" "X2Game activated")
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

# 默认生产根直接拥有 Foundation，项目图通过导入目标完成独立部署。
set(defaultBinary "${PANGU_TEST_ROOT}/Default")
set(defaultOptions ${common})
if(CMAKE_HOST_WIN32)
    # Windows 的默认生产根属于共享 checkout，不能持久记录夹具的 Meta 工具根。
    list(REMOVE_ITEM defaultOptions "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}")
endif()
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    -S
    "${projectRoot}"
    -B
    "${defaultBinary}"
    ${defaultOptions}
    "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
)
if(CMAKE_HOST_WIN32)
    set(platformRoot "${PANGU_ENGINE_SOURCE_DIR}/Build/Windows")
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    set(platformRoot "$ENV{HOME}/PanguEngineBuild/macOS")
else()
    set(platformRoot "$ENV{HOME}/PanguEngineBuild/Linux")
endif()
file(REAL_PATH "${platformRoot}/Game/Monolithic/Release" expectedEngine)
load_cache("${defaultBinary}" READ_WITH_PREFIX project_ PANGU_ENGINE_BUILD_ROOT)
file(REAL_PATH "${project_PANGU_ENGINE_BUILD_ROOT}" actualEngine)
if(NOT expectedEngine STREQUAL actualEngine)
    message(FATAL_ERROR "Unexpected template Engine root: ${actualEngine}, expected ${expectedEngine}")
endif()
file(READ "${actualEngine}/CMakeFiles/TargetDirectories.txt" engineTargets)
file(READ "${defaultBinary}/CMakeFiles/TargetDirectories.txt" projectTargets)
_pangu_require_test_text("${engineTargets}" "${actualEngine}/Targets/Source/Runtime/Foundation/CMakeFiles/PanguFoundation.dir")
_pangu_reject_test_text("${projectTargets}" "CMakeFiles/PanguFoundation.dir")
set(binary "${defaultBinary}")
_pangu_build_project_fixture(X2GameDeployGame)
file(RENAME "${binary}/Deploy" "${PANGU_TEST_ROOT}/MovedPackage")
file(RENAME "${projectRoot}" "${PANGU_TEST_ROOT}/MovedSource")
_pangu_run_project_command(FAIL "game External start X2Game FailStart"
    "${PANGU_TEST_ROOT}/MovedPackage/X2Game${suffix}" --scene FailStart)
_pangu_require_test_text("${commandOutput}" "X2Game activated")
_pangu_require_test_text("${commandOutput}" "EngineHost closed")
if(CMAKE_HOST_WIN32)
    _pangu_run_project_command(PASS "game External present requested"
        "${PANGU_TEST_ROOT}/MovedPackage/X2Game${suffix}" --scene Present)
    _pangu_require_test_text("${commandOutput}" "EngineHost closed")
endif()
set(packageManifest "${PANGU_TEST_ROOT}/MovedPackage/Project.run.json")
file(READ "${packageManifest}" original)
foreach(field IN ITEMS project gameModuleId)
    if(field STREQUAL project)
        set(value WrongGame)
    else()
        set(value 00000000000000000000000000000001)
    endif()
    string(JSON changed SET "${original}" "${field}" "\"${value}\"")
    file(WRITE "${packageManifest}" "${changed}")
    _pangu_run_project_command(FAIL "Deployment does not match linked project X2Game"
        "${PANGU_TEST_ROOT}/MovedPackage/X2Game${suffix}" --scene FailStart)
endforeach()
file(WRITE "${packageManifest}" "${original}")
