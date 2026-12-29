cmake_minimum_required(VERSION 4.0)
set(projectFixtures "${PANGU_ENGINE_SOURCE_DIR}/Tests/BuildSystem/Fixtures")
include("${projectFixtures}/ProjectTestHelpers.cmake")
include("${projectFixtures}/NativeEngineFixture.cmake")
_pangu_begin_test_run("${PANGU_TEST_ROOT}")
if(NOT PANGU_TARGET_PRESET MATCHES "^(android-arm64|ios-arm64)$")
    message(FATAL_ERROR "CrossCompileTests requires PANGU_TARGET_PRESET=android-arm64 or ios-arm64")
endif()
if(NOT PANGU_LINK_MODE MATCHES "^(Monolithic|Modular)$")
    message(FATAL_ERROR "CrossCompileTests requires PANGU_LINK_MODE=Monolithic or Modular")
endif()
if(PANGU_TARGET_PRESET STREQUAL "ios-arm64")
    set(platform iOS)
    set(platformRoot "$ENV{HOME}/PanguEngineBuild/iOS")
    set(toolchain "${PANGU_ENGINE_SOURCE_DIR}/cmake/Platform/iOS/Toolchain.cmake")
    set(options)
else()
    set(platform Android)
    set(platformRoot "${PANGU_ENGINE_SOURCE_DIR}/Build/Android")
    file(TO_CMAKE_PATH "$ENV{ANDROID_NDK_HOME}/build/cmake/android.toolchain.cmake" toolchain)
    set(options -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_shared)
endif()
set(expectedEngine "${platformRoot}/Game/${PANGU_LINK_MODE}/Release")
function(_pangu_check_ios_rpaths file expected)
    _pangu_run_project_command(PASS "" otool -l "${file}")
    string(REGEX MATCHALL "cmd LC_RPATH[^\n]*\n[^\n]*\n[ \t]*path [^\n]+" paths "${commandOutput}")
    if(NOT paths)
        message(FATAL_ERROR "Missing device load path in ${file}")
    endif()
    foreach(path IN LISTS paths)
        _pangu_require_test_text("${path}" "path ${expected} (offset ")
    endforeach()
endfunction()
if(PANGU_ENGINE_BUILD_ROOT)
    file(REAL_PATH "${PANGU_ENGINE_BUILD_ROOT}" selectedEngine)
    file(REAL_PATH "${expectedEngine}" expectedEngine)
    if(NOT selectedEngine STREQUAL expectedEngine)
        message(FATAL_ERROR "CrossCompileTests selected '${selectedEngine}', expected '${expectedEngine}'")
    endif()
endif()
foreach(name IN ITEMS OriginGame X1Game)
    set(projectBuild "${PANGU_TEST_ROOT}/${name}")
    set(host "${name}GameHost")
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -G Ninja -S "${PANGU_ENGINE_SOURCE_DIR}/cmake/ProjectConsumer"
        -B "${projectBuild}" "-DCMAKE_TOOLCHAIN_FILE=${toolchain}" ${options} -DCMAKE_BUILD_TYPE=Release
        -DPANGU_TARGET_KIND=Game "-DPANGU_LINK_MODE=${PANGU_LINK_MODE}"
        "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}" "-DPANGU_ENGINE_BUILD_ROOT=${expectedEngine}"
        "-DPANGU_PROJECT_MANIFEST=${PANGU_ENGINE_SOURCE_DIR}/Projects/${name}/Project.toml")
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${projectBuild}" --target "${name}ForGame")
    _pangu_run_project_command(PASS "" ninja -C "${projectBuild}" -t commands "${host}")
    string(REPLACE "\\" "/" commands "${commandStdout}")
    _pangu_require_test_text("${commands}" "${expectedEngine}/")
    _pangu_require_test_text("${commands}" "${name}")
    _pangu_reject_test_text("${commands}" "EngineHost.cpp")
    if(name STREQUAL OriginGame)
        _pangu_reject_test_text("${commands}" "X1Game")
    else()
        _pangu_reject_test_text("${commands}" "OriginGame")
    endif()
    if(PANGU_LINK_MODE STREQUAL Monolithic)
        _pangu_require_test_text("${commands}" "ModuleCatalog.gen.cpp")
    endif()
    file(WRITE "${PANGU_TEST_ROOT}/${name}-Link.txt" "${commands}")
    if(platform STREQUAL iOS)
        set(executable "${projectBuild}/Bin/${name}.app/${name}")
        _pangu_run_project_command(PASS "Mach-O 64-bit executable arm64" file "${executable}")
        _pangu_run_project_command(PASS "platform 2" otool -l "${executable}")
        if(PANGU_LINK_MODE STREQUAL Modular)
            _pangu_check_ios_rpaths("${executable}" "@executable_path/Frameworks")
            foreach(library IN ITEMS "PanguGame-${name}" PanguApplication PanguRenderer PanguEngineHost PanguModule PanguLog PanguFoundation)
                set(member "${projectBuild}/Bin/${name}.app/Frameworks/lib${library}.dylib")
                _pangu_check_ios_rpaths("${member}" "@loader_path")
            endforeach()
        endif()
    else()
        set(executable "${projectBuild}/Lib/lib${host}.so")
        _pangu_run_project_command(PASS "elf64-littleaarch64"
            "$ENV{ANDROID_NDK_HOME}/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-readobj.exe" --file-headers "${executable}")
    endif()
endforeach()
set(engine "${PANGU_TEST_ROOT}/FixtureEngine")
_pangu_prepare_native_engine_fixture("${PANGU_ENGINE_SOURCE_DIR}" "${engine}" fixtureToolArgs Shaders Tests)
file(COPY "${projectFixtures}/FixtureEnginePlugins/" DESTINATION "${engine}/Plugins")
file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Tests/BuildSystem/Fixtures/ProjectBehavior"
    DESTINATION "${engine}/Projects")
set(source "${engine}/Projects/ProjectBehavior")
if(platform STREQUAL iOS)
    set(inputId "00000000000000000000000000000001")
    file(MAKE_DIRECTORY "${source}/Assets/Input")
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Tests/Input/Fixtures/Gameplay.input.json" DESTINATION "${source}/Assets/Input")
    file(APPEND "${source}/Project.toml" "\n[assets]\ninputMappings = [{id='${inputId}', path='Input/Gameplay.input.json'}]\n")
endif()
file(
    APPEND "${source}/cmake/PanguProject/Project.cmake"
    [=[
if(NOT TARGET MobileHost)
    message(FATAL_ERROR "Mobile final link requires a real Runtime/business MobileHost")
endif()
if(NOT TARGET MyGameEcsHost)
    message(FATAL_ERROR "Mobile final link requires a real MyGameEcsHost")
endif()
get_target_property(ecsHostType MyGameEcsHost TYPE)
if(ANDROID AND NOT ecsHostType STREQUAL "SHARED_LIBRARY")
    message(FATAL_ERROR "Android MyGameEcsHost must be a native SHARED host")
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT ecsHostType STREQUAL "EXECUTABLE")
    message(FATAL_ERROR "iOS MyGameEcsHost must be a native executable")
endif()
get_target_property(mobileType MobileHost TYPE)
if(ANDROID AND NOT mobileType STREQUAL "SHARED_LIBRARY")
    message(FATAL_ERROR "Android MobileHost must be a native SHARED host")
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT mobileType STREQUAL "EXECUTABLE")
    message(FATAL_ERROR "iOS MobileHost must be a minimal executable")
endif()
if(ANDROID)
    # caller 与实现共用声明，编译器验证参数类型；C linkage 符号本身不携带签名。
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/MobileHostCaller.cpp"
        "#include \"MobileHost.h\"\nint main() { return PanguMobileHostCheck(\"/data/user/0/org.pangu.fixture/files/logs\"); }\n")
    add_executable(MobileHostCaller "${CMAKE_CURRENT_BINARY_DIR}/MobileHostCaller.cpp")
    target_include_directories(MobileHostCaller PRIVATE "${PANGU_PROJECT_OWNER_SOURCE}/Source")
    target_link_libraries(MobileHostCaller PRIVATE PanguBuildOptions MobileHost)
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/MobileHostCaller.txt" CONTENT "$<TARGET_FILE:MobileHostCaller>")
endif()
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/MobileRuntimePaths.txt"
    CONTENT "runtime=$<TARGET_FILE:Pangu::Module>\nengineHost=$<TARGET_FILE:Pangu::EngineHost>\nlog=$<TARGET_FILE:Pangu::Log>\nfoundation=$<TARGET_FILE:Pangu::Foundation>\ntask=$<TARGET_FILE:Pangu::Task>\nasset=$<TARGET_FILE:Pangu::Asset>\n")
]=]
)
set(ENV{PANGU_ENGINE_SOURCE_DIR} "${PANGU_ENGINE_SOURCE_DIR}")
set(binary "${PANGU_TEST_ROOT}/CrossBuild")
set(producer "${PANGU_TEST_ROOT}/CrossEngineBuild")
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    -G
    Ninja
    -S
    "${source}"
    -B
    "${binary}"
    "-DCMAKE_TOOLCHAIN_FILE=${toolchain}"
    ${options}
    ${fixtureToolArgs}
    -DCMAKE_BUILD_TYPE=Release
    -DPANGU_TARGET_KIND=Game
    -DBUILD_TESTING=OFF
    "-DPANGU_ENGINE_SOURCE_DIR:PATH=${engine}"
    "-DPANGU_ENGINE_BUILD_ROOT:PATH=${producer}"
    -DPANGU_FIXTURE_BUILD_HOSTS=ON
    -DPANGU_FIXTURE_BUILD_ECS_HOST=ON
    "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
    "-DPANGU_LINK_MODE=${PANGU_LINK_MODE}"
)
# 生产图准备宿主工具，供消费图生成单体 Catalog。
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${producer}"
    --parallel "${PANGU_TEST_BUILD_JOBS}" --target PanguMetaToolHost)
foreach(target IN ITEMS MobileHost MyGameEcsHost)
    _pangu_build_project_fixture("${target}")
endforeach()
if(platform STREQUAL iOS)
    _pangu_build_project_fixture(ProjectBehaviorForGame)
    set(bundle "${binary}/Bin/ProjectBehavior.app")
    if(EXISTS "${bundle}/Assets/Input/Gameplay.input.json" OR NOT EXISTS "${bundle}/CompiledAssets/Input/index.json"
            OR NOT EXISTS "${bundle}/CompiledAssets/Input/${inputId}.input.recipe")
        message(FATAL_ERROR "Incorrect packaged input mapping members in ${bundle}")
    endif()
endif()
if(PANGU_TARGET_PRESET STREQUAL "android-arm64")
    _pangu_build_project_fixture(MobileHostCaller)
    _pangu_build_project_fixture(MyGameEcsHostCaller)
    _pangu_run_project_command(
        PASS
        ""
        ninja
        -C
        "${binary}"
        -t
        commands
        MobileHostCaller
    )
    _pangu_require_test_text("${commandOutput}" "-fno-exceptions")
    _pangu_reject_test_text("${commandOutput}" "-fno-rtti")
    file(WRITE "${PANGU_TEST_ROOT}/CallerCommands.txt" "${commandOutput}")
endif()
_pangu_run_project_command(
    PASS
    ""
    ninja
    -C
    "${binary}"
    -t
    commands
    MobileHost
)
file(WRITE "${PANGU_TEST_ROOT}/TargetCommands.txt" "${commandOutput}")
set(hostCommands "${commandOutput}")
_pangu_require_test_text("${hostCommands}" "MobileHost.cpp")
_pangu_require_test_text("${hostCommands}" "Gameplay.cpp")
_pangu_require_test_text("${hostCommands}" "AssetSourceAdapter.cpp")
_pangu_run_project_command(PASS "" ninja -C "${producer}" -t commands PanguEngineHost PanguModule PanguLog PanguTask PanguAsset)
file(WRITE "${PANGU_TEST_ROOT}/EngineTargetCommands.txt" "${commandOutput}")
foreach(sourceName IN ITEMS ModuleManager.cpp EngineHost.cpp LogSystem.cpp TaskScheduler.cpp TaskflowExecutor.cpp
        AssetModule.cpp AssetSource.cpp IoDispatcher.cpp IoQueue.cpp BlockRead.cpp)
    _pangu_require_test_text("${commandOutput}" "${sourceName}")
    _pangu_reject_test_text("${hostCommands}" "${sourceName}")
endforeach()
foreach(sourceName IN ITEMS gtest SharedProbe.cpp EditorExtras.cpp)
    _pangu_reject_test_text("${hostCommands}
${commandOutput}" "${sourceName}")
endforeach()
file(STRINGS "${binary}/MobileHostConsumer.txt" consumer)
foreach(line IN LISTS consumer)
    if(line MATCHES "^file=(.*)$")
        set(mobileHost "${CMAKE_MATCH_1}")
    endif()
endforeach()
if(PANGU_TARGET_PRESET STREQUAL "android-arm64")
    _pangu_require_test_text("${hostCommands}" "aarch64")
    _pangu_require_test_text("${hostCommands}" "android")
    set(inspect "$ENV{ANDROID_NDK_HOME}/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-readobj.exe")
    set(symbolTool "$ENV{ANDROID_NDK_HOME}/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-nm.exe")
    _pangu_run_project_command(
        PASS
        ""
        "${inspect}"
        --file-headers
        --needed-libs
        "${mobileHost}"
    )
    _pangu_require_test_text("${commandOutput}" "elf64-littleaarch64")
    _pangu_require_test_text("${commandOutput}" "SharedObject")
else()
    _pangu_require_test_text("${hostCommands}" "-arch arm64")
    _pangu_require_test_text("${hostCommands}" "iPhoneOS")
    set(symbolTool "$ENV{LLVM_ROOT}/bin/llvm-nm")
    _pangu_run_project_command(
        PASS
        ""
        file
        "${mobileHost}"
    )
    _pangu_require_test_text("${commandOutput}" "Mach-O 64-bit executable arm64")
    file(APPEND "${PANGU_TEST_ROOT}/Architecture.txt" "${commandOutput}\n")
    _pangu_run_project_command(
        PASS
        ""
        otool
        -l
        "${mobileHost}"
    )
    _pangu_require_test_text("${commandOutput}" "platform 2")
    _pangu_run_project_command(
        PASS
        ""
        otool
        -L
        "${mobileHost}"
    )
endif()
file(WRITE "${PANGU_TEST_ROOT}/MobileHostHeaders.txt" "${commandOutput}")
_pangu_reject_test_text("${commandOutput}" "libLLVM")
_pangu_reject_test_text("${commandOutput}" "libclang")
_pangu_reject_test_text("${commandOutput}" "libstdc++")
_pangu_reject_test_text("${commandOutput}" "/opt/local")
_pangu_reject_test_text("${commandOutput}" "MyGameGameplay")
_pangu_reject_test_text("${commandOutput}" "FixtureEnginePhysics")
if(PANGU_LINK_MODE STREQUAL "Modular")
    _pangu_require_test_text("${commandOutput}" "PanguEngineHost")
    _pangu_require_test_text("${commandOutput}" "PanguModule")
    _pangu_require_test_text("${commandOutput}" "PanguFoundation")
    _pangu_require_test_text("${commandOutput}" "PanguLog")
    _pangu_require_test_text("${commandOutput}" "PanguTask")
    _pangu_require_test_text("${commandOutput}" "PanguAsset")
else()
    _pangu_reject_test_text("${commandOutput}" "PanguAsset")
    _pangu_reject_test_text("${commandOutput}" "PanguTask")
    _pangu_reject_test_text("${commandOutput}" "PanguEngineHost")
    _pangu_reject_test_text("${commandOutput}" "PanguModule")
endif()
if(PANGU_TARGET_PRESET STREQUAL "android-arm64")
    file(READ "${binary}/MobileHostCaller.txt" caller)
    _pangu_run_project_command(
        PASS
        ""
        "${inspect}"
        --file-headers
        --needed-libs
        "${caller}"
    )
    _pangu_require_test_text("${commandOutput}" "elf64-littleaarch64")
    _pangu_require_test_text("${commandOutput}" "libMobileHost.so")
    file(WRITE "${PANGU_TEST_ROOT}/CallerHeaders.txt" "${commandOutput}")
    _pangu_run_project_command(
        PASS
        ""
        "${symbolTool}"
        --demangle
        "${caller}"
    )
    _pangu_require_test_text("${commandOutput}" "PanguMobileHostCheck")
    file(WRITE "${PANGU_TEST_ROOT}/CallerSymbols.txt" "${commandOutput}")
endif()
_pangu_run_project_command(
    PASS
    ""
    "${symbolTool}"
    --demangle
    "${mobileHost}"
)
file(WRITE "${PANGU_TEST_ROOT}/MobileHostSymbols.txt" "${commandOutput}")
function(_pangu_require_mobile_task_symbols symbols)
    foreach(symbol IN ITEMS QueryTaskModule TaskScheduler::Create TaskScheduler::TryClose)
        _pangu_require_test_text("${symbols}" "pg::task::${symbol}")
    endforeach()
endfunction()
function(_pangu_require_mobile_asset_symbols symbols)
    foreach(symbol IN ITEMS QueryAssetModule IoDispatcher::Create IoDispatcher::Request IoDispatcher::Wait
            BlockLease::View IoDispatcher::TryClose)
        _pangu_require_test_text("${symbols}" "pg::asset::${symbol}")
    endforeach()
endfunction()
_pangu_require_mobile_asset_symbols("${commandOutput}")
_pangu_require_mobile_task_symbols("${commandOutput}")
_pangu_require_test_text("${commandOutput}" "pg::MakeError")
_pangu_require_test_text("${commandOutput}" "pg::engine::EngineHost::Start")
_pangu_require_test_text("${commandOutput}" "pg::log::LogSystem::Initialize")
_pangu_require_test_text("${commandOutput}" "pg::log::LogSystem::GetWriter")
_pangu_require_test_text("${commandOutput}" "pg::log::LogSystem::Stop")
_pangu_require_test_text("${commandOutput}" "pg::FailureReport::PrimarySite")
_pangu_require_test_text("${commandOutput}" "pg::Fatal")
_pangu_reject_test_text("${commandOutput}" "PanguModuleQueryV1")
if(PANGU_LINK_MODE STREQUAL "Monolithic")
    _pangu_require_test_text("${commandOutput}" "pg::fixture::QueryGameplay")
    _pangu_require_test_text("${commandOutput}" "pg::fixture::QueryPhysics")
    _pangu_run_project_command(
        PASS
        ""
        "${symbolTool}"
        --defined-only
        --demangle
        "${mobileHost}"
    )
    _pangu_require_test_text("${commandOutput}" "pg::MakeError")
    _pangu_require_test_text("${commandOutput}" "pg::module::ModuleManager::Create")
    _pangu_require_mobile_task_symbols("${commandOutput}")
    _pangu_require_mobile_asset_symbols("${commandOutput}")
    _pangu_require_test_text("${commandOutput}" "pg::engine::EngineHost::Start")
else()
    file(STRINGS "${binary}/MobileHostDeployManifest.txt" paths)
    list(GET paths 1 gameplay)
    list(GET paths 3 physics)
    file(STRINGS "${binary}/MobileRuntimePaths.txt" runtimePaths)
    foreach(line IN LISTS runtimePaths)
        if(line MATCHES "^(runtime|engineHost|log|foundation|task|asset)=(.*)$")
            set("${CMAKE_MATCH_1}" "${CMAKE_MATCH_2}")
        endif()
    endforeach()
    _pangu_run_project_command(PASS "" "${symbolTool}" --defined-only --demangle "${task}")
    _pangu_require_mobile_task_symbols("${commandOutput}")
    file(WRITE "${PANGU_TEST_ROOT}/TaskSymbols.txt" "${commandOutput}")
    _pangu_run_project_command(PASS "" "${symbolTool}" --defined-only --demangle "${asset}")
    _pangu_require_mobile_asset_symbols("${commandOutput}")
    file(WRITE "${PANGU_TEST_ROOT}/AssetSymbols.txt" "${commandOutput}")
    _pangu_run_project_command(
        PASS
        ""
        "${symbolTool}"
        --demangle
        "${engineHost}"
    )
    _pangu_require_test_text("${commandOutput}" "pg::module::ModuleManager::Create")
    file(WRITE "${PANGU_TEST_ROOT}/EngineHostSymbols.txt" "${commandOutput}")
    _pangu_run_project_command(
        PASS
        ""
        "${symbolTool}"
        --defined-only
        --demangle
        "${engineHost}"
    )
    _pangu_require_test_text("${commandOutput}" "pg::engine::EngineHost::Start")
    foreach(
        library
        IN
        ITEMS
            "${gameplay}"
            "${physics}"
            "${engineHost}"
            "${task}"
            "${asset}"
            "${runtime}"
            "${log}"
            "${foundation}"
    )
        if(PANGU_TARGET_PRESET STREQUAL "android-arm64")
            _pangu_run_project_command(
                PASS
                ""
                "${symbolTool}"
                --dynamic
                --defined-only
                --extern-only
                "${library}"
            )
        else()
            _pangu_run_project_command(
                PASS
                ""
                "${symbolTool}"
                --defined-only
                --extern-only
                "${library}"
            )
        endif()
        _pangu_reject_test_text("${commandOutput}" "libLLVM")
        _pangu_reject_test_text("${commandOutput}" "libclang")
        _pangu_reject_test_text("${commandOutput}" "libstdc++")
        _pangu_require_test_text("${commandOutput}" "PanguModuleQueryV1")
        file(APPEND "${PANGU_TEST_ROOT}/ModuleQueryExports.txt" "${library}\n${commandOutput}\n")
        if(PANGU_TARGET_PRESET STREQUAL "android-arm64")
            _pangu_run_project_command(
                PASS
                ""
                "${inspect}"
                --file-headers
                --needed-libs
                "${library}"
            )
            _pangu_require_test_text("${commandOutput}" "elf64-littleaarch64")
        else()
            _pangu_run_project_command(
                PASS
                ""
                file
                "${library}"
            )
            _pangu_require_test_text("${commandOutput}" "Mach-O 64-bit dynamically linked shared library arm64")
            file(APPEND "${PANGU_TEST_ROOT}/Architecture.txt" "${commandOutput}\n")
            _pangu_run_project_command(
                PASS
                ""
                otool
                -l
                "${library}"
            )
            _pangu_require_test_text("${commandOutput}" "platform 2")
            _pangu_run_project_command(
                PASS
                ""
                otool
                -L
                "${library}"
            )
            _pangu_reject_test_text("${commandOutput}" "/opt/local")
        endif()
        if(library STREQUAL gameplay OR library STREQUAL physics)
            _pangu_require_test_text("${commandOutput}" "PanguModule")
            if(library STREQUAL gameplay)
                _pangu_require_test_text("${commandOutput}" "PanguEngineHost")
            endif()
        elseif(library STREQUAL asset)
            _pangu_require_test_text("${commandOutput}" "PanguTask")
            _pangu_require_test_text("${commandOutput}" "PanguFoundation")
        elseif(library STREQUAL engineHost)
            _pangu_require_test_text("${commandOutput}" "PanguModule")
            _pangu_require_test_text("${commandOutput}" "PanguFoundation")
        elseif(library STREQUAL runtime)
            _pangu_require_test_text("${commandOutput}" "PanguFoundation")
            _pangu_require_test_text("${commandOutput}" "PanguLog")
        elseif(library STREQUAL log)
            _pangu_require_test_text("${commandOutput}" "PanguFoundation")
        endif()
        _pangu_reject_test_text("${commandOutput}" "libLLVM")
        _pangu_reject_test_text("${commandOutput}" "libclang")
        _pangu_reject_test_text("${commandOutput}" "libstdc++")
        file(APPEND "${PANGU_TEST_ROOT}/ModuleHeaders.txt" "${library}\n${commandOutput}\n")
    endforeach()
endif()
_pangu_run_project_command(
    PASS
    ""
    ninja
    -C
    "${binary}"
    -t
    commands
    MyGameEcsHost
)
file(WRITE "${PANGU_TEST_ROOT}/EcsMobileTargetCommands.txt" "${commandStdout}")
foreach(sourceName IN ITEMS EcsHost.cpp EcsGameplay.cpp EcsConsumer.cpp)
    _pangu_require_test_text("${commandStdout}" "${sourceName}")
endforeach()
set(ecsHostCommands "${commandStdout}")
_pangu_run_project_command(PASS "" ninja -C "${producer}" -t commands PanguECS)
file(WRITE "${PANGU_TEST_ROOT}/EcsEngineTargetCommands.txt" "${commandStdout}")
foreach(sourceName IN ITEMS EcsModule.cpp World.cpp world.c)
    _pangu_require_test_text("${commandStdout}" "${sourceName}")
    _pangu_reject_test_text("${ecsHostCommands}" "${sourceName}")
endforeach()
_pangu_run_project_command(
    PASS
    ""
    ninja
    -C
    "${binary}"
    -t
    targets
    all
)
# 宿主 Meta 工具的输入也可能出现在 phony 规则中，只检查目标侧 C/C++ 产物规则。
string(
    REGEX MATCHALL "[^\r\n]+: (C|CXX)_[^\r\n]+"
    targetRules
    "${commandStdout}"
)
if(NOT targetRules)
    message(FATAL_ERROR "Cannot inspect target C/C++ build rules")
endif()
string(TOLOWER "${targetRules}" targetGraph)
foreach(
    invalid
    IN
    ITEMS
        googletest
        gtest
        gmock
        llvmcore
        clangfrontend
        pangumetafrontend
)
    _pangu_reject_test_text("${targetGraph}" "${invalid}")
endforeach()
include("${CMAKE_CURRENT_LIST_DIR}/MobileLinkInputs.cmake")
_pangu_check_mobile_link_inputs("${binary}" "${PANGU_TEST_ROOT}/MobileFinalLinkCommands.json")
if(PANGU_LINK_MODE STREQUAL "Modular")
    _pangu_check_mobile_link_inputs("${producer}" "${PANGU_TEST_ROOT}/EngineFinalLinkCommands.json")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/EcsMobileLinkChecks.cmake")
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_CTEST_COMMAND}"
    --test-dir
    "${binary}"
    --show-only=json-v1
)
string(JSON testCount LENGTH "${commandStdout}" tests)
if(NOT testCount EQUAL 0)
    message(FATAL_ERROR "Cross build must not discover or execute target GTest")
endif()
if(CMAKE_HOST_WIN32)
    set(hostTool "${binary}/BuildTools/PanguBuildTool/PanguBuildTool.exe")
else()
    set(hostTool "${binary}/BuildTools/PanguBuildTool/PanguBuildTool")
endif()
_pangu_run_project_command(
    PASS
    ""
    "${hostTool}"
    discover
    --engine-root
    "${PANGU_TEST_ROOT}/FixtureEngine"
)
string(JSON count LENGTH "${commandOutput}" plugins)
if(NOT count EQUAL 1)
    message(FATAL_ERROR "Cross build must execute the host tool and discover Physics")
endif()
message(
    STATUS
    "${PANGU_TARGET_PRESET}/${PANGU_LINK_MODE}: real Runtime/business final host link and architecture/Query checks passed; no device execution"
)
