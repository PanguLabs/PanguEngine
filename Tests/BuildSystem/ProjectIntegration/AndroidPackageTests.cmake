cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/ProjectTestHelpers.cmake")
set(template "${PANGU_ENGINE_SOURCE_DIR}/Templates/Android")
if(NOT EXISTS "${template}/gradlew.bat")
    message(FATAL_ERROR "Missing project-selectable Android wrapper: ${template}/gradlew.bat")
endif()
set(project "${PANGU_ENGINE_SOURCE_DIR}/Projects/OriginGame")
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    -E
    chdir
    "${PANGU_ENGINE_SOURCE_DIR}"
    "${CMAKE_COMMAND}"
    --preset
    android-arm64
)
if(NOT commandStdout MATCHES "Build files have been written to: ([^\r\n]+)")
    message(FATAL_ERROR "Cannot locate the configured Android producer: ${commandStdout}")
endif()
set(native "${CMAKE_MATCH_1}")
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
foreach(name IN ITEMS OriginGame X1Game X2Game)
    _pangu_reject_test_text("${commandOutput}" "${name}")
endforeach()
if(commandOutput MATCHES "gradlew|assembleAgdk|\\.apk")
    message(FATAL_ERROR "Native Game graph invokes Android packaging")
endif()
set(aar)
if(DEFINED ENV{PANGU_SWAPPY_AAR})
    list(APPEND aar "-PpanguSwappyAar=$ENV{PANGU_SWAPPY_AAR}")
endif()
find_program(python NAMES python REQUIRED)
function(_pangu_check_android_reuse mode)
    set(work "${PANGU_TEST_ROOT}/${mode}")
    file(MAKE_DIRECTORY "${work}")
    _pangu_run_project_command(PASS "" powershell -NoProfile -ExecutionPolicy Bypass -File
        "${PANGU_ENGINE_SOURCE_DIR}/Scripts/build.ps1" build -Platform android -Config Debug -LinkMode "${mode}")
    if(NOT commandStdout MATCHES "Build files have been written to: ([^\r\n]+)")
        message(FATAL_ERROR "Cannot locate the CLI build tree: ${commandStdout}")
    endif()
    set(producer "${CMAKE_MATCH_1}")
    set(cli "${project}/Build/Android/Game/${mode}/Debug")
    file(TO_CMAKE_PATH "$ENV{ANDROID_NDK_HOME}/build/cmake/android.toolchain.cmake" toolchain)
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -S "${PANGU_ENGINE_SOURCE_DIR}/cmake/ProjectConsumer" -B "${cli}"
        -G Ninja "-DCMAKE_TOOLCHAIN_FILE=${toolchain}" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29
        -DANDROID_STL=c++_shared -DCMAKE_BUILD_TYPE=Debug -DPANGU_TARGET_KIND=Game "-DPANGU_LINK_MODE=${mode}"
        "-DPANGU_PROJECT_MANIFEST=${project}/Project.toml" "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}")
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${cli}" --target OriginGameForGame)
    file(COPY_FILE "${producer}/.ninja_log" "${work}/cli.log")
    file(COPY_FILE "${producer}/compile_commands.json" "${work}/cli-compile.json")
    file(TOUCH "${work}/Start")
    if(mode STREQUAL Monolithic)
        set(selection "-PpanguProject=${project}/Project.toml" "-PpanguLinkMode=${mode}")
    else()
        set(selection --project-prop "panguProject=${project}" "--project-prop=panguLinkMode=${mode}")
    endif()
    _pangu_run_project_command(PASS "" "${template}/gradlew.bat" -p "${template}" :app:assembleAgdkDebug --rerun-tasks ${selection} ${aar})
    _pangu_run_project_command(PASS "" "${python}" -B "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/AndroidPackage.py"
        "${work}" "${PANGU_ENGINE_SOURCE_DIR}" "${producer}" "${cli}" "${project}/Build/Android/Gradle/${mode}" "${mode}")
    message(STATUS "${commandOutput}")
endfunction()
_pangu_check_android_reuse(Monolithic)
set(apk "${project}/Build/Android/Gradle/Monolithic/app/outputs/apk/agdk/debug/app-agdk-debug.apk")
set(extracted "${PANGU_TEST_ROOT}/Package")
file(ARCHIVE_EXTRACT INPUT "${apk}" DESTINATION "${extracted}")
set(entry "${extracted}/lib/arm64-v8a/libPanguPackagedGame.so")
foreach(
    member
    IN
    ITEMS
        "${entry}"
        "${extracted}/assets/PathStatement.txt"
        "${extracted}/assets/CompiledShaders/ANDROID_VULKAN/Graph.vert"
        "${extracted}/assets/CompiledShaders/ANDROID_VULKAN/Graph.frag"
)
    if(NOT EXISTS "${member}")
        message(FATAL_ERROR "Selected Android package is missing ${member}")
    endif()
endforeach()
file(STRINGS "${entry}" identities REGEX "OriginGame|X1Game|X2Game|ANativeActivity_onCreate")
if(
    NOT identities
        MATCHES
        "ANativeActivity_onCreate"
    OR NOT identities
        MATCHES
        "OriginGame"
    OR identities
        MATCHES
        "X[12]Game"
)
    message(FATAL_ERROR "Unexpected native entry or game identity in ${entry}")
endif()
file(SHA256 "${apk}" original)
_pangu_check_android_reuse(Modular)
set(modular "${project}/Build/Android/Gradle/Modular/app/outputs/apk/agdk/debug/app-agdk-debug.apk")
file(SHA256 "${apk}" retained)
if(NOT retained STREQUAL original)
    message(FATAL_ERROR "Modular packaging changed the Monolithic APK")
endif()
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    -E
    tar
    tf
    "${modular}"
)
_pangu_require_test_text("${commandOutput}" "lib/arm64-v8a/libPanguGame-OriginGame.so")
if(commandOutput MATCHES "X[12]Game")
    message(FATAL_ERROR "Modular APK contains another project's business module")
endif()
file(SHA256 "${modular}" originalModular)
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    -E
    env
    "ORG_GRADLE_PROJECT_panguProject=${PANGU_ENGINE_SOURCE_DIR}/Projects/X1Game"
    "${template}/gradlew.bat"
    --no-daemon
    -p
    "${template}"
    :app:assembleAgdkDebug
    -PpanguLinkMode=Monolithic
    ${aar}
)
file(SHA256 "${apk}" retained)
file(SHA256 "${modular}" retainedModular)
if(NOT retained STREQUAL original OR NOT retainedModular STREQUAL originalModular)
    message(FATAL_ERROR "Packaging another project changed an OriginGame APK")
endif()
_pangu_run_project_command(
    FAIL
    "This Android build requires --project-cache-dir"
    "${template}/gradlew.bat"
    --no-daemon
    -p
    "${template}"
    --project-cache-dir
    "${PANGU_TEST_ROOT}/WrongCache"
    "-PpanguProject=${project}"
    help
)
# 真实外部项目互为邻居。短路径为 NDK 和 AGP 生成的对象路径留出空间。
set(fixture "${PANGU_ENGINE_SOURCE_DIR}/Build/Android/Tests/APK/${runId}")
foreach(name IN ITEMS Selected Neighbor)
    set(root "${fixture}/${name}")
    file(
        MAKE_DIRECTORY
            "${root}/Assets/Nested"
            "${root}/Config/Nested"
    )
    if(name STREQUAL Selected)
        set(module X1Game)
    else()
        set(module X2Game)
    endif()
    file(WRITE "${root}/Project.toml" "[project]\nname = \"${module}\"\n\n[modules]\ngame = \"${module}\"\n")
    file(WRITE "${root}/Engine.commit" "${engineHead}\n")
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/${module}/Source" DESTINATION "${root}")
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Templates/PanguProject/CMakeLists.txt" DESTINATION "${root}")
    file(WRITE "${root}/Assets/Nested/shared.txt" "${name} asset\n")
    file(WRITE "${root}/Config/Nested/shared.txt" "${name} config\n")
    file(WRITE "${root}/Config/${name}.txt" "${name}\n")
endforeach()

function(check_resource_package name other phase)
    set(root "${fixture}/${name}")
    _pangu_run_project_command(
        PASS
        ""
        "${template}/gradlew.bat"
        --no-daemon
        -p
        "${template}"
        :app:assembleAgdkDebug
        "-PpanguProject=${root}"
        ${aar}
    )
    set(package "${root}/Build/Android/Gradle/Monolithic/app/outputs/apk/agdk/debug/app-agdk-debug.apk")
    set(unpacked "${PANGU_TEST_ROOT}/${name}-${phase}")
    file(ARCHIVE_EXTRACT INPUT "${package}" DESTINATION "${unpacked}")
    file(STRINGS "${unpacked}/lib/arm64-v8a/libPanguPackagedGame.so" identities REGEX "X[12]Game|ANativeActivity_onCreate")
    if(name STREQUAL Selected)
        set(expected X1Game)
        set(unrelated X2Game)
    else()
        set(expected X2Game)
        set(unrelated X1Game)
    endif()
    _pangu_require_test_text("${identities}" "${expected}")
    _pangu_reject_test_text("${identities}" "${unrelated}")
    _pangu_require_test_text("${identities}" "ANativeActivity_onCreate")
    foreach(relative IN ITEMS Assets/Nested/shared.txt Config/Nested/shared.txt "Config/${name}.txt")
        set(member "${unpacked}/assets/${relative}")
        if(EXISTS "${root}/${relative}")
            file(SHA256 "${root}/${relative}" expected)
            file(SHA256 "${member}" packaged)
            if(NOT expected STREQUAL packaged)
                message(FATAL_ERROR "Incorrect packaged content: ${member}")
            endif()
        elseif(EXISTS "${member}")
            message(FATAL_ERROR "Deleted project input remains in APK: ${member}")
        endif()
    endforeach()
    if(EXISTS "${unpacked}/assets/Config/${other}.txt")
        message(FATAL_ERROR "APK for ${name} contains ${other} resources")
    endif()
endfunction()

check_resource_package(Selected Neighbor Initial)
check_resource_package(Neighbor Selected Initial)
file(
    REMOVE
    "${fixture}/Selected/Assets/Nested/shared.txt"
    "${fixture}/Selected/Config/Selected.txt"
)
file(WRITE "${fixture}/Selected/Config/Nested/shared.txt" "updated selected config\n")
check_resource_package(Selected Neighbor Rebuilt)
_pangu_run_project_command(PASS "" "${python}" -B "${CMAKE_CURRENT_LIST_DIR}/AndroidSwappyVariants.py"
    "${PANGU_ENGINE_SOURCE_DIR}" "${fixture}" "${fixture}/Selected" "${template}/gradlew.bat")
message(STATUS "${commandOutput}")
