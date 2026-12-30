cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguRendererTests requires Clang; found '${CMAKE_CXX_COMPILER_ID}'.")
endif()

if(APPLE AND NOT IOS)
    _pangu_enable_apple_graphics_languages()
endif()
pangu_require_graphics_renderer()
if(WIN32)
    pangu_require_game_application()
endif()

include("${PROJECT_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
pangu_require_googletest(RTTI ON)

add_executable(PanguRendererTests SessionTests.cpp RenderSceneTests.cpp SceneDrawDataTests.cpp SceneTransferTests.cpp
                                  SceneSourceTests.cpp ForgeFileLoadTests.cpp)
target_include_directories(PanguRendererTests PRIVATE "${PROJECT_SOURCE_DIR}/Source/ThirdParty/TheForge")
if(WIN32 OR LINUX OR (APPLE AND NOT IOS))
    target_sources(PanguRendererTests PRIVATE OverlayUploadTests.cpp)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(
        PanguRendererTests
        PRIVATE
            SurfacePresentQueueTests.cpp
            VulkanOverlayPresentTests.cpp
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Renderer/Private/Backends/ForgeOverlay.cpp"
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Renderer/Private/Backends/ForgeOverlayVulkan.cpp"
    )
    target_include_directories(
        PanguRendererTests
        PRIVATE
            "${PROJECT_SOURCE_DIR}/Shaders/FSL"
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Private/Desktop"
    )
    target_link_libraries(PanguRendererTests PRIVATE ThirdParty::TheForge)
    # 测试使用真实 ForgeOverlay 方法，把原生销毁调用重定向到生命周期探针。
    # C++ 符号对应当前 Linux ABI 下的 Forge removeResource(Texture*) 重载。
    target_link_options(
        PanguRendererTests
        PRIVATE
            "LINKER:--wrap=removeDescriptorSet"
            "LINKER:--wrap=_Z14removeResourceP7Texture"
            "LINKER:--wrap=removeSwapChain"
            "LINKER:--wrap=exitSemaphore"
    )
endif()
if(APPLE AND NOT IOS)
    set(rendererBackendSourceDir "${PROJECT_SOURCE_DIR}/Source/Runtime/Renderer/Private/Backends")
    target_sources(
        PanguRendererTests
        PRIVATE
            MacWindowPixelTests.cpp
            MetalOverlayTests.mm
            "${rendererBackendSourceDir}/ForgeOverlay.cpp"
            "${rendererBackendSourceDir}/ForgeOverlayMetal.mm"
    )
    set_source_files_properties(
        "${rendererBackendSourceDir}/ForgeOverlay.cpp"
        PROPERTIES
            LANGUAGE
                OBJCXX
    )
    set_target_properties(
        PanguRendererTests
        PROPERTIES
            OBJCXX_STANDARD
                23
            OBJCXX_STANDARD_REQUIRED
                ON
            OBJCXX_EXTENSIONS
                OFF
    )
    target_compile_options(PanguRendererTests PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
    target_include_directories(PanguRendererTests PRIVATE "${PROJECT_SOURCE_DIR}/Shaders/FSL")
    target_link_libraries(
        PanguRendererTests
        PRIVATE
            ThirdParty::TheForge
            "-framework CoreGraphics"
    )
endif()
set(rendererTestTargets PanguRendererTests)
if(WIN32)
    add_executable(PanguRendererHostTests HostTests.cpp)
    target_compile_definitions(PanguRendererHostTests PRIVATE
        PANGU_TEST_SCENE_TEXTURE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/Fixtures/SceneTexture"
    )
    list(APPEND rendererTestTargets PanguRendererHostTests)
    target_sources(PanguRendererTests PRIVATE ForgeTimestampPoolTests.cpp GraphicsApplicationTests.cpp RenderWorldFixture.h)
    target_include_directories(
        PanguRendererTests
        PRIVATE
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Private"
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Public"
    )
    target_link_libraries(
        PanguRendererTests
        PRIVATE
            Pangu::EngineHost
            Pangu::Application
            ThirdParty::TheForge
    )
    target_link_libraries(
        PanguRendererHostTests
        PRIVATE
            Pangu::EngineHost
            user32
    )
endif()
set_target_properties(
    ${rendererTestTargets}
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${CMAKE_CURRENT_BINARY_DIR}/Bin"
)
foreach(testTarget IN LISTS rendererTestTargets)
    target_include_directories("${testTarget}" PRIVATE "${PROJECT_SOURCE_DIR}/Source/Runtime/Renderer/Private")
    target_link_libraries(
        "${testTarget}"
        PRIVATE
            PanguBuildOptions
            Pangu::Renderer
            ThirdParty::GoogleTestMain
    )
    if(WIN32)
        target_compile_definitions(
            "${testTarget}"
            PRIVATE
                NOMINMAX
                WIN32_LEAN_AND_MEAN
        )
        _pangu_stage_win32_graphics_runtime("${testTarget}")
    elseif(APPLE AND NOT IOS)
        _pangu_set_graphics_runtime_files("${testTarget}" PANGU_METAL_RUNTIME_FILES)
    endif()
    pangu_stage_host_runtime(TARGET "${testTarget}")
endforeach()
pangu_register_gtest(
    TARGET PanguRendererTests
    AREA renderer
    BOUNDARY unit
    TIER fast
    TYPES
        contract
        regression
)

if((WIN32 OR LINUX OR (APPLE AND NOT IOS)) AND PANGU_BUILD_TRIANGLE_SHADER_CHECK)
    include("${PROJECT_SOURCE_DIR}/cmake/PanguTriangleShaders.cmake")
    pangu_add_triangle_shaders(TARGET PanguOverlayShaderCheck BUILD_ROOT "${CMAKE_BINARY_DIR}" OVERLAY_SHADERS)
endif()
if(APPLE AND NOT IOS AND PANGU_BUILD_TRIANGLE_SHADER_CHECK)
    _pangu_prepare_test_directory(overlayTestRoot "${PANGU_TEST_ARTIFACT_ROOT}" Renderer.OverlayShaders)
    pangu_register_test(
        NAME Renderer.OverlayShaders
        COMMAND
            "${CMAKE_COMMAND}"
            "-DengineSource=${PROJECT_SOURCE_DIR}"
            "-DtestRoot=${overlayTestRoot}"
            "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
            "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            -P
            "${CMAKE_CURRENT_SOURCE_DIR}/Acceptance/CheckOverlayShaders.cmake"
        BOUNDARY integration
        AREA renderer
        TIER full
        TYPES contract regression
        BUILD_TARGETS PanguOverlayShaderCheck
        REQUIRES subprocess nested-build
        PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
        TIMEOUT 900
    )
endif()

if(WIN32)
    pangu_register_gtest(
        TARGET PanguRendererHostTests
        AREA renderer
        BOUNDARY integration
        TIER full
        TYPES
            contract
            regression
        REQUIRES
            gpu
            window
    )
endif()

if(LINUX AND PANGU_LINK_MODE STREQUAL "Modular")
    pangu_register_test(
        NAME Renderer.VulkanAdapterSymbols
        COMMAND
            "${CMAKE_COMMAND}"
            "-DllvmNm:FILEPATH=${CMAKE_NM}"
            "-DrendererModule:FILEPATH=$<TARGET_FILE:PanguRenderer>"
            -P
            "${CMAKE_CURRENT_SOURCE_DIR}/Acceptance/CheckVulkanSymbols.cmake"
        BOUNDARY integration
        AREA renderer
        TIER fast
        BUILD_TARGETS
            PanguRenderer
        TYPES
            contract
            regression
        REQUIRES
            subprocess
    )
endif()

if(APPLE AND NOT IOS AND PANGU_LINK_MODE STREQUAL "Modular")
    pangu_register_test(
        NAME Renderer.MetalAdapterSymbols
        COMMAND
            "${CMAKE_COMMAND}"
            "-DrendererModule:FILEPATH=$<TARGET_FILE:PanguRenderer>"
            -P
            "${CMAKE_CURRENT_SOURCE_DIR}/Acceptance/CheckMetalSymbols.cmake"
        BOUNDARY integration
        AREA renderer
        TIER fast
        BUILD_TARGETS
            PanguRenderer
        TYPES
            contract
            regression
        REQUIRES
            subprocess
    )
endif()

if(APPLE AND NOT IOS)
    foreach(linkFixture IN ITEMS Triangle IndexedMesh MeshTransform RetainedScene)
        pangu_register_test(
            NAME Renderer.${linkFixture}Link
            COMMAND
                "${CMAKE_COMMAND}"
                "-DPANGU_ENGINE_SOURCE_DIR:PATH=${PROJECT_SOURCE_DIR}"
                "-DPANGU_TEST_ROOT:PATH=${PANGU_TEST_ARTIFACT_ROOT}/Renderer.${linkFixture}Link"
                "-DlinkFixture:STRING=${linkFixture}"
                "-DPANGU_TEST_BUILD_JOBS:STRING=${PANGU_TEST_BUILD_JOBS}"
                "-DPANGU_RENDERER_TEST_BUILD_TYPE:STRING=${CMAKE_BUILD_TYPE}"
                "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE:BOOL=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
                "-DPANGU_LINK_MODE:STRING=${PANGU_LINK_MODE}"
                "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${CMAKE_TOOLCHAIN_FILE}"
                "-DCMAKE_C_COMPILER:FILEPATH=${CMAKE_C_COMPILER}"
                "-DCMAKE_CXX_COMPILER:FILEPATH=${CMAKE_CXX_COMPILER}"
                "-DllvmNm:FILEPATH=${CMAKE_NM}"
                -P
                "${CMAKE_CURRENT_SOURCE_DIR}/Acceptance/CheckTriangleLink.cmake"
            BOUNDARY integration
            AREA renderer
            TIER full
            TYPES
                contract
                regression
            REQUIRES
                subprocess
                nested-build
            PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
            TIMEOUT 900
        )
    endforeach()
endif()

if(WIN32 OR LINUX OR (APPLE AND NOT IOS))
    pangu_register_test(
        NAME Renderer.SceneAssetDeployment
        COMMAND "${CMAKE_COMMAND}"
            "-DengineSource=${PROJECT_SOURCE_DIR}"
            "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/Renderer.SceneAssetDeployment"
            "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/Acceptance/SceneAssetDeployment.cmake"
        BOUNDARY integration
        AREA renderer
        TIER full
        TYPES contract regression
        REQUIRES subprocess nested-build
        PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
        TIMEOUT 1800
    )
    pangu_register_test(
        NAME Renderer.ConvertAssets
        COMMAND
            "${CMAKE_COMMAND}"
            "-DengineSource=${PROJECT_SOURCE_DIR}"
            "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/Renderer.ConvertAssets"
            -P
            "${CMAKE_CURRENT_SOURCE_DIR}/Acceptance/ConvertAssets.cmake"
        BOUNDARY integration
        AREA renderer
        TIER full
        TYPES contract regression
        REQUIRES subprocess nested-build
        PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
        TIMEOUT 1800
    )
    set(observerArgs)
    if(APPLE AND NOT IOS)
        add_executable(PanguMacWindowSampler Acceptance/SampleMacWindow.mm)
        set_target_properties(
            PanguMacWindowSampler
            PROPERTIES
                OUTPUT_NAME
                    PanguWindowSampler
                OBJCXX_STANDARD
                    23
                OBJCXX_STANDARD_REQUIRED
                    ON
        )
        target_compile_options(PanguMacWindowSampler PRIVATE -fobjc-arc)
        target_link_libraries(
            PanguMacWindowSampler
            PRIVATE
                PanguBuildOptions
                "-framework Foundation"
                "-framework CoreGraphics"
                "-framework ScreenCaptureKit"
        )
        pangu_test_build_dependencies(TIER full TARGETS PanguMacWindowSampler)
        set(observerArgs "-DPANGU_MAC_WINDOW_SAMPLER:FILEPATH=$<TARGET_FILE:PanguMacWindowSampler>")
    endif()
    set(desktopFixtures Frame)
    if((WIN32 OR LINUX) AND PANGU_BUILD_TRIANGLE_SHADER_CHECK)
        set(projectShaderTimeout 1200)
        if(LINUX)
            # 独立宿主图的冷构建及多个 Vulkan 像素用例沿用既有验收预算。
            set(projectShaderTimeout 1800)
        endif()
        _pangu_prepare_test_directory(shaderTestRoot "${PANGU_TEST_ARTIFACT_ROOT}" Renderer.ProjectShaders)
        pangu_register_test(
            NAME Renderer.ProjectShaders
            COMMAND
                "${CMAKE_COMMAND}"
                "-DPANGU_ENGINE_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
                "-DPANGU_TEST_ROOT=${shaderTestRoot}"
                "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_TEST_ARTIFACT_ROOT}"
                "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
                -P
                "${CMAKE_CURRENT_SOURCE_DIR}/Acceptance/ProjectShaders.cmake"
            BOUNDARY system
            AREA renderer
            TIER full
            TYPES
                contract
                regression
            REQUIRES
                subprocess
                nested-build
                gpu
                window
            PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
            TIMEOUT "${projectShaderTimeout}"
        )
        set_tests_properties(
            Renderer.ProjectShaders
            PROPERTIES
                RESOURCE_LOCK
                    "PanguMetaHostBuild;RendererDesktop"
        )
        pangu_register_test(
            NAME Renderer.MeshTransformShaders
            COMMAND
                "${CMAKE_COMMAND}"
                "-DengineSource=${PROJECT_SOURCE_DIR}"
                "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/Renderer.MeshTransformShaders"
                "-Dcompiler=${CMAKE_C_COMPILER}"
                -P
                "${CMAKE_CURRENT_SOURCE_DIR}/Acceptance/CheckMeshTransformShaders.cmake"
            BOUNDARY integration
            AREA renderer
            TIER full
            TYPES
                contract
            REQUIRES
                nested-build
            PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
        )
        # 单宿主项目验收覆盖两种索引场景；独立三角形夹具另验最小着色器部署。
        list(APPEND desktopFixtures Triangle)
    endif()
    foreach(fixture IN LISTS desktopFixtures)
        set(projectTarget "First${fixture}")
        pangu_register_test(
            NAME "Renderer.Desktop${fixture}"
            COMMAND
                "${CMAKE_COMMAND}"
                "-DPANGU_ENGINE_SOURCE_DIR:PATH=${PROJECT_SOURCE_DIR}"
                "-DPANGU_TEST_ROOT:PATH=${PANGU_TEST_ARTIFACT_ROOT}/Renderer.Desktop${fixture}"
                "-DPANGU_TEST_BUILD_JOBS:STRING=${PANGU_TEST_BUILD_JOBS}"
                "-DPANGU_RENDERER_TEST_TARGET:STRING=${projectTarget}"
                "-DPANGU_RENDERER_TEST_BUILD_TYPE:STRING=${CMAKE_BUILD_TYPE}"
                "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE:BOOL=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
                "-DPANGU_LINK_MODE:STRING=${PANGU_LINK_MODE}"
                "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${CMAKE_TOOLCHAIN_FILE}"
                "-DCMAKE_C_COMPILER:FILEPATH=${CMAKE_C_COMPILER}"
                "-DCMAKE_CXX_COMPILER:FILEPATH=${CMAKE_CXX_COMPILER}"
                ${observerArgs}
                -P
                "${CMAKE_CURRENT_SOURCE_DIR}/Acceptance/RunDesktop.cmake"
            BOUNDARY system
            AREA renderer
            TIER full
            TYPES
                contract
                regression
            REQUIRES
                subprocess
                nested-build
                gpu
                window
            PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
            TIMEOUT 900
        )
        set_tests_properties(
            "Renderer.Desktop${fixture}"
            PROPERTIES
                RESOURCE_LOCK
                    RendererDesktop
        )
    endforeach()
    if(APPLE AND NOT IOS)
        set_tests_properties(
            Renderer.DesktopFrame
            PROPERTIES
                SKIP_REGULAR_EXPRESSION
                    "Metal unavailable; Open failure and exit verified"
        )
    endif()

    pangu_register_test(
        NAME Renderer.Headless
        COMMAND
            "${CMAKE_COMMAND}"
            "-DPANGU_ENGINE_SOURCE_DIR:PATH=${PROJECT_SOURCE_DIR}"
            ${headlessObserverArg} "-DPANGU_TEST_ROOT:PATH=${PANGU_TEST_ARTIFACT_ROOT}/Renderer.Headless"
            "-DPANGU_TEST_BUILD_JOBS:STRING=${PANGU_TEST_BUILD_JOBS}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE:BOOL=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            "-DPANGU_LINK_MODE:STRING=${PANGU_LINK_MODE}"
            "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${CMAKE_TOOLCHAIN_FILE}"
            "-DCMAKE_C_COMPILER:FILEPATH=${CMAKE_C_COMPILER}"
            "-DCMAKE_CXX_COMPILER:FILEPATH=${CMAKE_CXX_COMPILER}"
            -P
            "${CMAKE_CURRENT_SOURCE_DIR}/Acceptance/Headless.cmake"
        BOUNDARY system
        AREA renderer
        TIER full
        TYPES
            contract
            regression
        REQUIRES
            subprocess
            nested-build
        PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
        TIMEOUT 900
    )
endif()
if(WIN32 OR LINUX OR (APPLE AND NOT IOS))
    set(originScript "${CMAKE_CURRENT_SOURCE_DIR}/../BuildSystem/ProjectIntegration/Desktop/OriginAssetTests.cmake")
    pangu_register_test(
        NAME OriginAssets.RelocatedGame
        COMMAND "${CMAKE_COMMAND}" "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}" -P "${originScript}"
        BOUNDARY system AREA renderer TIER full TYPES contract regression
        REQUIRES subprocess nested-build PROCESSORS "${PANGU_TEST_BUILD_JOBS}" TIMEOUT 5400
    )
    if(PANGU_BUILD_TRIANGLE_SHADER_CHECK)
        pangu_register_test(
            NAME OriginAssets.RefreshAndReopen
            COMMAND "${CMAKE_COMMAND}" "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
                -DverifyGraphics=ON -P "${originScript}"
            BOUNDARY system AREA renderer TIER full TYPES contract regression
            REQUIRES gpu window subprocess nested-build PROCESSORS "${PANGU_TEST_BUILD_JOBS}" TIMEOUT 5400
        )
        set_property(TEST OriginAssets.RefreshAndReopen PROPERTY RUN_SERIAL TRUE)
    endif()
endif()
if((WIN32 OR LINUX) AND PANGU_BUILD_TRIANGLE_SHADER_CHECK)
    pangu_register_test(
        NAME Renderer.ScenePresentation
        COMMAND "${CMAKE_COMMAND}"
            "-DengineSource=${PROJECT_SOURCE_DIR}" "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/Renderer.ScenePresentation"
            "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
            "-DPANGU_LINK_MODE=${PANGU_LINK_MODE}" "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/Acceptance/ScenePresentation.cmake"
        BOUNDARY system AREA renderer TIER full TYPES contract regression
        REQUIRES gpu window subprocess nested-build
        PROCESSORS "${PANGU_TEST_BUILD_JOBS}" TIMEOUT 2400
    )
    set_property(TEST Renderer.ScenePresentation PROPERTY RUN_SERIAL TRUE)
endif()
if(WIN32)
    pangu_register_test(
        NAME Renderer.AndroidPresentationCapture
        COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/PresentationCheck/PresentationCapture.Tests.ps1"
        BOUNDARY unit AREA renderer TIER fast TYPES contract regression REQUIRES subprocess
    )
endif()
