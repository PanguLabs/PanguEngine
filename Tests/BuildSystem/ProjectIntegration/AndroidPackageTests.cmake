include("${CMAKE_CURRENT_LIST_DIR}/ProjectTestHelpers.cmake")
set(template "${PANGU_ENGINE_SOURCE_DIR}/Templates/Android")
if(NOT EXISTS "${template}/gradlew.bat")
    message(FATAL_ERROR "Missing project-selectable Android wrapper: ${template}/gradlew.bat")
endif()
set(project "${PANGU_ENGINE_SOURCE_DIR}/Projects/OriginGame")
set(native "${PANGU_ENGINE_SOURCE_DIR}/Build/Android/Game/Monolithic/Release/Native")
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
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    --build
    "${native}"
    --target
    PanguGame
)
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
    _pangu_require_test_text("${commandOutput}" "lib${name}GameHost.so")
endforeach()
if(commandOutput MATCHES "gradlew|assembleAgdk|\\.apk")
    message(FATAL_ERROR "Native Game graph invokes Android packaging")
endif()
set(aar)
if(DEFINED ENV{PANGU_SWAPPY_AAR})
    list(APPEND aar "-PpanguSwappyAar=$ENV{PANGU_SWAPPY_AAR}")
endif()
_pangu_run_project_command(
    PASS
    ""
    "${template}/gradlew.bat"
    --no-daemon
    -p
    "${template}"
    :app:assembleAgdkDebug
    "-PpanguProject=${project}/Project.toml"
    -PpanguLinkMode=Monolithic
    ${aar}
)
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
_pangu_run_project_command(
    PASS
    ""
    "${template}/gradlew.bat"
    --no-daemon
    -p
    "${template}"
    :app:assembleAgdkDebug
    --project-prop
    "panguProject=${project}"
    --project-prop=panguLinkMode=Modular
    ${aar}
)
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
# 可变项目只验证资源打包；原生入口、着色器和两种链接模式由上面的正式项目断言覆盖。
set(fixture "${PANGU_TEST_ROOT}/ResourceProjects")
foreach(name IN ITEMS Selected Neighbor)
    set(root "${fixture}/${name}")
    file(
        MAKE_DIRECTORY
            "${root}/Assets/Nested"
            "${root}/Config/Nested"
            "${root}/Source/ResourceGame"
    )
    file(WRITE "${root}/Project.toml" "[project]\nname = \"${name}\"\n\n[modules]\ngame = \"ResourceGame\"\n")
    file(WRITE "${root}/Assets/Nested/shared.txt" "${name} asset\n")
    file(WRITE "${root}/Config/Nested/shared.txt" "${name} config\n")
    file(WRITE "${root}/Config/${name}.txt" "${name}\n")
    file(WRITE "${root}/Source/ResourceGame/entry.c" "int package_fixture(void) { return 0; }\n")
    file(
        WRITE "${root}/CMakeLists.txt"
        [=[
cmake_minimum_required(VERSION 4.0)
project(AndroidPackageResourceFixture LANGUAGES C)
if(NOT ANDROID OR NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Android package fixture requires Android Clang")
endif()
add_library(PanguPackagedGame SHARED Source/ResourceGame/entry.c)
file(MAKE_DIRECTORY "${PANGU_ANDROID_ASSET_ROOT}/CompiledShaders")
file(WRITE "${PANGU_ANDROID_ASSET_ROOT}/ShaderRoot.txt" "${PANGU_ANDROID_ASSET_ROOT}/CompiledShaders")
]=]
    )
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
