cmake_minimum_required(VERSION 4.0)
include("${projectFixtures}/ProjectTestHelpers.cmake")
_pangu_begin_test_run("${PANGU_TEST_ROOT}")
set(graph "${PANGU_TEST_ROOT}/Graph")
set(layoutEngine "${PANGU_TEST_ROOT}/LayoutEngine")
set(layoutProducer "${PANGU_TEST_ROOT}/LayoutProducer")
include("${projectFixtures}/SharedHostFixture.cmake")
include("${projectFixtures}/CheckProjectConsumerGraph.cmake")
_pangu_prepare_native_engine_fixture("${PANGU_ENGINE_SOURCE_DIR}" "${layoutEngine}" layoutToolArgs)
file(MAKE_DIRECTORY "${layoutEngine}/Projects")
_pangu_commit_fixture_engine("${layoutEngine}" layoutRevision)
foreach(name IN ITEMS Alpha Beta)
    set(project "${graph}/${name}")
    file(MAKE_DIRECTORY "${project}/cmake/PanguProject")
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/X2Game/Source/X2Game" DESTINATION "${project}/Source")
    file(WRITE "${project}/Project.toml" "[project]\nname='X2Game'\n[modules]\ngame='X2Game'\n")
    file(WRITE "${project}/Engine.commit" "${layoutRevision}\n")
    file(WRITE "${project}/Main.cpp" "int main() { return 0; }\n")
    file(WRITE "${project}/cmake/PanguProject/Project.cmake"
        "add_executable(${name} \"\${PANGU_PROJECT_OWNER_SOURCE}/Main.cpp\")\n"
        "target_link_libraries(${name} PRIVATE PanguBuildOptions Pangu::Module)\n"
        "pangu_meta_host_catalog(TARGET ${name})\n")
endforeach()
set(configureOptions -G Ninja ${projectCompilerArgs}
    "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
    "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
    -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE=Monolithic)
function(_pangu_configure_layout_consumer expected diagnostic source binary)
    _pangu_run_project_command("${expected}" "${diagnostic}"
        "${CMAKE_COMMAND}" -S "${layoutEngine}/cmake/ProjectConsumer" -B "${binary}"
        ${configureOptions} ${layoutToolArgs} "-DPANGU_ENGINE_SOURCE_DIR=${layoutEngine}"
        "-DPANGU_ENGINE_BUILD_ROOT=${layoutProducer}" "-DPANGU_PROJECT_MANIFEST=${source}/Project.toml")
    if(expected STREQUAL "PASS")
        _pangu_check_project_consumer_graph("${binary}" "${layoutProducer}")
    endif()
endfunction()
foreach(name IN ITEMS Alpha Beta)
    _pangu_configure_layout_consumer(PASS "" "${graph}/${name}" "${PANGU_TEST_ROOT}/${name}Build")
endforeach()

set(binary "${PANGU_TEST_ROOT}/AlphaBuild")
if(CMAKE_HOST_WIN32)
    set(toolSuffix .exe)
endif()
set(tool "${binary}/BuildTools/PanguBuildTool/PanguBuildTool${toolSuffix}")
set(reserved "${PANGU_TEST_ROOT}/ReservedGraph")
pangu_claim_config_root(ROOT "${reserved}" ROLE Project SOURCE "${graph}/Alpha")
_pangu_configure_layout_consumer(FAIL "Configuration root owner conflict" "${graph}/Beta" "${reserved}")
if(EXISTS "${reserved}/Targets" OR EXISTS "${reserved}/build.ninja")
    message(FATAL_ERROR "A conflicting Project generated targets in the claimed configuration root")
endif()
set(platformRoot "${PANGU_TEST_ROOT}/Platform root")
set(configRoot "${platformRoot}/Game/Monolithic/Release")
_pangu_run_project_command(
    PASS
    ""
    "${tool}"
    config-root
    --platform-root
    "${platformRoot}/../Platform root"
    --kind
    Game
    --mode
    Monolithic
    --config
    Release
)
if(NOT commandStdout STREQUAL "${configRoot}\n" OR EXISTS "${platformRoot}")
    message(FATAL_ERROR "config-root must print the normalized path on one line without creating it: ${commandStdout}")
endif()
set(linkPlatform "${PANGU_TEST_ROOT}/Links")
set(linkParent "${linkPlatform}/Game/Modular")
set(platformAlias "${PANGU_TEST_ROOT}/PlatformAlias")
file(MAKE_DIRECTORY "${linkParent}/Debug")
function(_pangu_create_layout_link target link)
    if(CMAKE_HOST_WIN32)
        _pangu_run_project_command(
            PASS
            ""
            "${CMAKE_COMMAND}"
            -E
            env
            "PANGU_LAYOUT_TEST_TARGET=${target}"
            "PANGU_LAYOUT_TEST_LINK=${link}"
            powershell.exe
            -NoProfile
            -NonInteractive
            -Command
            [=[New-Item -ItemType Junction -Path $env:PANGU_LAYOUT_TEST_LINK -Target $env:PANGU_LAYOUT_TEST_TARGET -ErrorAction Stop | Out-Null]=]
        )
    else()
        file(
            CREATE_LINK
                "${target}"
                "${link}"
            SYMBOLIC
        )
    endif()
endfunction()
_pangu_create_layout_link("${linkParent}/Debug" "${linkParent}/Release")
_pangu_create_layout_link("${linkParent}" "${linkPlatform}/Game/Monolithic")
_pangu_create_layout_link("${linkPlatform}/Game" "${linkPlatform}/Editor")
_pangu_create_layout_link("${linkPlatform}" "${platformAlias}")
set(linkConfigCommand
    "${tool}"
    config-root
    --platform-root
    "${platformAlias}"
    --kind
    Game
    --mode
    Modular
    --config
)
_pangu_run_project_command(
    PASS
    ""
    ${linkConfigCommand}
    Debug
)
if(NOT commandStdout STREQUAL "${linkParent}/Debug\n")
    message(FATAL_ERROR "config-root did not normalize the platform alias: ${commandStdout}")
endif()
_pangu_run_project_command(
    FAIL
    "redirected"
    ${linkConfigCommand}
    Release
)
set(linkedSuffix
    "${tool}"
    config-root
    --platform-root
    "${platformAlias}"
    --config
    Debug
)
_pangu_run_project_command(
    FAIL
    "redirected"
    ${linkedSuffix}
    --kind
    Game
    --mode
    Monolithic
)
_pangu_run_project_command(
    FAIL
    "redirected"
    ${linkedSuffix}
    --kind
    Editor
    --mode
    Modular
)
_pangu_run_project_command(
    FAIL
    "Unsupported Pangu target"
    "${tool}"
    config-root
    --platform-root
    "${platformRoot}"
    --kind
    Editor
    --mode
    Monolithic
    --config
    Release
)
_pangu_run_project_command(
    FAIL
    "valid single configuration"
    "${tool}"
    config-root
    --platform-root
    "${platformRoot}"
    --kind
    Game
    --mode
    Modular
    --config
    ../Release
)
_pangu_run_project_command(
    FAIL
    "must be absolute"
    "${tool}"
    config-root
    --platform-root
    relative
    --kind
    Editor
    --mode
    Modular
    --config
    Debug
)

set(claimFixture "${PANGU_TEST_ROOT}/Claim.cmake")
file(
    WRITE "${claimFixture}"
    [=[
cmake_minimum_required(VERSION 4.0)
include("${engine}/cmake/PanguBuildLayout.cmake")
if(standalone)
    set(CMAKE_SYSTEM_NAME Windows)
    set(CMAKE_CURRENT_SOURCE_DIR "${source}")
    set(CMAKE_BINARY_DIR "${root}")
    pangu_claim_standalone_engine_config_root()
else()
    pangu_claim_config_root(ROOT "${root}" ROLE "${role}" SOURCE "${source}")
endif()
]=]
)
set(claim
    "${CMAKE_COMMAND}"
    "-Dengine=${PANGU_ENGINE_SOURCE_DIR}"
    "-Droot=${configRoot}"
)
function(_pangu_run_claim expected diagnostic role source)
    _pangu_run_project_command(
        "${expected}"
        "${diagnostic}"
        ${claim}
        "-Drole=${role}"
        "-Dsource=${source}"
        -P
        "${claimFixture}"
    )
    set(commandOutput "${commandOutput}" PARENT_SCOPE)
endfunction()
file(MAKE_DIRECTORY "${configRoot}/Native")
file(WRITE "${configRoot}/Native/CMakeCache.txt" "old nested cache\n")
file(SHA256 "${configRoot}/Native/CMakeCache.txt" nativeCacheBefore)
foreach(projectSource IN ITEMS "${graph}/Alpha" "${graph}/Beta/../Alpha")
    _pangu_run_claim(PASS "" Project "${projectSource}")
endforeach()
file(SHA256 "${configRoot}/Native/CMakeCache.txt" nativeCacheAfter)
if(NOT nativeCacheBefore STREQUAL nativeCacheAfter)
    message(FATAL_ERROR "Claiming a parent configuration root modified a legacy Native child")
endif()
set(sameNameSource "${PANGU_TEST_ROOT}/Other/Alpha")
file(MAKE_DIRECTORY "${sameNameSource}")
_pangu_run_claim(FAIL "owner conflict" Project "${sameNameSource}")
_pangu_require_test_text("${commandOutput}" "${graph}/Alpha")
_pangu_require_test_text("${commandOutput}" "${sameNameSource}")
_pangu_run_claim(FAIL "owner conflict" Engine "${graph}/Alpha")
_pangu_run_claim(PASS "" Project "${graph}/Alpha")
if(CMAKE_HOST_WIN32)
    if(IS_DIRECTORY "${graph}/alpha")
        _pangu_run_claim(PASS "" Project "${graph}/alpha")
        set(claim
            "${CMAKE_COMMAND}"
            "-Dengine=${PANGU_ENGINE_SOURCE_DIR}"
            "-Droot=${graph}/alpha"
        )
        _pangu_run_claim(FAIL "overlaps its source" Project "${graph}/Alpha")
    else()
        file(MAKE_DIRECTORY "${graph}/alpha")
        _pangu_run_claim(FAIL "owner conflict" Project "${graph}/alpha")
        file(RENAME "${graph}/Alpha" "${graph}/MovedAlpha")
        _pangu_run_claim(FAIL "owner conflict" Project "${graph}/alpha")
        file(RENAME "${graph}/MovedAlpha" "${graph}/Alpha")
    endif()
    set(caseSource "${PANGU_TEST_ROOT}/CaseEngine")
    set(caseRoot "${caseSource}/build/windows/game/modular/release")
    file(MAKE_DIRECTORY "${caseRoot}")
    file(WRITE "${caseRoot}/CMakeCache.txt" "# Legacy cache\n")
    if(IS_DIRECTORY "${caseSource}/Build/Windows/Game/Modular/Release")
        _pangu_run_project_command(
            FAIL
            "Pangu configuration root migration"
            "${CMAKE_COMMAND}"
            "-Dengine=${PANGU_ENGINE_SOURCE_DIR}"
            "-Droot=${caseRoot}"
            "-Dsource=${caseSource}"
            -Dstandalone=ON
            -P
            "${claimFixture}"
        )
    endif()
endif()

# 用真实旧顶层 cache 和独立对象目录区分脚本与 CMake 原生重配的保护范围。
set(legacySource "${PANGU_TEST_ROOT}/Legacy")
file(MAKE_DIRECTORY "${legacySource}")
file(
    WRITE "${legacySource}/CMakeLists.txt"
    [=[
cmake_minimum_required(VERSION 4.0)
if(useConfigRoot)
    include("${engine}/cmake/PanguBuildLayout.cmake")
    pangu_claim_config_root(ROOT "${CMAKE_BINARY_DIR}" ROLE Project SOURCE "${CMAKE_CURRENT_SOURCE_DIR}")
elseif(legacyOwner)
    include("${engine}/cmake/PanguBuildLayout.cmake")
    _pangu_claim_config_root("${CMAKE_BINARY_DIR}" LegacyProject "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
project(LegacyLayout LANGUAGES NONE)
include("${CMAKE_CURRENT_SOURCE_DIR}/Target.cmake")
if(legacyOnly)
    set(PANGU_ENGINE_BUILD_ROOT "${CMAKE_BINARY_DIR}/External-0123456789abcdef" CACHE PATH "Legacy Engine root")
endif()
]=]
)
set(legacyName LayoutGame)
file(MAKE_DIRECTORY "${legacySource}/Source/${legacyName}")
file(WRITE "${legacySource}/Project.toml" "[project]\nname = \"${legacyName}\"\n[modules]\ngame = \"${legacyName}\"\n")
file(WRITE "${legacySource}/Target.cmake" "add_custom_target(${legacyName}ForGame)\n")
# 让真实脚本校验干净的 Engine Git 根，同时直接使用被测宿主工具源码。
set(scriptEngine "${PANGU_TEST_ROOT}/Engine")
file(
    COPY
        "${PANGU_ENGINE_SOURCE_DIR}/CMakeLists.txt"
        "${PANGU_ENGINE_SOURCE_DIR}/cmake"
    DESTINATION "${scriptEngine}"
)
_pangu_run_project_command(
    PASS
    ""
    git
    -C
    "${scriptEngine}"
    init
    --quiet
)
_pangu_run_project_command(
    PASS
    ""
    git
    -C
    "${scriptEngine}"
    add
    CMakeLists.txt
    cmake
)
_pangu_run_project_command(
    PASS
    ""
    git
    -C
    "${scriptEngine}"
    -c
    user.name=Fixture
    -c
    user.email=fixture@example.invalid
    -c
    commit.gpgSign=false
    -c
    "core.hooksPath=${scriptEngine}/NoHooks"
    commit
    --quiet
    -m
    fixture
)
_pangu_run_project_command(
    PASS
    ""
    git
    -C
    "${scriptEngine}"
    rev-parse
    HEAD
)
file(WRITE "${legacySource}/Engine.commit" "${commandStdout}")
set(scriptHome "${PANGU_TEST_ROOT}/Home")
if(CMAKE_HOST_WIN32)
    set(scriptPlatformRoot "${legacySource}/Build/Windows")
elseif(CMAKE_HOST_APPLE)
    set(scriptPlatformRoot "${scriptHome}/PanguProjectBuild/${legacyName}/macOS")
else()
    set(scriptPlatformRoot "${scriptHome}/PanguProjectBuild/${legacyName}/Linux")
endif()
set(scriptRoot "${scriptPlatformRoot}/Game/Monolithic/Release")
set(directRoot "${platformRoot}/Direct/Game/Monolithic/Release")
set(freshRoot "${platformRoot}/Fresh/Game/Monolithic/Release")
set(legacyConfigure
    "${CMAKE_COMMAND}"
    -G
    Ninja
    -S
    "${legacySource}"
    "-Dengine=${PANGU_ENGINE_SOURCE_DIR}"
)
set(objectPath "External-0123456789abcdef/Targets/game.obj")
foreach(root IN ITEMS "${scriptRoot}" "${directRoot}" "${freshRoot}")
    _pangu_run_project_command(
        PASS
        ""
        ${legacyConfigure}
        -B
        "${root}"
        -DlegacyOnly=ON
    )
    file(MAKE_DIRECTORY "${root}/External-0123456789abcdef/Targets")
    file(WRITE "${root}/${objectPath}" "old product object\n")
    file(WRITE "${root}/user.txt" "user-owned state\n")
endforeach()
# 单独留下旧产品目录，验证 --fresh 删除 cache 后仍能识别旧图。
file(REMOVE "${freshRoot}/build.ninja")
file(SHA256 "${scriptRoot}/CMakeCache.txt" scriptCacheBefore)
file(SHA256 "${scriptRoot}/${objectPath}" objectBefore)
file(SHA256 "${scriptRoot}/user.txt" userBefore)
set(scriptWrapper "${PANGU_TEST_ROOT}/BuildProject.cmake")
file(
    WRITE "${scriptWrapper}"
    [=[
cmake_minimum_required(VERSION 4.0)
# 复用夹具已构建的工具，避免在 Linux/macOS 的全局宿主缓存中配置夹具源码。
set_property(GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE "${fixtureTool}")
file(REAL_PATH "${PANGU_BUILD_TOOL_SOURCE_DIR}" toolSource)
set_property(GLOBAL PROPERTY PANGU_BUILD_TOOL_SOURCE "${toolSource}")
include("${scriptEngine}/cmake/BuildDesktopProject.cmake")
]=]
)
set(scriptEntry
    "${CMAKE_COMMAND}"
    -E
    env
    "HOME=${scriptHome}"
    "${CMAKE_COMMAND}"
    "-Dmanifest=${legacySource}/Project.toml"
    "-DPANGU_BUILD_TOOL_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}/BuildTools/PanguBuildTool"
    "-DfixtureTool=${tool}"
    "-DscriptEngine=${scriptEngine}"
    -Dkind=Game
    -DlinkMode=Monolithic
)
foreach(fresh IN ITEMS OFF ON)
    _pangu_run_project_command(
        FAIL
        "Pangu configuration root migration"
        ${scriptEntry}
        -Dconfig=Release
        "-Dfresh=${fresh}"
        -P
        "${scriptWrapper}"
    )
    file(SHA256 "${scriptRoot}/CMakeCache.txt" scriptCacheAfter)
    file(SHA256 "${scriptRoot}/${objectPath}" objectAfter)
    file(SHA256 "${scriptRoot}/user.txt" userAfter)
    if(NOT scriptCacheBefore STREQUAL scriptCacheAfter OR NOT objectBefore STREQUAL objectAfter
        OR NOT userBefore STREQUAL userAfter)
        message(FATAL_ERROR "Script preflight modified a legacy cache, object or user file (fresh=${fresh})")
    endif()
endforeach()
# 旧过渡脚本已认领的角色即使源码相同，也不得被正式消费入口接管。
set(transitionalRoot "${scriptPlatformRoot}/Game/Monolithic/Debug")
_pangu_run_project_command(PASS "" ${legacyConfigure} -B "${transitionalRoot}" -DlegacyOwner=ON)
file(WRITE "${transitionalRoot}/.pangu-embedded-owner" "${legacySource}\n")
file(MAKE_DIRECTORY "${transitionalRoot}/External-0123456789abcdef/Targets")
file(WRITE "${transitionalRoot}/${objectPath}" "old product object\n")
file(WRITE "${transitionalRoot}/user.txt" "user-owned state\n")
file(SHA256 "${transitionalRoot}/CMakeCache.txt" legacyCache)
file(SHA256 "${transitionalRoot}/.pangu-embedded-owner" legacyOwner)
foreach(fresh IN ITEMS OFF ON)
    _pangu_run_project_command(
        FAIL
        "Pangu configuration root migration"
        ${scriptEntry}
        -Dconfig=Debug
        "-Dfresh=${fresh}"
        -P
        "${scriptWrapper}"
    )
    file(SHA256 "${transitionalRoot}/CMakeCache.txt" actualCache)
    file(SHA256 "${transitionalRoot}/.pangu-embedded-owner" actualOwner)
    file(SHA256 "${transitionalRoot}/${objectPath}" objectAfter)
    file(SHA256 "${transitionalRoot}/user.txt" userAfter)
    if(NOT legacyCache STREQUAL actualCache OR NOT legacyOwner STREQUAL actualOwner
        OR NOT objectBefore STREQUAL objectAfter OR NOT userBefore STREQUAL userAfter)
        message(FATAL_ERROR "Project preflight changed the previous embedded configuration")
    endif()
endforeach()
_pangu_run_project_command(
    FAIL
    "Pangu configuration root migration"
    ${legacyConfigure}
    -B
    "${transitionalRoot}"
    -DuseConfigRoot=ON
)
foreach(root IN ITEMS "${directRoot}" "${freshRoot}")
    set(freshArgument)
    if(root STREQUAL freshRoot)
        set(freshArgument --fresh)
    endif()
    _pangu_run_project_command(
        FAIL
        "Pangu configuration root migration"
        ${legacyConfigure}
        -B
        "${root}"
        ${freshArgument}
        -DuseConfigRoot=ON
        -DnewSetting=ON
    )
    file(SHA256 "${root}/${objectPath}" objectAfter)
    file(SHA256 "${root}/user.txt" userAfter)
    if(NOT objectBefore STREQUAL objectAfter OR NOT userBefore STREQUAL userAfter)
        message(FATAL_ERROR "Direct CMake configure modified a legacy object or user file: ${root}")
    endif()
endforeach()
if(EXISTS "${freshRoot}/CMakeCache.txt")
    file(STRINGS "${freshRoot}/CMakeCache.txt" oldSetting REGEX "^legacyOnly:")
    if(oldSetting)
        message(FATAL_ERROR "Direct CMake --fresh should remove the legacy cache before configuration")
    endif()
endif()
set(parentRoot "${platformRoot}/Game/Modular/Release")
file(MAKE_DIRECTORY "${parentRoot}/Native")
file(WRITE "${parentRoot}/Native/CMakeCache.txt" "nested graph\n")
_pangu_run_project_command(
    PASS
    ""
    ${legacyConfigure}
    -B
    "${parentRoot}"
    -DuseConfigRoot=ON
)
if(NOT EXISTS "${parentRoot}/build.ninja" OR NOT EXISTS "${parentRoot}/Native/CMakeCache.txt")
    message(FATAL_ERROR "A prior Native child prevented configuring its parent")
endif()

set(layout
    "${tool}"
    layout
    --engine-source
    "${PANGU_ENGINE_SOURCE_DIR}"
    --project-source
    "${graph}"
    --engine-build
    "${PANGU_TEST_ROOT}/ModeCheck"
    --project-build
    "${PANGU_TEST_ROOT}/ModeCheck"
    --config
    Release
)
foreach(
    case
    IN
    ITEMS
        "Windows/Modular/Editor"
        "Linux/Modular/Editor"
        "Darwin/Modular/Editor"
        "Android/Modular/Game"
        "iOS/Modular/Game"
        "Android/Monolithic/Game"
        "iOS/Monolithic/Game"
        "Linux/Monolithic/Game"
)
    string(
        REPLACE "/"
        ";"
        fields
        "${case}"
    )
    list(GET fields 0 platform)
    list(GET fields 1 mode)
    list(GET fields 2 expected)
    _pangu_run_project_command(
        PASS
        ""
        ${layout}
        --platform
        "${platform}"
        --mode
        "${mode}"
    )
    string(JSON kind GET "${commandStdout}" kind)
    if(NOT kind STREQUAL expected)
        message(FATAL_ERROR "Wrong default kind for ${case}: ${kind}")
    endif()
endforeach()
_pangu_run_project_command(PASS "" ${layout} --mode Modular)
string(JSON kind GET "${commandStdout}" kind)
if(NOT kind STREQUAL "Editor")
    message(FATAL_ERROR "Omitting --platform must select Editor for Modular")
endif()
foreach(invalid IN ITEMS "Andriod" "android" "")
    # 直接保留空实参，避免测试辅助函数展开 CMake 列表时丢失。
    execute_process(COMMAND ${layout} --mode Modular --platform "${invalid}" RESULT_VARIABLE status ERROR_VARIABLE error)
    if(NOT status EQUAL 2 OR NOT error MATCHES "Windows, Linux, Darwin, Android, iOS")
        message(FATAL_ERROR "Expected an invalid --platform diagnostic for '${invalid}': ${status}, ${error}")
    endif()
endforeach()
foreach(mode IN ITEMS Modular Monolithic)
    _pangu_run_project_command(
        PASS
        ""
        ${layout}
        --platform
        Windows
        --mode
        "${mode}"
        --kind
        Game
    )
endforeach()
_pangu_run_project_command(
    FAIL
    "Unsupported Pangu target"
    ${layout}
    --platform
    Windows
    --mode
    Monolithic
    --kind
    Editor
)
foreach(platform IN ITEMS Android iOS)
    _pangu_run_project_command(
        FAIL
        "Unsupported Pangu target"
        ${layout}
        --platform
        "${platform}"
        --mode
        Modular
        --kind
        Editor
    )
endforeach()
foreach(name IN ITEMS Alpha Beta)
    set(binary "${PANGU_TEST_ROOT}/${name}Build")
    _pangu_build_project_fixture("${name}")
    file(GLOB_RECURSE objects "${binary}/Targets/*Main.cpp.obj" "${binary}/Targets/*Main.cpp.o")
    file(GLOB_RECURSE catalogs "${binary}/Generated/*StaticModuleCatalog.gen.cpp")
    if(NOT objects OR NOT catalogs OR NOT EXISTS "${binary}/build.ninja" OR EXISTS "${binary}/Targets/build.ninja")
        message(FATAL_ERROR "Wrong physical owner for ${name}: objects=${objects}, catalogs=${catalogs}")
    endif()
endforeach()
list(GET catalogs 0 catalog)
file(SHA256 "${catalog}" hashBefore)
file(TIMESTAMP "${catalog}" timeBefore "%s%f" UTC)
set(secondGraph "${PANGU_TEST_ROOT}/OtherGraph")
file(COPY "${graph}/Beta" DESTINATION "${secondGraph}")
_pangu_configure_layout_consumer(FAIL "Configuration root owner conflict" "${secondGraph}/Beta" "${binary}")
file(SHA256 "${catalog}" hashAfter)
file(TIMESTAMP "${catalog}" timeAfter "%s%f" UTC)
if(NOT hashBefore STREQUAL hashAfter OR NOT timeBefore STREQUAL timeAfter)
    message(FATAL_ERROR "Conflicting project modified an existing catalog")
endif()

if(CMAKE_HOST_WIN32)
    set(platform windows)
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    set(platform macos)
else()
    set(platform linux)
endif()
set(native "${PANGU_TEST_ROOT}/Engine/Game/Modular/Release/Native")
# 独立的 Native 图不得声明真实 Projects 的输出所有权。
set(nativeSource "${PANGU_TEST_ROOT}/NativeSource")
include("${CMAKE_CURRENT_LIST_DIR}/../Fixtures/NativeEngineFixture.cmake")
_pangu_prepare_native_engine_fixture("${PANGU_ENGINE_SOURCE_DIR}" "${nativeSource}" nativeToolArgs)
set(nativeConfigure
    "${CMAKE_COMMAND}"
    --preset
    "${platform}-game-modular"
    -S
    "${nativeSource}"
    ${nativeToolArgs}
    -DBUILD_TESTING=OFF
    -B
    "${native}"
)
if(CMAKE_HOST_WIN32)
    set(engineConfig "${nativeSource}/Build/Windows/Game/Modular/Release")
    file(MAKE_DIRECTORY "${engineConfig}/Lib")
    file(WRITE "${engineConfig}/Lib/legacy.obj" "old Engine object\n")
    file(SHA256 "${engineConfig}/Lib/legacy.obj" engineObjectBefore)
    _pangu_run_project_command(
        FAIL
        "Pangu configuration root migration"
        ${nativeConfigure}
        -B
        "${engineConfig}"
    )
    set(engineConfigAlias "${nativeSource}/build/windows/game/modular/release")
    if(IS_DIRECTORY "${engineConfigAlias}")
        _pangu_run_project_command(
            FAIL
            "Pangu configuration root migration"
            ${nativeConfigure}
            -B
            "${engineConfigAlias}"
        )
    endif()
    file(SHA256 "${engineConfig}/Lib/legacy.obj" engineObjectAfter)
    if(NOT engineObjectBefore STREQUAL engineObjectAfter OR EXISTS "${engineConfig}/build.ninja")
        message(FATAL_ERROR "Standalone Engine configure modified an unclaimed graph")
    endif()
endif()
_pangu_run_project_command(PASS "" ${nativeConfigure})
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    --build
    "${native}"
    --target
    PanguThirdPartyFmt
)
file(SHA256 "${native}/build.ninja" nativeNinja)
set(retired "${PANGU_TEST_ROOT}/Engine/Foreign/Game/Modular/Release")
_pangu_run_project_command(
    FAIL
    "Desktop Foreign build trees are retired"
    ${nativeConfigure}
    -B
    "${retired}"
)
_pangu_require_test_text("${commandOutput}" "build --project")
_pangu_run_project_command(
    FAIL
    "Desktop Foreign build trees are retired"
    ${nativeConfigure}
    -B
    "${PANGU_TEST_ROOT}/RetiredCache"
    "-DPANGU_CONFIGURED_ENGINE_GRAPH:INTERNAL=Foreign"
)
if(EXISTS "${retired}/build.ninja" OR EXISTS "${PANGU_TEST_ROOT}/RetiredCache/build.ninja")
    message(FATAL_ERROR "A retired desktop graph was regenerated")
endif()
_pangu_run_project_command(
    FAIL
    "PANGU_EXTERNAL_PROJECT is retired"
    ${nativeConfigure}
    "-DPANGU_EXTERNAL_PROJECT=${graph}/Alpha"
)
_pangu_require_test_text("${commandOutput}" "ProjectConsumer")
file(STRINGS "${native}/CMakeCache.txt" externalSelection REGEX "^PANGU_EXTERNAL_PROJECT:[^=]+=.+$")
file(STRINGS "${native}/CMakeCache.txt" nativeGraph REGEX "^PANGU_CONFIGURED_ENGINE_GRAPH:INTERNAL=Native$")
file(SHA256 "${native}/build.ninja" afterRejectedNinja)
if(externalSelection OR NOT nativeGraph OR NOT nativeNinja STREQUAL afterRejectedNinja)
    message(FATAL_ERROR "Rejected external selection persisted in the Native graph")
endif()
foreach(kind IN ITEMS Editor Game)
    _pangu_run_project_command(
        FAIL
        "Use cmake/ProjectConsumer"
        "${CMAKE_COMMAND}"
        -S
        "${PANGU_ENGINE_SOURCE_DIR}/cmake/Shared${kind}Project"
        -B
        "${PANGU_TEST_ROOT}/RetiredShared${kind}"
        ${configureOptions}
    )
endforeach()
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    --build
    "${native}"
    --target
    PanguThirdPartyFmt
)
