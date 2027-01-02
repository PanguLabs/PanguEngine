cmake_minimum_required(VERSION 4.0)
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "SceneGraph tests require Clang")
endif()

include("${PROJECT_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
pangu_require_googletest(RTTI ON)

add_executable(PanguSceneGraphTests CompositionTests.cpp DocumentTests.cpp HierarchyTests.cpp LoadTests.cpp RequestTests.cpp)
target_link_libraries(PanguSceneGraphTests PRIVATE PanguBuildOptions Pangu::ECS ThirdParty::GoogleTestMain)
set_target_properties(PanguSceneGraphTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
pangu_stage_host_runtime(TARGET PanguSceneGraphTests)
pangu_register_gtest(TARGET PanguSceneGraphTests AREA scene-graph BOUNDARY unit TIER fast)

pangu_register_test(
    NAME SceneGraph.OriginGameDoor
    COMMAND
        "${CMAKE_COMMAND}"
        "-DengineSource=${PROJECT_SOURCE_DIR}"
        "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/SceneGraph.OriginGameDoor"
        "-Dplatform=${PANGU_TARGET_PLATFORM}"
        "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
        "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
        "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
        "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/OriginGameDoor.cmake"
    AREA scene-graph
    BOUNDARY integration
    TIER full
    REQUIRES subprocess nested-build
    PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
    TIMEOUT 1800
)

if(TARGET PanguSceneEditorCore)
    add_executable(PanguSceneEditorCoreTests
        AssetDropTests.cpp AssetEditTests.cpp AssetIndexTests.cpp AssetRegistryParityTests.cpp AuthorDocumentTests.cpp
        AuthorSceneTests.cpp EditingTests.cpp PlayTests.cpp SceneSwitchTests.cpp)
    target_include_directories(PanguSceneEditorCoreTests PRIVATE "${PROJECT_SOURCE_DIR}/Tests/Support")
    target_link_libraries(PanguSceneEditorCoreTests PRIVATE PanguBuildOptions PanguSceneEditorCore ThirdParty::GoogleTestMain)
    set_target_properties(PanguSceneEditorCoreTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
    pangu_stage_host_runtime(TARGET PanguSceneEditorCoreTests)
    pangu_register_gtest(TARGET PanguSceneEditorCoreTests AREA scene-editor-core BOUNDARY unit TIER fast)

    add_executable(PanguSceneCookWorkspaceTest CookWorkspaceComparison.cpp)
    target_link_libraries(PanguSceneCookWorkspaceTest PRIVATE PanguBuildOptions PanguSceneEditorCore ThirdParty::GoogleTestMain)
    set_target_properties(PanguSceneCookWorkspaceTest PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
    pangu_stage_host_runtime(TARGET PanguSceneCookWorkspaceTest)
    add_dependencies(PanguSceneCookWorkspaceTest PanguAssetForgeTools)
    get_property(sceneCookTool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
    pangu_register_test(
        NAME SceneCook.WorkspaceParity
        COMMAND
            "${CMAKE_COMMAND}"
            "-DPANGU_TOOL_EXE=${sceneCookTool}"
            "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/SceneCook.WorkspaceParity"
            "-DPANGU_ENGINE_ROOT=${PROJECT_SOURCE_DIR}"
            "-DfixtureForge=${PANGU_TEST_ARTIFACT_ROOT}/PanguBuiltinForge"
            "-DPANGU_WORKSPACE_COMPARE=$<TARGET_FILE:PanguSceneCookWorkspaceTest>"
            -P "${PROJECT_SOURCE_DIR}/Tests/BuildTools/PanguBuildTool/SceneCookTests.cmake"
        AREA scene-graph
        BOUNDARY integration
        TIER precommit
        BUILD_TARGETS PanguSceneCookWorkspaceTest
        REQUIRES subprocess
    )

    add_executable(PanguProjectSceneTest ProjectSceneTests.cpp)
    target_link_libraries(PanguProjectSceneTest PRIVATE PanguBuildOptions PanguSceneEditorCore ThirdParty::GoogleTestMain)
    set_target_properties(PanguProjectSceneTest PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
    pangu_stage_host_runtime(TARGET PanguProjectSceneTest)
    set(projectSceneRequirements subprocess nested-build)
    if(WIN32 OR LINUX)
        list(APPEND projectSceneRequirements gpu window)
    endif()
    pangu_register_test(
        NAME SceneGraph.ProjectScene
        COMMAND
            "${CMAKE_COMMAND}"
            "-DengineSource=${PROJECT_SOURCE_DIR}"
            "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/SceneGraph.ProjectScene"
            "-DprojectCompare=$<TARGET_FILE:PanguProjectSceneTest>"
            "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
            "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/ProjectScene.cmake"
        AREA scene-graph
        BOUNDARY system
        TIER full
        BUILD_TARGETS PanguProjectSceneTest
        REQUIRES ${projectSceneRequirements}
        PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
        TIMEOUT 1800
    )
    set_property(TEST SceneGraph.ProjectScene PROPERTY RUN_SERIAL TRUE)
    if(APPLE AND NOT IOS)
        set_property(TEST SceneGraph.ProjectScene PROPERTY SKIP_REGULAR_EXPRESSION
            "Docking macOS presentation pending:")
    endif()
endif()

if(TARGET PanguSceneEditorFrontend)
    pangu_attach_preview_tools(PanguSceneEditorFrontend)
    add_executable(PanguSceneEditorFrontendTests
        AssetBrowserTests.cpp EditorHostTests.cpp PlayInputTests.cpp EditorRoutingTests.cpp EditorTextTests.cpp
        PlaySnapshotTests.cpp PreviewQueueTests.cpp)
    target_include_directories(
        PanguSceneEditorFrontendTests
        PRIVATE
            "${PROJECT_SOURCE_DIR}/Source/Runtime/ProjectHost"
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Renderer/Private"
            "${PROJECT_SOURCE_DIR}/Tests/Renderer"
            "${PROJECT_SOURCE_DIR}/Tests/Support"
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Private/Desktop"
    )
    if(WIN32)
        target_include_directories(PanguSceneEditorFrontendTests PRIVATE
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Private/Desktop/Win32"
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Window/Private/Win32"
        )
    elseif(LINUX)
        target_sources(PanguSceneEditorFrontendTests PRIVATE LinuxEditorTests.cpp)
        target_include_directories(PanguSceneEditorFrontendTests PRIVATE
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Window/Private/Wayland"
        )
    elseif(APPLE AND NOT IOS)
        target_sources(PanguSceneEditorFrontendTests PRIVATE MacEditorTests.cpp)
        target_include_directories(PanguSceneEditorFrontendTests PRIVATE
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Private/Desktop/Mac"
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Window/Private/Mac"
        )
    endif()
    if(LINUX OR (APPLE AND NOT IOS))
        # 最小 Engine 夹具链接 Tests，门轨迹测试沿真实测试源定位生产项目。
        file(REAL_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../Projects/OriginGame" doorProject)
        set(doorSource "${doorProject}/Source/OriginGame")
        set(doorRecipes "${CMAKE_CURRENT_BINARY_DIR}/DoorParityRecipes")
        get_property(doorCookTool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
        set(doorScene "${doorRecipes}/Scenes/00000000000000000000000000001000.scene.recipe")
        set(doorInput "${doorRecipes}/Input/00000000000000000000000000003000.input.recipe")
        set(doorIndex "${doorRecipes}/Input/Index.json")
        file(GLOB_RECURSE doorAssets CONFIGURE_DEPENDS "${doorProject}/Assets/*")
        add_custom_command(
            OUTPUT "${doorScene}" "${doorInput}" "${doorIndex}"
            COMMAND "${CMAKE_COMMAND}" "-Dtool=${doorCookTool}" "-Dproject=${doorProject}" "-Doutput=${doorRecipes}"
                "-DPANGU_ENGINE_ROOT=${PROJECT_SOURCE_DIR}" "-DfixtureForge=${PANGU_TEST_ARTIFACT_ROOT}/PanguBuiltinForge"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/OriginDoorStage.cmake"
            DEPENDS PanguAssetForgeTools "${doorCookTool}" "${doorProject}/Project.toml" "${doorProject}/AssetStage.json"
                ${doorAssets} "${CMAKE_CURRENT_SOURCE_DIR}/OriginDoorStage.cmake" "${CMAKE_CURRENT_SOURCE_DIR}/SceneProjectFixture.cmake"
            VERBATIM
        )
        target_sources(PanguSceneEditorFrontendTests PRIVATE
            DoorParityTests.cpp DoorReplay.h "${doorSource}/Door.cpp" "${doorScene}" "${doorInput}" "${doorIndex}")
        target_compile_definitions(PanguSceneEditorFrontendTests PRIVATE
            "PG_DOOR_ASSETS=\"${doorProject}/Assets\"" "PG_DOOR_RECIPES=\"${doorRecipes}\"")
        target_include_directories(PanguSceneEditorFrontendTests PRIVATE "${doorSource}")
        target_link_libraries(PanguSceneEditorFrontendTests PRIVATE Pangu::EngineHost Pangu::Input Pangu::Renderer)
    endif()
    target_link_libraries(
        PanguSceneEditorFrontendTests
        PRIVATE PanguBuildOptions PanguSceneEditorFrontend Pangu::Application Pangu::Window
            ThirdParty::ImGui ThirdParty::GoogleTestMain ThirdParty::NlohmannJson
    )
    set_target_properties(PanguSceneEditorFrontendTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
    _pangu_set_platform_graphics_runtime_files(PanguSceneEditorFrontendTests)
    pangu_stage_host_runtime(TARGET PanguSceneEditorFrontendTests)
    pangu_register_gtest(TARGET PanguSceneEditorFrontendTests AREA scene-editor-frontend BOUNDARY integration TIER precommit)
    # 仅异步预览用例需要线程和子进程，保留其余面板用例原有资源边界。
    block()
        set(preview_AREA scene-editor-frontend)
        set(preview_BOUNDARY integration)
        set(preview_TIER precommit)
        set(preview_REQUIRES threads)
        _pangu_test_metadata(preview)
        set(threadLabels "${testLabels}")
        list(APPEND preview_REQUIRES subprocess)
        _pangu_test_metadata(preview)
        set(previewLabels "${CMAKE_CURRENT_BINARY_DIR}/PreviewLabels.cmake")
        file(CONFIGURE OUTPUT "${previewLabels}" CONTENT [=[
            set_tests_properties(PanguSceneEditorFrontendTests.PreviewQueue.NewestOnly
                PanguSceneEditorFrontendTests.PreviewQueue.NewSession
                PanguSceneEditorFrontendTests.PreviewQueue.CloseAndReopen PROPERTIES LABELS "@threadLabels@")
            set_tests_properties(PanguSceneEditorFrontendTests.PreviewQueue.MissingToolRecovery
                PanguSceneEditorFrontendTests.PreviewQueue.ColdMeshReceipt
                PanguSceneEditorFrontendTests.PreviewQueue.PolicyRefresh
                PanguSceneEditorFrontendTests.PreviewQueue.DeliveryInputs
                PROPERTIES LABELS "@testLabels@")
        ]=] @ONLY)
        set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${previewLabels}")
    endblock()

    if(LINUX AND PANGU_TARGET_KIND STREQUAL "Editor" AND PANGU_LINK_MODE STREQUAL "Modular" AND TARGET PanguProjectHost)
        set(runtimeRoot "${PROJECT_SOURCE_DIR}/Source/Runtime")
        # 恢复宿主只替换 Editor 帧循环，沿用正式桌面宿主的 Stage 查询、输入加载与资产会话。
        set(hostRoot "${runtimeRoot}/ProjectHost")
        add_executable(PanguEditorRecoveryTests EXCLUDE_FROM_ALL WaylandRecoveryHost.cpp
            "${hostRoot}/Main.cpp" "${hostRoot}/ProjectLaunch.cpp"
            "${hostRoot}/EditorStage.cpp" "${hostRoot}/GameInputAssets.cpp")
        _pangu_attach_desktop_settings(PanguEditorRecoveryTests)
        _pangu_attach_stage_startup(PanguEditorRecoveryTests)
        target_compile_definitions(PanguEditorRecoveryTests PRIVATE
            PG_PROJECT_HOST_KIND="Editor" PG_PROJECT_PLATFORM="Linux"
            PG_PROJECT_LAYOUT="Editor/Modular/${CMAKE_BUILD_TYPE}"
            PG_PROJECT_HAS_APPLICATION PG_PROJECT_EDITOR_SCENE PG_PROJECT_DESKTOP_EDITOR)
        target_include_directories(PanguEditorRecoveryTests PRIVATE
            "${runtimeRoot}/Application/Private/Desktop" "${runtimeRoot}/Renderer/Private"
            "${runtimeRoot}/Window/Private/Wayland")
        target_link_libraries(PanguEditorRecoveryTests PRIVATE PanguBuildOptions Pangu::EngineHost
            PanguSceneEditorFrontend Pangu::Application Pangu::Window Pangu::Input
            ThirdParty::NlohmannJson ThirdParty::TomlPlusPlus)
        set_target_properties(PanguEditorRecoveryTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Recovery/Bin")
        _pangu_set_platform_graphics_runtime_files(PanguEditorRecoveryTests)
        pangu_stage_host_runtime(TARGET PanguEditorRecoveryTests APPLICATION)
        file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/WaylandRecoveryHost.txt"
            CONTENT "$<TARGET_FILE:PanguEditorRecoveryTests>")
    endif()
    if(WIN32)
        pangu_register_test(
            NAME SceneGraph.InteractiveEditorProcessOwnership
            COMMAND
                powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/ObserveProcessOwnership.ps1"
                -Evidence "${PANGU_TEST_ARTIFACT_ROOT}/SceneGraph.InteractiveEditorProcessOwnership"
            AREA scene-editor-frontend
            BOUNDARY integration
            TIER full
            REQUIRES subprocess
            TIMEOUT 60
        )
    elseif(LINUX)
        pangu_register_test(
            NAME SceneGraph.InteractiveEditorProcessOwnership
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/WaylandObserverTests.py"
            AREA scene-editor-frontend
            BOUNDARY integration
            TIER full
            REQUIRES subprocess
            TIMEOUT 60
        )
    elseif(APPLE AND NOT IOS)
        if(NOT CMAKE_OBJCXX_COMPILER_ID STREQUAL "Clang")
            message(FATAL_ERROR "PanguEditorAcceptanceObserver requires Objective-C++ Clang.")
        endif()
        add_executable(PanguEditorAcceptanceObserver ObserveMacEditor.mm)
        target_compile_options(PanguEditorAcceptanceObserver PRIVATE -fobjc-arc)
        target_link_libraries(PanguEditorAcceptanceObserver PRIVATE PanguBuildOptions
            "-framework AppKit" "-framework ApplicationServices" "-framework CoreGraphics" "-framework ImageIO"
            "-framework Metal" "-framework ScreenCaptureKit")
        set_target_properties(PanguEditorAcceptanceObserver PROPERTIES
            OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED ON OBJCXX_EXTENSIONS OFF)
        file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/EditorAcceptanceObserver.txt"
            CONTENT "$<TARGET_FILE:PanguEditorAcceptanceObserver>")
        pangu_register_test(
            NAME SceneGraph.InteractiveEditorProcessOwnership
            COMMAND "$<TARGET_FILE:PanguEditorAcceptanceObserver>" --test-ownership
                "${PANGU_TEST_ARTIFACT_ROOT}/SceneGraph.InteractiveEditorProcessOwnership"
            AREA scene-editor-frontend BOUNDARY integration TIER full BUILD_TARGETS PanguEditorAcceptanceObserver
            REQUIRES subprocess TIMEOUT 60
        )
    endif()
endif()
