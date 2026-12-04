include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/../NativeEngineFixture.cmake")

function(_pangu_prepare_engine_producer)
    set(engine "${PANGU_TEST_ROOT}/E")
    set(build "${PANGU_TEST_ROOT}/N")
    # 工具的依赖清单含 Engine 根；隔离夹具 checkout，避免刷新真实 Engine 图的清单。
    set(PANGU_META_HOST_BUILD_ROOT "${PANGU_TEST_ROOT}/Tests")
    _pangu_prepare_native_engine_fixture("${PANGU_ENGINE_SOURCE_DIR}" "${engine}" toolArgs Shaders)
    set(producer "${engine}" PARENT_SCOPE)
    set(producerBuild "${build}" PARENT_SCOPE)
    set(configureProducer "${CMAKE_COMMAND}" -E env PANGU_ENGINE_PROJECT_REQUEST=1
        "${CMAKE_COMMAND}" -G Ninja -S "${engine}" -B "${build}" ${projectCompilerArgs}
        ${toolArgs} -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DPANGU_LINK_MODE=Modular
        -DPANGU_TARGET_KIND=Editor PARENT_SCOPE)
endfunction()

function(_pangu_commit_fixture_engine sharedSource outRevision)
    execute_process(COMMAND git init -q "${sharedSource}" COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND git -C "${sharedSource}" add -- CMakeLists.txt CMakePresets.json COMMAND_ERROR_IS_FATAL ANY)
    execute_process(
        COMMAND git -C "${sharedSource}" -c user.name=Pangu -c user.email=test@localhost -c commit.gpgsign=false
            commit -qm "test: 固定共享宿主夹具版本"
        COMMAND_ERROR_IS_FATAL ANY
    )
    execute_process(
        COMMAND git -C "${sharedSource}" rev-parse HEAD
        OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY
    )
    set(${outRevision} "${revision}" PARENT_SCOPE)
endfunction()

function(_pangu_prepare_shared_host_fixture kind)
    set(sharedSource "${PANGU_TEST_ROOT}/E")
    set(sharedBinary "${PANGU_TEST_ROOT}/N")
    if(CMAKE_HOST_WIN32)
        set(platform Windows)
    elseif(CMAKE_HOST_APPLE)
        set(platform macOS)
    else()
        set(platform Linux)
    endif()
    string(TOLOWER "${platform}" preset)
    if(kind STREQUAL "Game")
        string(APPEND preset "-game-modular")
    endif()
    _pangu_prepare_native_engine_fixture("${PANGU_ENGINE_SOURCE_DIR}" "${sharedSource}" nativeToolArgs Shaders Tests)
    _pangu_commit_fixture_engine("${sharedSource}" revision)
    _pangu_run_project_command(
        PASS ""
        "${CMAKE_COMMAND}" --preset "${preset}" -S "${sharedSource}" -B "${sharedBinary}"
        -DBUILD_TESTING=OFF ${nativeToolArgs} -DPANGU_ENGINE_PRODUCER=ON
    )
    set(binary "${sharedBinary}")
    _pangu_build_project_fixture(PanguEngineTargets)
    set(consumerCompilerArgs "${projectCompilerArgs}")
    if(NOT CMAKE_HOST_WIN32)
        set(consumerCompilerArgs "-DCMAKE_TOOLCHAIN_FILE=${sharedSource}/cmake/Platform/${platform}/Toolchain.cmake")
    endif()
    set(sharedCompilerArgs "${consumerCompilerArgs}" PARENT_SCOPE)
    set(sharedSource "${sharedSource}" PARENT_SCOPE)
    set(sharedBinary "${sharedBinary}" PARENT_SCOPE)
    set(sharedRevision "${revision}" PARENT_SCOPE)
    set(sharedKind "${kind}" PARENT_SCOPE)
    set(sharedPlatform "${platform}" PARENT_SCOPE)
endfunction()

function(_pangu_configure_shared_host_project project name)
    if(CMAKE_HOST_WIN32)
        set(platformRoot "${project}/Build/Windows")
    else()
        set(platformRoot "$ENV{HOME}/PanguProjectBuild/${name}/${sharedPlatform}")
    endif()
    set(projectBinary "${platformRoot}/${sharedKind}/Modular/Release")
    file(WRITE "${project}/Engine.commit" "${sharedRevision}\n")
    _pangu_run_project_command(
        PASS ""
        "${CMAKE_COMMAND}" -S "${sharedSource}/cmake/ProjectConsumer" -B "${projectBinary}"
        -G Ninja ${sharedCompilerArgs} -DCMAKE_BUILD_TYPE=Release -DPANGU_LINK_MODE=Modular
        "-DPANGU_TARGET_KIND=${sharedKind}" "-DPANGU_PROJECT_MANIFEST=${project}/Project.toml"
        "-DPANGU_ENGINE_SOURCE_DIR=${sharedSource}" "-DPANGU_ENGINE_BUILD_ROOT=${sharedBinary}"
        -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF
    )
    set(projectBinary "${projectBinary}" PARENT_SCOPE)
endfunction()
