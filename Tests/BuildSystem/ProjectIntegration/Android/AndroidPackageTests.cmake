cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_HOST_WIN32)
    message(FATAL_ERROR "Project integration Android packaging requires a Windows host")
endif()

file(REAL_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../.." PANGU_ENGINE_SOURCE_DIR)
set(PANGU_TEST_ROOT "${PANGU_ENGINE_SOURCE_DIR}/Build/Android/Tests/ProjectIntegration/AndroidPackage")
set(projectTestHelpers "${PANGU_ENGINE_SOURCE_DIR}/Tests/BuildSystem/Fixtures")
include("${projectTestHelpers}/ProjectTestHelpers.cmake")
include("${projectTestHelpers}/NativeEngineFixture.cmake")
include("${projectTestHelpers}/IntegrationProjectFixture.cmake")

_pangu_begin_test_run("${PANGU_TEST_ROOT}")
set(nativeStaging "${CMAKE_CURRENT_LIST_DIR}/NativeStaging.init.gradle")
set(nativeRoot "${PANGU_TEST_ROOT}/Native")

set(engine "${PANGU_TEST_ROOT}/FixtureEngine")
_pangu_prepare_native_engine_fixture("${PANGU_ENGINE_SOURCE_DIR}" "${engine}" toolArgs Shaders)
file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Scripts/build.ps1" DESTINATION "${engine}/Scripts")
file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Templates/Android" DESTINATION "${engine}/Templates"
    PATTERN ".gradle" EXCLUDE PATTERN "build" EXCLUDE PATTERN "local.properties" EXCLUDE)
set(template "${engine}/Templates/Android")
_pangu_prepare_integration_projects("${engine}" "${PANGU_TEST_ROOT}" projectA projectB)
foreach(label IN ITEMS A B)
    set(project "${project${label}}")
    file(MAKE_DIRECTORY "${project}/Assets/Nested" "${project}/Config/Nested")
    file(WRITE "${project}/Assets/Nested/shared.txt" "${label} asset\n")
    file(WRITE "${project}/Config/Nested/shared.txt" "${label} config\n")
    file(WRITE "${project}/Config/${label}.txt" "${label}\n")
endforeach()
set(inputId "00000000000000000000000000000001")
file(APPEND "${projectA}/Project.toml" "\n[assets]\ninputMappings = [{id='${inputId}',path='Nested/registered.input.json'}]\n")
file(COPY_FILE "${PANGU_ENGINE_SOURCE_DIR}/Tests/Input/Fixtures/Gameplay.input.json"
    "${projectA}/Assets/Nested/registered.input.json")
file(WRITE "${projectA}/Assets/Nested/ordinary.input.json" "unregistered")
_pangu_pin_integration_projects("${engine}" "${projectB}" Scripts Templates/Android)

_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    -E
    chdir
    "${engine}"
    "${CMAKE_COMMAND}"
    --preset
    android-arm64
)
if(NOT commandStdout MATCHES "Build files have been written to: ([^\r\n]+)")
    message(FATAL_ERROR "Cannot locate the configured Android producer: ${commandStdout}")
endif()
set(native "${CMAKE_MATCH_1}")
# 冷的隔离 Engine 需要先生成宿主工具，Android 消费图只导入其产物。
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${native}" --target PanguMetaToolHost)
find_program(ninja ninja REQUIRED)
_pangu_run_project_command(
    PASS
    ""
    "${ninja}"
    -C
    "${native}"
    -t
    commands
    PanguGame
)
if(commandOutput MATCHES "gradlew|assembleAgdk|\\.apk")
    message(FATAL_ERROR "Native Game graph invokes Android packaging")
endif()
set(aar)
if(DEFINED ENV{PANGU_SWAPPY_AAR})
    list(APPEND aar "-PpanguSwappyAar=$ENV{PANGU_SWAPPY_AAR}")
endif()
find_program(python NAMES python REQUIRED)
set(pythonCommand "${CMAKE_COMMAND}" -E env --unset=PYTHONOPTIMIZE "PYTHONPATH=${projectTestHelpers}" "${python}" -B)
function(_pangu_check_android_reuse mode)
    set(project "${projectA}")
    set(name FixtureGameA)
    set(work "${PANGU_TEST_ROOT}/${mode}")
    file(MAKE_DIRECTORY "${work}")
    _pangu_run_project_command(PASS "" powershell -NoProfile -ExecutionPolicy Bypass -File
        "${engine}/Scripts/build.ps1" build -Platform android -Config Debug -LinkMode "${mode}")
    if(NOT commandStdout MATCHES "Build files have been written to: ([^\r\n]+)")
        message(FATAL_ERROR "Cannot locate the CLI build tree: ${commandStdout}")
    endif()
    set(producer "${CMAKE_MATCH_1}")
    set(cli "${project}/Build/Android/Game/${mode}/Debug")
    file(TO_CMAKE_PATH "$ENV{ANDROID_NDK_HOME}/build/cmake/android.toolchain.cmake" toolchain)
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -S "${engine}/cmake/ProjectConsumer" -B "${cli}"
        -G Ninja "-DCMAKE_TOOLCHAIN_FILE=${toolchain}" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29
        -DANDROID_STL=c++_shared -DCMAKE_BUILD_TYPE=Debug -DPANGU_TARGET_KIND=Game "-DPANGU_LINK_MODE=${mode}"
        "-DPANGU_PROJECT_MANIFEST=${project}/Project.toml" "-DPANGU_ENGINE_SOURCE_DIR=${engine}")
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${cli}" --target "${name}ForGame")
    file(COPY_FILE "${producer}/.ninja_log" "${work}/cli.log")
    file(COPY_FILE "${producer}/compile_commands.json" "${work}/cli-compile.json")
    file(TOUCH "${work}/Start")
    if(mode STREQUAL Monolithic)
        set(selection "-PpanguProject=${project}/Project.toml" "-PpanguLinkMode=${mode}")
    else()
        set(selection --project-prop "panguProject=${project}" "--project-prop=panguLinkMode=${mode}")
    endif()
    set(staging "${nativeRoot}/${name}/${mode}")
    _pangu_run_project_command(PASS "" "${template}/gradlew.bat" -p "${template}"
        -I "${nativeStaging}" "-DpanguIntegrationNativeRoot=${staging}"
        :app:assembleAgdkDebug --rerun-tasks ${selection} ${aar})
    _pangu_run_project_command(PASS "" ${pythonCommand} "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/AndroidPackage.py"
        "${work}" "${engine}" "${producer}" "${cli}" "${project}/Build/Android/Gradle/${mode}"
        "${mode}" "${name}" "${project}" "${staging}")
    message(STATUS "${commandOutput}")
endfunction()

function(check_package project name mode phase)
    set(gradleRoot "${project}/Build/Android/Gradle/${mode}")
    set(package "${gradleRoot}/app/outputs/apk/agdk/debug/${name}-${mode}-Debug.apk")
    set(unpacked "${PANGU_TEST_ROOT}/Extracted-${name}-${mode}-${phase}")
    file(ARCHIVE_EXTRACT INPUT "${package}" DESTINATION "${unpacked}")
    if(mode STREQUAL Modular)
        set(business "${unpacked}/lib/arm64-v8a/libPanguGame-${name}.so")
    else()
        set(business "${unpacked}/lib/arm64-v8a/libPanguPackagedGame.so")
    endif()
    set(entry "${unpacked}/lib/arm64-v8a/libPanguPackagedGame.so")
    file(STRINGS "${entry}" exports REGEX "ANativeActivity_onCreate")
    _pangu_require_test_text("${exports}" "ANativeActivity_onCreate")
    file(STRINGS "${business}" identities REGEX "FixtureGame[AB]")
    _pangu_require_test_text("${identities}" "${name}")
    if(name STREQUAL FixtureGameA)
        set(other FixtureGameB)
        set(label A)
        set(otherLabel B)
        if(EXISTS "${unpacked}/assets/Assets/Nested/registered.input.json" OR
                NOT EXISTS "${unpacked}/assets/Assets/Nested/ordinary.input.json" OR
                NOT EXISTS "${unpacked}/assets/CompiledAssets/Input/${inputId}.input.recipe" OR
                NOT EXISTS "${unpacked}/assets/CompiledAssets/Input/index.json")
            message(FATAL_ERROR "Incorrect packaged input mapping members for ${name}")
        endif()
    else()
        set(other FixtureGameA)
        set(label B)
        set(otherLabel A)
        if(phase STREQUAL Initial)
            set(texture "Material[1]/brick[1].tex")
        else()
            set(texture "MATERIAL[1]/BRICK[1].tex")
        endif()
        set(textures "${unpacked}/assets/CompiledAssets/Textures")
        file(GLOB_RECURSE members RELATIVE "${textures}" "${textures}/*")
        if(NOT members STREQUAL texture)
            message(FATAL_ERROR "APK texture entries differ: expected ${texture}, got ${members}")
        endif()
        file(READ "${textures}/${texture}" header LIMIT 12 HEX)
        if(NOT header STREQUAL "ab4b5458203131bb0d0a1a0a")
            message(FATAL_ERROR "Missing KTX payload in APK: ${texture}")
        endif()
    endif()
    _pangu_reject_test_text("${identities}" "${other}")
    foreach(relative IN ITEMS Assets/FixtureIdentity.txt Assets/Nested/shared.txt Config/Nested/shared.txt
        "Config/${label}.txt" Assets/Nested/added.txt)
        set(member "${unpacked}/assets/${relative}")
        if(EXISTS "${project}/${relative}")
            file(SHA256 "${project}/${relative}" expected)
            file(SHA256 "${member}" packaged)
            if(NOT expected STREQUAL packaged)
                message(FATAL_ERROR "Incorrect packaged content: ${member}")
            endif()
        elseif(EXISTS "${member}")
            message(FATAL_ERROR "Deleted project input remains in APK: ${member}")
        endif()
    endforeach()
    if(EXISTS "${unpacked}/assets/Config/${otherLabel}.txt" OR
        EXISTS "${unpacked}/lib/arm64-v8a/libPanguGame-${other}.so")
        message(FATAL_ERROR "APK for ${name} contains ${other} outputs")
    endif()
    file(STRINGS "${gradleRoot}/NativeShaders/agdkDebug/ShaderRoot.txt" shaderRoot LIMIT_COUNT 1)
    foreach(shader IN ITEMS Graph.vert Graph.frag)
        file(SHA256 "${shaderRoot}/ANDROID_VULKAN/${shader}" selectedShader)
        file(SHA256 "${unpacked}/assets/CompiledShaders/ANDROID_VULKAN/${shader}" packagedShader)
        if(NOT selectedShader STREQUAL packagedShader)
            message(FATAL_ERROR "APK shader differs from the selected project output: ${shader}")
        endif()
    endforeach()
    set(fragmentHash "${packagedShader}" PARENT_SCOPE)
    set(package "${package}" PARENT_SCOPE)
endfunction()

_pangu_check_android_reuse(Monolithic)
check_package("${projectA}" FixtureGameA Monolithic Initial)
set(aFragment "${fragmentHash}")
set(aMono "${package}")
file(SHA256 "${aMono}" originalMono)
_pangu_check_android_reuse(Modular)
file(SHA256 "${aMono}" retainedMono)
if(NOT retainedMono STREQUAL originalMono)
    message(FATAL_ERROR "Modular packaging changed the Monolithic APK")
endif()
check_package("${projectA}" FixtureGameA Modular Initial)
set(aModular "${package}")
file(SHA256 "${aModular}" originalModular)

_pangu_run_project_command(FAIL "This Android build requires --project-cache-dir"
    "${template}/gradlew.bat" --no-daemon -p "${template}" --project-cache-dir "${PANGU_TEST_ROOT}/WrongCache"
    "-PpanguProject=${projectA}" help)

function(build_neighbor phase)
    set(name FixtureGameB)
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -E env "ORG_GRADLE_PROJECT_panguProject=${projectB}"
        "${template}/gradlew.bat" -p "${template}"
        -I "${nativeStaging}" "-DpanguIntegrationNativeRoot=${nativeRoot}/${name}/Monolithic"
        :app:assembleAgdkDebug -PpanguLinkMode=Monolithic ${aar})
    check_package("${projectB}" "${name}" Monolithic "${phase}")
    if(fragmentHash STREQUAL aFragment)
        message(FATAL_ERROR "FixtureGameB must package a distinct fragment shader")
    endif()
    file(SHA256 "${aMono}" retainedMono)
    file(SHA256 "${aModular}" retainedModular)
    if(NOT retainedMono STREQUAL originalMono OR NOT retainedModular STREQUAL originalModular)
        message(FATAL_ERROR "Packaging FixtureGameB changed a FixtureGameA APK")
    endif()
endfunction()

file(MAKE_DIRECTORY "${projectB}/Assets/Material[1]")
file(COPY_FILE "${PANGU_ENGINE_SOURCE_DIR}/Projects/OriginGame/Assets/Textures/brick.png"
    "${projectB}/Assets/Material[1]/brick[1].png")
file(APPEND "${projectB}/Project.toml" "\n[assets]\nbaseColorTextures = ['Material[1]/brick[1].png']\n")
build_neighbor(Initial)
file(RENAME "${projectB}/Assets/Material[1]" "${projectB}/Assets/Renaming")
file(RENAME "${projectB}/Assets/Renaming" "${projectB}/Assets/MATERIAL[1]")
file(RENAME "${projectB}/Assets/MATERIAL[1]/brick[1].png" "${projectB}/Assets/MATERIAL[1]/renaming.tmp")
file(RENAME "${projectB}/Assets/MATERIAL[1]/renaming.tmp" "${projectB}/Assets/MATERIAL[1]/BRICK[1].png")
file(READ "${projectB}/Project.toml" neighborManifest)
string(REPLACE "Material[1]/brick[1]" "MATERIAL[1]/BRICK[1]" neighborManifest "${neighborManifest}")
file(WRITE "${projectB}/Project.toml" "${neighborManifest}")
file(REMOVE "${projectB}/Assets/Nested/shared.txt" "${projectB}/Config/B.txt")
file(WRITE "${projectB}/Config/Nested/shared.txt" "updated B config\n")
file(WRITE "${projectB}/Assets/Nested/added.txt" "added B asset\n")
build_neighbor(Updated)

set(variants "${PANGU_TEST_ROOT}/Swappy")
file(MAKE_DIRECTORY "${variants}")
_pangu_run_project_command(PASS "" ${pythonCommand} "${CMAKE_CURRENT_LIST_DIR}/AndroidSwappyVariants.py"
    "${engine}" "${variants}" "${projectA}" FixtureGameA "${projectB}" FixtureGameB
    "${template}/gradlew.bat" "${nativeStaging}" "${nativeRoot}")
message(STATUS "${commandOutput}")
message(STATUS "Project integration Android packaging passed: ${PANGU_TEST_ROOT}")
