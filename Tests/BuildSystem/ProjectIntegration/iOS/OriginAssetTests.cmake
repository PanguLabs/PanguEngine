cmake_minimum_required(VERSION 4.0)
if(NOT CMAKE_HOST_APPLE)
    message(FATAL_ERROR "iOS OriginGame requires a macOS host")
endif()
file(REAL_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../.." PANGU_ENGINE_SOURCE_DIR)
set(engine "${PANGU_ENGINE_SOURCE_DIR}")
set(buildRoot "$ENV{HOME}/PanguEngineBuild/iOS")
set(root "${buildRoot}/Tests/ProjectIntegration/OriginAssets")
set(PANGU_TEST_ROOT "${root}/Run")
if("$ENV{LLVM_ROOT}" STREQUAL "")
    set(ENV{LLVM_ROOT} /opt/local/libexec/llvm-23)
endif()
if(NOT DEFINED PANGU_TEST_BUILD_JOBS)
    set(PANGU_TEST_BUILD_JOBS 4)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../../Fixtures/ProjectTestHelpers.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../OriginAssetFixture.cmake")
find_program(python NAMES python3 REQUIRED)
_pangu_begin_test_run("${PANGU_TEST_ROOT}")
set(originPlatform iOS)
set(originToolGraph "${root}/Tools")
set(project "${PANGU_TEST_ROOT}/Copy")
set(policy "${project}/AssetStage.json")
_pangu_prepare_origin_copy("${project}" "${PANGU_TEST_ROOT}" "${policy}")
_pangu_origin_control_bundle("${project}" "${PANGU_TEST_ROOT}/Control")

foreach(mode IN ITEMS Monolithic Modular)
    set(producer "${buildRoot}/Game/${mode}/Release")
    execute_process(COMMAND "${CMAKE_COMMAND}" --preset ios-arm64 -B "${producer}"
        "-DPANGU_LINK_MODE=${mode}" -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
        WORKING_DIRECTORY "${engine}" COMMAND_ERROR_IS_FATAL ANY)
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${producer}"
        --parallel "${PANGU_TEST_BUILD_JOBS}" --target PanguGame)
    set(binary "${root}/${mode}")
    _pangu_run_project_command(PASS ""
        "${CMAKE_COMMAND}" -S "${engine}/cmake/ProjectConsumer" -B "${binary}" -G Ninja
        "-DCMAKE_TOOLCHAIN_FILE=${engine}/cmake/Platform/iOS/Toolchain.cmake"
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
        "-DPANGU_ENGINE_SOURCE_DIR=${engine}" "-DPANGU_ENGINE_BUILD_ROOT=${producer}"
        -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF "-DPANGU_PROJECT_MANIFEST=${project}/Project.toml"
        -DPANGU_TARGET_KIND=Game "-DPANGU_LINK_MODE=${mode}" -UPANGU_ASSET_STAGE_REQUEST)
    set(shaderStatus required)
    if(commandOutput MATCHES "native build continues without bytecode")
        set(shaderStatus unavailable)
    endif()
    _pangu_build_project_fixture(OriginGameForGame)
    load_cache("${binary}" READ_WITH_PREFIX native_ PANGU_REAL_NINJA)
    set(links "${PANGU_TEST_ROOT}/${mode}-commands.json")
    execute_process(COMMAND "${native_PANGU_REAL_NINJA}" -C "${binary}" -t compdb -x
        OUTPUT_FILE "${links}" COMMAND_ERROR_IS_FATAL ANY)
    set(latest "${binary}/Generated/AssetStage/LatestReceipt.json")
    file(READ "${latest}" handoff)
    foreach(field IN ITEMS appRoot receipt batch request tool)
        string(JSON ${field} GET "${handoff}" "${field}")
    endforeach()
    if(batch STREQUAL previous)
        message(FATAL_ERROR "Reused iOS Stage batch")
    endif()
    set(previous "${batch}")
    _pangu_run_project_command(PASS "iOS asset stage verified" "${CMAKE_COMMAND}"
        "-DappRoot=${appRoot}" "-DstageReceipt=${receipt}" "-DexpectedBatch=${batch}"
        "-DstageRequest=${request}" "-Dtool=${tool}" -P "${engine}/Tests/Window/CheckIOSBundle.cmake")
    set(inventory "${PANGU_TEST_ROOT}/${mode}-inventory.json")
    _pangu_run_project_command(PASS "verified" "${python}" -B "${CMAKE_CURRENT_LIST_DIR}/../VerifyMobileOrigin.py"
        "${latest}" "${originProjectId}" iOS "${mode}" "${PANGU_TEST_ROOT}/Control/receipt.json"
        "${shaderStatus}" "${links}" "${inventory}")
    message(STATUS "${mode} ${commandStdout}")
    _pangu_run_project_command(PASS "verified" "${python}" -B "${CMAKE_CURRENT_LIST_DIR}/../VerifyAssetBoundary.py"
        --receipt "${receipt}" --inventory "${inventory}")
    message(STATUS "${mode} ${commandStdout}")
endforeach()
