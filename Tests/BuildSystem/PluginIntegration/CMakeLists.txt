cmake_minimum_required(VERSION 4.0)

function(_pangu_register_source_plugin_test name script)
    _pangu_prepare_source_test_root(testRoot "${PROJECT_SOURCE_DIR}" "${name}")
    set(requirements
        subprocess
        nested-build
    )
    set(resourceLocks PanguMetaHostBuild)
    set(testTimeout 900)
    if(name STREQUAL "ProjectIntegration.ExternalSwitch" AND CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
        # SMB 共享源码的多次严格修订检查与两次单体冷链接合计需要超过 900 秒。
        set(testTimeout 1800)
    elseif(name STREQUAL "ProjectIntegration.Deployment" AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        # 双模式冷构建刚产出搬移包就达到 900 秒，保留各启动和采样断言的原有期限。
        set(testTimeout 1200)
    elseif(name STREQUAL "ProjectIntegration.PluginEnable" AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        # 900 秒完成两种链接模式后仍需逐项执行五个严格 Git 校验负例。
        set(testTimeout 1500)
    elseif(name STREQUAL "ProjectIntegration.HostModuleConsumption" AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        # 四个宿主与资源图构建已耗尽 900 秒，设备无关的失效断言还需重配一次。
        set(testTimeout 1200)
    elseif(name STREQUAL "ProjectIntegration.NativeTargets" AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        # 两张冷图构建后还需执行移除源码与切换清单的检查。
        set(testTimeout 1500)
    elseif(name STREQUAL "ProjectIntegration.IncrementalBuild" AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        # macOS 的 SMB 冷构建达到 900 秒时尚未完成模式回切与插件规模检查。
        set(testTimeout 1800)
    elseif(name STREQUAL "ProjectIntegration.IncrementalBuild" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # SMB 上冷构建曾耗尽 900 秒，续跑剩余的回切和插件规模检查另需 111 秒。
        set(testTimeout 1500)
    endif()
    if(name MATCHES "^ProjectIntegration[.](GameEntry|Deployment|SharedGame|BuildOwnership|MonolithicReuse)$"
        OR (WIN32 AND name STREQUAL "ProjectIntegration.ExternalSwitch"))
        list(
            APPEND requirements
            gpu
            window
        )
        list(APPEND resourceLocks RendererDesktop)
    endif()
    pangu_register_test(
        NAME "${name}"
        COMMAND
            "${CMAKE_COMMAND}"
            -E
            env
            "CMAKE_BUILD_PARALLEL_LEVEL=${PANGU_TEST_BUILD_JOBS}"
            "${CMAKE_COMMAND}"
            "-DPANGU_ENGINE_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
            "-DPANGU_SOURCE_ROOT=${PROJECT_SOURCE_DIR}"
            "-DPANGU_TEST_ROOT=${testRoot}"
            "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            "-DPANGU_META_HOST_BUILD_ROOT=${CMAKE_BINARY_DIR}/Tests"
            ${ARGN}
            -P
            "${script}"
        BOUNDARY system
        AREA plugins
        TIER full
        TYPES
            regression
        REQUIRES
            ${requirements}
        PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
        TIMEOUT "${testTimeout}"
    )
    set_tests_properties(
        "${name}"
        PROPERTIES
            RESOURCE_LOCK
                "${resourceLocks}"
    )
endfunction()

_pangu_register_source_plugin_test(
    PluginIntegration.BuildToolConfigure
    "${CMAKE_CURRENT_SOURCE_DIR}/BuildToolConfigureTests.cmake"
)
foreach(scenario IN ITEMS FileLinks DirectoryLinks)
    _pangu_register_source_plugin_test(
        "PluginIntegration.Discovery${scenario}"
        "${CMAKE_CURRENT_SOURCE_DIR}/PluginDiscoveryInvalidationTests.cmake"
        "-DPANGU_INVALIDATION_SCENARIO=${scenario}"
    )
endforeach()
set(projectTests "${PROJECT_SOURCE_DIR}/Tests/BuildSystem/ProjectIntegration")
_pangu_register_source_plugin_test(ProjectIntegration.GameEntry "${projectTests}/GameEntryTests.cmake")
if(APPLE)
    set_tests_properties(
        ProjectIntegration.GameEntry
        PROPERTIES
            SKIP_REGULAR_EXPRESSION
                "GameEntry builds and lifecycle checks passed; no Metal device for Present"
    )
endif()
_pangu_register_source_plugin_test(ProjectIntegration.FindPackage "${projectTests}/FindPackageTests.cmake")
foreach(
    pair
    IN
    ITEMS
        "Deployment|ProjectDeploymentTests"
        "Manifest|ManifestTests"
        "ExternalSwitch|ExternalSwitchTests"
        "NativeTargets|NativeTargetsTests"
        "EditorActivation|EditorActivationTests"
        "ProjectPlugins|ProjectPluginsTests"
        "Layout|ProjectLayoutTests"
        "EngineRevision|EngineRevisionTests"
        "ConsumerConfigure|ConsumerConfigureTests"
        "Base|ProjectIntegrationTests"
        "PluginEnable|PluginEnableTests"
        "HostModuleConsumption|HostModuleConsumptionTests"
        "SharedDeploy|SharedDeployTests"
        "IncrementalBuild|IncrementalBuildTests"
        "PluginTestOwnership|PluginTestOwnershipTests"
        "PluginCollaboration|PluginCollaborationTests"
)
    string(
        REPLACE "|"
        ";"
        pair
        "${pair}"
    )
    list(GET pair 0 name)
    list(GET pair 1 script)
    set(stageArgs)
    if(name STREQUAL "Deployment" AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        list(
            APPEND stageArgs
            "-DPANGU_SAMPLER_BUILD=${CMAKE_BINARY_DIR}"
            "-DPANGU_MAC_WINDOW_SAMPLER=$<TARGET_FILE:PanguMacWindowSampler>"
        )
    elseif(name STREQUAL "Base")
        list(APPEND stageArgs -DPANGU_PROJECT_TEST_STAGE=Base)
    elseif(name STREQUAL "PluginTestOwnership" AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        list(APPEND stageArgs -DPANGU_OWNERSHIP_STAGE=Base)
    endif()
    _pangu_register_source_plugin_test("ProjectIntegration.${name}" "${projectTests}/${script}.cmake" ${stageArgs})
endforeach()
_pangu_register_source_plugin_test(
    ProjectIntegration.EcsWorld
    "${projectTests}/EcsWorldTests.cmake"
    "-DPANGU_LINK_MODE=${PANGU_LINK_MODE}"
)
if(CMAKE_HOST_WIN32)
    _pangu_register_source_plugin_test(ProjectIntegration.MonolithicReuse "${projectTests}/MonolithicReuseTests.cmake")
    _pangu_register_source_plugin_test(ProjectIntegration.AndroidPackage "${projectTests}/AndroidPackageTests.cmake")
    _pangu_register_source_plugin_test(ProjectIntegration.SharedEditor "${projectTests}/SharedEditorTests.cmake")
    _pangu_register_source_plugin_test(ProjectIntegration.SharedGame "${projectTests}/SharedGameTests.cmake")
    _pangu_register_source_plugin_test(ProjectIntegration.BuildOwnership "${projectTests}/ProjectBuildOwnershipTests.cmake")
endif()
_pangu_register_source_plugin_test(
    ProjectIntegration.EmbeddedEngine
    "${projectTests}/ProjectIntegrationTests.cmake"
    -DPANGU_PROJECT_TEST_STAGE=Engine
)
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    # 全量冷构建曾耗尽 1200 秒，后续还需验证分类负例和恢复。
    set_tests_properties(
        ProjectIntegration.EmbeddedEngine
        PROPERTIES
            TIMEOUT
                1800
    )
    foreach(stage IN ITEMS Project Engine Provider)
        _pangu_register_source_plugin_test(
            "ProjectIntegration.PluginTestOwnership.${stage}"
            "${projectTests}/PluginTestOwnershipTests.cmake"
            "-DPANGU_OWNERSHIP_STAGE=${stage}"
        )
    endforeach()
    # 完整冷场景实测1183.60秒；仅构建准备留约26%余量，不改变业务或发现期限。
    set_tests_properties(
        ProjectIntegration.PluginTestOwnership.Engine
        PROPERTIES
            TIMEOUT
                1500
    )
endif()
