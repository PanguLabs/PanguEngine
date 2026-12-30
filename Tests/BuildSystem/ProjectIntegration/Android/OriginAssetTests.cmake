cmake_minimum_required(VERSION 4.0)
if(NOT CMAKE_HOST_WIN32)
    message(FATAL_ERROR "Android OriginGame requires a Windows host")
endif()
file(REAL_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../.." PANGU_ENGINE_SOURCE_DIR)
set(PANGU_TEST_ROOT "${PANGU_ENGINE_SOURCE_DIR}/Build/Android/Tests/OriginAssets")
include("${CMAKE_CURRENT_LIST_DIR}/../../Fixtures/ProjectTestHelpers.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../Fixtures/NativeEngineFixture.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../OriginAssetFixture.cmake")
find_program(python NAMES python python3 REQUIRED)
# 同名 mDNS 连接可能带有空格和括号编号，保持整个设备标识为一个参数。
if(verifyDevice AND NOT "${ANDROID_SERIAL}" MATCHES "^[][a-zA-Z0-9_.:%-]+( [(][0-9]+[)][.]_adb-tls-connect[.]_tcp[.]?)?$")
    message(FATAL_ERROR "verifyDevice requires an explicit ANDROID_SERIAL")
endif()

_pangu_begin_test_run("${PANGU_TEST_ROOT}")
set(originPlatform Android)
set(engine "${PANGU_TEST_ROOT}/Engine")
set(project "${PANGU_TEST_ROOT}/Copy")
set(policy "${project}/AssetStage.json")
set(originToolGraph "${PANGU_ENGINE_SOURCE_DIR}/Build/Android/Tests/OriginAssetsTools")
_pangu_prepare_origin_copy("${project}" "${PANGU_TEST_ROOT}" "${policy}")
_pangu_prepare_native_engine_fixture("${PANGU_ENGINE_SOURCE_DIR}" "${engine}" toolArgs Shaders)
file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Templates/Android" DESTINATION "${engine}/Templates"
    PATTERN ".gradle" EXCLUDE PATTERN "build" EXCLUDE PATTERN "local.properties" EXCLUDE)
set(template "${engine}/Templates/Android")
# 隔离安装身份和观察入口，只允许测试副本接收重开与退出信号。
file(READ "${template}/app/build.gradle.kts" gradle)
string(REPLACE "applicationId = projectApplicationId ?: namespace"
    "applicationId = \"org.panguengine.originassets\"" gradle "${gradle}")
file(WRITE "${template}/app/build.gradle.kts" "${gradle}")
file(WRITE "${project}/cmake/PanguProject/Project.cmake"
    "target_compile_definitions(PanguPackagedGame PRIVATE PG_ORIGIN_ANDROID_OBSERVATION)\n")
set(game "${project}/Source/OriginGame/OriginGameModule.cpp")
file(READ "${game}" source)
string(REPLACE "return std::filesystem::exists(name, error);" [=[
    std::array<char, PROP_VALUE_MAX> phase{};
    __system_property_get("debug.pangu.origin_assets", phase.data());
    return std::string_view{name} == "observe-scenes" || std::string_view{phase.data()} == name;]=]
    observed "${source}")
if(observed STREQUAL source)
    message(FATAL_ERROR "Missing OriginGame scene observation signal")
endif()
file(WRITE "${game}" "${observed}")
file(MAKE_DIRECTORY "${engine}/Projects")
_pangu_pin_integration_projects("${engine}" "${project}" Templates/Android)
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -E chdir "${engine}" "${CMAKE_COMMAND}" --preset android-arm64)
if(NOT commandStdout MATCHES "Build files have been written to: ([^\r\n]+)")
    message(FATAL_ERROR "Cannot locate the configured Android producer")
endif()
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${CMAKE_MATCH_1}" --target PanguMetaToolHost)
set(aar)
if(DEFINED ENV{PANGU_SWAPPY_AAR})
    list(APPEND aar "-PpanguSwappyAar=$ENV{PANGU_SWAPPY_AAR}")
endif()
foreach(mode IN ITEMS Monolithic Modular)
    set(native "${PANGU_TEST_ROOT}/Native/${mode}")
    _pangu_run_project_command(PASS "Android asset stage verified" "${template}/gradlew.bat" -p "${template}"
        -I "${CMAKE_CURRENT_LIST_DIR}/NativeStaging.init.gradle" "-DpanguIntegrationNativeRoot=${native}"
        "-PpanguProject=${project}" "-PpanguLinkMode=${mode}" "-PpanguAssetStageRequest=${policy}"
        ${aar} :app:assembleAgdkDebug)
    set(latest "${project}/Build/Android/Gradle/${mode}/Verified/agdkDebug/LatestReceipt.json")
    file(READ "${latest}" handoff)
    foreach(field IN ITEMS apk receipt batch request tool apkSha256 applicationId)
        string(JSON ${field} GET "${handoff}" "${field}")
    endforeach()
    if(NOT applicationId STREQUAL "org.panguengine.originassets" OR batch STREQUAL previous)
        message(FATAL_ERROR "Unexpected Android package identity or reused batch")
    endif()
    set(previous "${batch}")
    _pangu_run_project_command(PASS "" "${tool}" verify-stage --receipt "${receipt}" --batch "${batch}" --request "${request}")
    # 从当前批次回执反查 Gradle 选用的图。Ninja -x 展开链接后已删除的响应文件。
    file(READ "${receipt}" stage)
    string(JSON manifest GET "${stage}" manifestPath)
    cmake_path(GET manifest PARENT_PATH batchDir)
    cmake_path(GET batchDir PARENT_PATH batches)
    cmake_path(GET batches PARENT_PATH stageDir)
    cmake_path(GET stageDir PARENT_PATH graph)
    cmake_path(IS_PREFIX native "${graph}" NORMALIZE currentMode)
    if(NOT currentMode OR NOT manifest STREQUAL "${graph}/Stage/Batches/${batch}/deployment.json")
        message(FATAL_ERROR "Unexpected Android Stage build graph: ${manifest}")
    endif()
    load_cache("${graph}" READ_WITH_PREFIX native_ PANGU_REAL_NINJA)
    set(links "${PANGU_TEST_ROOT}/${mode}-commands.json")
    execute_process(COMMAND "${native_PANGU_REAL_NINJA}" -C "${graph}" -t compdb -x
        OUTPUT_FILE "${links}" COMMAND_ERROR_IS_FATAL ANY)
    _pangu_run_project_command(PASS "verified" "${python}" -B "${CMAKE_CURRENT_LIST_DIR}/../VerifyMobileOrigin.py"
        "${latest}" "${originProjectId}" Android "${mode}" "${project}/Build/StageReceipt.json"
        "$ENV{LLVM_ROOT}/bin/llvm-readobj.exe" "${links}")
    message(STATUS "${mode} ${commandStdout}")
    if(verifyDevice)
        string(RANDOM LENGTH 24 ALPHABET 0123456789abcdef marker)
        _pangu_run_project_command(PASS "verified" powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
            -File "${PANGU_ENGINE_SOURCE_DIR}/Tests/Renderer/PresentationCheck/Observe.ps1"
            -Serial "${ANDROID_SERIAL}" -ProjectPackage "${applicationId}" -StageRun "${marker}"
            -Apk "${apk}" -ApkHash "${apkSha256}" -LogPath "${PANGU_TEST_ROOT}/${mode}.log")
    endif()
endforeach()
