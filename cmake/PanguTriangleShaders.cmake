include_guard(GLOBAL)

function(_pangu_shader_platform output)
    if(WIN32)
        set(platform DIRECT3D12)
    elseif(ANDROID)
        set(platform ANDROID_VULKAN)
    elseif(LINUX)
        set(platform VULKAN)
    elseif(IOS)
        set(platform IOS)
    elseif(APPLE)
        set(platform MACOS)
    else()
        message(FATAL_ERROR "Forge shaders have no target platform for ${CMAKE_SYSTEM_NAME}")
    endif()
    set("${output}" "${platform}" PARENT_SCOPE)
endfunction()

function(pangu_add_triangle_shaders)
    cmake_parse_arguments(
        PARSE_ARGV 0
        arg
        "MESH_TRANSFORM_SHADERS;RETAINED_SCENE_SHADERS;OVERLAY_SHADERS"
        "TARGET;BUILD_ROOT;DEPLOY_DIRECTORY;PROJECT_SOURCE"
        ""
    )
    if(NOT arg_TARGET OR NOT arg_BUILD_ROOT OR arg_UNPARSED_ARGUMENTS OR arg_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "pangu_add_triangle_shaders requires TARGET <name> BUILD_ROOT <directory>")
    endif()

    cmake_path(GET CMAKE_CURRENT_FUNCTION_LIST_DIR PARENT_PATH engineSource)
    set(shaderSource "${engineSource}/Shaders/FSL")
    set(forgeCommon "${engineSource}/Source/ThirdParty/TheForge/Repo/Common_3")
    set(fslDirectory "${forgeCommon}/Tools/ForgeShadingLanguage")
    if(NOT EXISTS "${fslDirectory}/fsl.py")
        message(FATAL_ERROR "Forge FSL is missing. Initialize the pinned TheForge submodule to build ${arg_TARGET}.")
    endif()

    set(shaderNames
        Graph.vert
        Graph.frag
    )
    _pangu_shader_platform(shaderPlatform)
    if(WIN32)
        set(compilerName dxc.exe)
        set(compilerEnvironment FSL_COMPILER_DXC)
        set(compilerHint "${forgeCommon}/Graphics/ThirdParty/OpenSource/DirectXShaderCompiler/bin/x64")
        set(derivativeExtension dxil)
        list(APPEND shaderNames default.rootsig)
    elseif(ANDROID OR LINUX)
        # FSL 按 Python 所在宿主决定 glslang 的文件名和环境变量。
        if(CMAKE_HOST_LINUX)
            set(compilerName glslangValidator)
            set(compilerEnvironment FSL_COMPILER_LINUX_VK)
            set(compilerHint "${forgeCommon}/Graphics/ThirdParty/OpenSource/VulkanSDK/bin/Linux")
        else()
            set(compilerName glslangValidator.exe)
            set(compilerEnvironment FSL_COMPILER_VK)
            if(CMAKE_HOST_WIN32)
                set(compilerHint "${forgeCommon}/Graphics/ThirdParty/OpenSource/VulkanSDK/bin/Win32")
            endif()
        endif()
        set(derivativeExtension spv)
    elseif(APPLE)
        if(IOS)
            set(metalSdk iphoneos)
        else()
            set(metalSdk macosx)
        endif()
        set(shaderNames
            Graph.vert.metal
            Graph.frag.metal
        )
        set(derivativeExtension air)
    else()
        message(FATAL_ERROR "Forge triangle shaders have no target platform for ${CMAKE_SYSTEM_NAME}")
    endif()

    set(shaderList "${shaderSource}/shaders.list")
    set(extraInputs)
    if(arg_MESH_TRANSFORM_SHADERS)
        set(shaderList "${shaderSource}/mesh-transform.list")
        list(
            APPEND extraInputs
            "${shaderSource}/MeshTransform.vert.fsl"
            "${shaderSource}/MeshTransform.srt.h"
        )
        if(APPLE)
            list(APPEND shaderNames MeshTransform.vert.metal)
        else()
            list(APPEND shaderNames MeshTransform.vert)
        endif()
    endif()
    if(arg_RETAINED_SCENE_SHADERS)
        if(arg_MESH_TRANSFORM_SHADERS OR EXISTS "${arg_PROJECT_SOURCE}/shaders.list"
            OR EXISTS "${arg_PROJECT_SOURCE}/Graph.vert.fsl" OR EXISTS "${arg_PROJECT_SOURCE}/Graph.frag.fsl")
            set(legacyShaderNames ${shaderNames})
            cmake_path(GET shaderList FILENAME legacyListName)
            set(legacyList "${shaderList}")
            if(EXISTS "${arg_PROJECT_SOURCE}/${legacyListName}")
                set(legacyList "${arg_PROJECT_SOURCE}/${legacyListName}")
            endif()
        endif()
        set(tvbSource "${shaderSource}/TVB2")
        set(tvbExample "${forgeCommon}/../Examples_3/Visibility_Buffer2/src/Shaders/FSL")
        set(shaderList "${arg_PROJECT_SOURCE}/retained-scene.list")
        set(shaderNames TVBClear.comp TVBBins.comp TVBFilter.comp TVBRaster.comp TVBFullscreen.vert TVBDepth.frag TVBShade.frag)
        if(WIN32)
            list(APPEND shaderNames default.rootsig compute.rootsig)
        elseif(APPLE)
            list(TRANSFORM shaderNames APPEND ".metal")
        endif()
        list(APPEND shaderNames ${legacyShaderNames})
        list(REMOVE_DUPLICATES shaderNames)
        file(GLOB tvbInputs CONFIGURE_DEPENDS "${tvbSource}/*.fsl" "${tvbSource}/*.h")
        list(APPEND extraInputs ${tvbInputs} "${tvbSource}/shaders.list"
            "${tvbExample}/VisibilityBufferShade.vert.fsl" "${tvbExample}/TriangleBinning.h.fsl"
            "${forgeCommon}/Renderer/VisibilityBuffer2/Shaders/FSL/VisibilityBufferStructs.h.fsl")
    endif()
    if(arg_OVERLAY_SHADERS)
        if(
            NOT (WIN32 OR LINUX OR (APPLE AND NOT IOS))
            OR arg_PROJECT_SOURCE
            OR arg_MESH_TRANSFORM_SHADERS
            OR arg_RETAINED_SCENE_SHADERS
        )
            message(FATAL_ERROR "OVERLAY_SHADERS requires a separate shader target on Windows, Linux or macOS")
        endif()
        set(editorSource "${shaderSource}/Editor")
        set(shaderList "${editorSource}/shaders.list")
        set(shaderNames Overlay.vert Overlay.frag)
        if(WIN32)
            list(APPEND shaderNames default.rootsig)
        elseif(APPLE AND NOT IOS)
            list(TRANSFORM shaderNames APPEND ".metal")
        endif()
        list(APPEND extraInputs "${editorSource}/Overlay.vert.fsl" "${editorSource}/Overlay.frag.fsl"
            "${editorSource}/Overlay.srt.h")
    endif()
    if(APPLE)
        find_program(xcrun NAMES xcrun NO_CMAKE_FIND_ROOT_PATH NO_CACHE)
        if(xcrun)
            execute_process(
                COMMAND
                    "${xcrun}" --sdk "${metalSdk}" --find metal
                RESULT_VARIABLE metalResult
                OUTPUT_VARIABLE compilerExecutable
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET
            )
        endif()
        if(NOT xcrun OR NOT metalResult STREQUAL "0" OR NOT EXISTS "${compilerExecutable}")
            set(diagnostic "Forge FSL ${shaderPlatform} requires the host compiler: xcrun --sdk ${metalSdk} metal")
            if(arg_PROJECT_SOURCE OR (APPLE AND NOT IOS))
                # 原生链接可独立验收；显式请求字节码时仍报告缺失的 SDK 工具。
                add_custom_target(
                    "${arg_TARGET}"
                    COMMAND
                        "${CMAKE_COMMAND}" -E echo "${diagnostic}"
                    COMMAND
                        "${CMAKE_COMMAND}" -E false
                    VERBATIM
                )
                set_property(
                    TARGET
                        "${arg_TARGET}"
                    PROPERTY
                        PANGU_SHADER_FILES
                            ""
                )
                message(STATUS "${arg_TARGET}: ${diagnostic}; native build continues without bytecode")
                return()
            endif()
            message(FATAL_ERROR "${diagnostic}")
        endif()
        set(compilerDependencies
            "${xcrun}"
            "${compilerExecutable}"
        )
        cmake_path(GET xcrun PARENT_PATH xcrunDirectory)
        set(fslEnvironment
            --modify
            "PATH=path_list_prepend:${xcrunDirectory}"
        )
    else()
        set(PANGU_FSL_COMPILER_DIRECTORY "" CACHE PATH "Host compiler directory for Forge FSL DXC or glslang")
        if(PANGU_FSL_COMPILER_DIRECTORY)
            set(compilerHint "${PANGU_FSL_COMPILER_DIRECTORY}")
        endif()
        find_program(
            compilerExecutable
            NAMES
                "${compilerName}"
            PATHS
                "${compilerHint}"
            NO_DEFAULT_PATH
            NO_CMAKE_FIND_ROOT_PATH
            NO_CACHE
        )
        if(NOT compilerExecutable AND NOT PANGU_FSL_COMPILER_DIRECTORY)
            find_program(compilerExecutable NAMES "${compilerName}" NO_CMAKE_FIND_ROOT_PATH NO_CACHE)
        endif()
        if(NOT compilerExecutable)
            message(
                FATAL_ERROR
                "Forge FSL ${shaderPlatform} cannot find the host compiler ${compilerName}. "
                "Set PANGU_FSL_COMPILER_DIRECTORY to the directory containing it."
            )
        endif()
        cmake_path(GET compilerExecutable PARENT_PATH compilerDirectory)
        set(fslEnvironment "${compilerEnvironment}=${compilerDirectory}")
        if(compilerEnvironment STREQUAL "FSL_COMPILER_LINUX_VK")
            # FSL 只有在 FSL_COMPILER_VK 已设置时才保留显式 Linux 路径。
            list(APPEND fslEnvironment "FSL_COMPILER_VK=${compilerDirectory}")
        endif()
        set(compilerDependencies "${compilerExecutable}")
        if(shaderPlatform STREQUAL "DIRECT3D12")
            foreach(library IN ITEMS dxcompiler.dll dxil.dll)
                if(EXISTS "${compilerDirectory}/${library}")
                    list(APPEND compilerDependencies "${compilerDirectory}/${library}")
                endif()
            endforeach()
        endif()
    endif()

    # 正式构建仅支持单配置 Ninja，FSL 自行在生成目录内区分目标平台。
    set(workDirectory "${arg_BUILD_ROOT}/Generated/TriangleShaders/${arg_TARGET}/${CMAKE_BUILD_TYPE}")
    if(arg_OVERLAY_SHADERS AND APPLE AND NOT IOS)
        # 独立保存每个构建图的 Overlay 输入，允许增量验收只修改本图的 SRT。
        set(effectiveSource "${workDirectory}/Inputs")
        foreach(input IN ITEMS Overlay.vert.fsl Overlay.frag.fsl Overlay.srt.h)
            configure_file("${editorSource}/${input}" "${effectiveSource}/${input}" COPYONLY)
            list(APPEND extraInputs "${effectiveSource}/${input}")
        endforeach()
        configure_file("${shaderList}" "${effectiveSource}/upstream.list" COPYONLY)
        file(READ "${effectiveSource}/upstream.list" listContent)
        string(
            REPLACE "../../../Source/ThirdParty/TheForge/Repo/Common_3/"
            "${forgeCommon}/"
            listContent
            "${listContent}"
        )
        set(shaderList "${effectiveSource}/shaders.list")
        file(CONFIGURE OUTPUT "${shaderList}" CONTENT "${listContent}" @ONLY)
    elseif(arg_PROJECT_SOURCE)
        set(effectiveSource "${workDirectory}/Inputs")
        file(MAKE_DIRECTORY "${effectiveSource}")
        set(shaderInputs
            Graph.vert.fsl
            Graph.frag.fsl
        )
        if(arg_MESH_TRANSFORM_SHADERS)
            list(
                APPEND shaderInputs
                MeshTransform.vert.fsl
                MeshTransform.srt.h
            )
        endif()
        foreach(input IN LISTS shaderInputs)
            set(inputFile "${shaderSource}/${input}")
            if(EXISTS "${arg_PROJECT_SOURCE}/${input}")
                set(inputFile "${arg_PROJECT_SOURCE}/${input}")
            endif()
            configure_file("${inputFile}" "${effectiveSource}/${input}" COPYONLY)
            list(APPEND extraInputs "${effectiveSource}/${input}")
        endforeach()
        cmake_path(GET shaderList FILENAME listName)
        if(EXISTS "${arg_PROJECT_SOURCE}/${listName}")
            set(shaderList "${arg_PROJECT_SOURCE}/${listName}")
        endif()
        configure_file("${shaderList}" "${effectiveSource}/upstream.list" COPYONLY)
        file(READ "${effectiveSource}/upstream.list" listContent)
        string(
            REPLACE "../../Source/ThirdParty/TheForge/Repo/Common_3/"
            "${forgeCommon}/"
            listContent
            "${listContent}"
        )
        string(
            REPLACE "@FORGE_COMMON@/"
            "${forgeCommon}/"
            listContent
            "${listContent}"
        )
        if(arg_RETAINED_SCENE_SHADERS)
            configure_file("${tvbSource}/shaders.list" "${effectiveSource}/tvb.list" COPYONLY)
            file(READ "${effectiveSource}/tvb.list" engineStages)
            if(legacyList)
                configure_file("${legacyList}" "${effectiveSource}/legacy.list" COPYONLY)
                file(READ "${effectiveSource}/legacy.list" legacyStages)
                string(REPLACE "../../Source/ThirdParty/TheForge/Repo/Common_3/" "${forgeCommon}/" legacyStages "${legacyStages}")
                # 两套 stage 共用默认图形根签名，TVB 独有的计算根签名与 ATOMICS_64 仍位于后半段。
                string(REPLACE "#include \"@FORGE_COMMON@/Graphics/FSL/defaults.h\"" "" engineStages "${engineStages}")
                string(REPLACE "#rootsig default.rootsig\n#end" "" engineStages "${engineStages}")
                string(PREPEND listContent "${legacyStages}\n")
            endif()
            string(REPLACE "#include \"@PANGU_TVB2@/shaders.list\"" "${engineStages}" listContent "${listContent}")
            string(REPLACE "@PANGU_TVB2@" "${tvbSource}" listContent "${listContent}")
            string(REPLACE "@FORGE_COMMON@" "${forgeCommon}" listContent "${listContent}")
            string(REPLACE "@TVB_EXAMPLE@" "${tvbExample}" listContent "${listContent}")
        endif()
        set(shaderList "${effectiveSource}/shaders.list")
        file(CONFIGURE OUTPUT "${shaderList}" CONTENT "${listContent}" @ONLY)
    endif()
    set(preprocessorLink)
    if(CMAKE_HOST_WIN32)
        set(preprocessor "${forgeCommon}/Utilities/ThirdParty/OpenSource/mcpp/bin/mcpp.exe")
        set(preprocessorName mcpp.exe)
    else()
        set(preprocessorName cc)
        find_program(preprocessor NAMES "${preprocessorName}" NO_CMAKE_FIND_ROOT_PATH NO_CACHE)
        if(preprocessor)
            cmake_path(GET preprocessor PARENT_PATH preprocessorDirectory)
        elseif(NOT CMAKE_CROSSCOMPILING)
            # FSL 固定调用 cc，纯 Clang 宿主可在隔离的 BuildRoot 中提供此名称。
            set(preprocessor "${CMAKE_C_COMPILER}")
            set(preprocessorDirectory "${workDirectory}/HostTools")
            set(preprocessorLink "${preprocessorDirectory}/${preprocessorName}")
            add_custom_command(
                OUTPUT
                    "${preprocessorLink}"
                COMMAND
                    "${CMAKE_COMMAND}" -E make_directory "${preprocessorDirectory}"
                COMMAND
                    "${CMAKE_COMMAND}" -E create_symlink "${preprocessor}" "${preprocessorLink}"
                DEPENDS
                    "${preprocessor}"
                VERBATIM
            )
        endif()
        list(
            APPEND fslEnvironment
            --modify
            "PATH=path_list_prepend:${preprocessorDirectory}"
        )
    endif()
    if(NOT EXISTS "${preprocessor}")
        message(FATAL_ERROR "Forge FSL ${shaderPlatform} cannot find the host C preprocessor ${preprocessorName}")
    endif()
    find_package(Python3 3 COMPONENTS Interpreter QUIET)
    if(NOT Python3_Interpreter_FOUND)
        message(FATAL_ERROR "Forge FSL ${shaderPlatform} requires a host Python 3 interpreter")
    endif()

    set(binaryDirectory "${workDirectory}/CompiledShaders")
    set(platformBinaries "${binaryDirectory}/${shaderPlatform}")
    set(platformSources "${workDirectory}/Source/${shaderPlatform}")
    set(outputs)
    set(generatedSources)
    set(looseDerivatives)
    foreach(shaderName IN LISTS shaderNames)
        list(APPEND outputs "${platformBinaries}/${shaderName}")
        list(APPEND generatedSources "${platformSources}/${shaderName}")
        list(APPEND looseDerivatives "${platformBinaries}/${shaderName}_0.${derivativeExtension}")
    endforeach()
    # 固定版工具的 Python 模块、生成器头和根签名头共同决定字节码。
    file(
        GLOB fslInputs
        CONFIGURE_DEPENDS
        "${fslDirectory}/*.py"
        "${fslDirectory}/generators/*.py"
        "${fslDirectory}/includes/*.h"
        "${forgeCommon}/Graphics/FSL/*.h"
    )
    add_custom_command(
        OUTPUT
            ${outputs}
        BYPRODUCTS
            ${generatedSources}
        COMMAND
            "${CMAKE_COMMAND}" -E env ${fslEnvironment} "${Python3_EXECUTABLE}" -B "${fslDirectory}/fsl.py" --compile
            --mp 0 --language "${shaderPlatform}" --destination "${workDirectory}/Source" --binaryDestination
            "${binaryDirectory}" "${shaderList}"
        # Forge 已将载荷写入容器，部署目录只保留加载器所需文件。
        COMMAND
            "${CMAKE_COMMAND}" -E rm -f ${looseDerivatives}
        DEPENDS
            "${shaderSource}/shaders.list"
            "${shaderList}"
            ${extraInputs}
            "${shaderSource}/Graph.vert.fsl"
            "${shaderSource}/Graph.frag.fsl"
            ${fslInputs}
            ${compilerDependencies}
            "${preprocessor}"
            ${preprocessorLink}
            "${Python3_EXECUTABLE}"
        COMMENT "Compiling Forge triangle shaders for ${shaderPlatform}"
        VERBATIM
    )
    add_custom_target("${arg_TARGET}" DEPENDS ${outputs})
    set_property(
        TARGET
            "${arg_TARGET}"
        PROPERTY
            PANGU_SHADER_BINARIES
                "${outputs}"
    )
    set(platformFiles ${shaderNames})
    list(TRANSFORM platformFiles PREPEND "${shaderPlatform}/")
    set_property(
        TARGET
            "${arg_TARGET}"
        PROPERTY
            PANGU_SHADER_FILES
                "${platformFiles}"
    )
    if(arg_DEPLOY_DIRECTORY)
        set(deployDirectory "${arg_DEPLOY_DIRECTORY}/${shaderPlatform}")
        cmake_path(ABSOLUTE_PATH deployDirectory BASE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" NORMALIZE)
        set(deployKey "${deployDirectory}")
        if(CMAKE_HOST_WIN32)
            string(TOLOWER "${deployKey}" deployKey)
        endif()
        foreach(shaderName IN LISTS shaderNames)
            string(SHA256 fileKey "${deployKey}/${shaderName}")
            set(producer "PanguShaderDeployment_${fileKey}")
            if(NOT TARGET "${producer}")
                set(deployed "${deployDirectory}/${shaderName}")
                set(compiled "${platformBinaries}/${shaderName}")
                add_custom_command(
                    OUTPUT
                        "${deployed}"
                    COMMAND
                        "${CMAKE_COMMAND}" -E make_directory "${deployDirectory}"
                    COMMAND
                        "${CMAKE_COMMAND}" -E copy "${compiled}" "${deployed}"
                    DEPENDS
                        "${compiled}"
                    VERBATIM
                )
                add_custom_target("${producer}" DEPENDS "${deployed}")
            endif()
            add_dependencies("${arg_TARGET}" "${producer}")
        endforeach()
    endif()
endfunction()

# 旧的逐文件 copy 还没有归属标记。只接管 Ninja 确认曾发布且内容仍匹配编译输出的副本。
function(_pangu_import_shader_copies projectTarget backend destination ownedDirectory)
    set(log "${CMAKE_BINARY_DIR}/.ninja_log")
    if(IS_DIRECTORY "${ownedDirectory}" OR NOT EXISTS "${log}")
        return()
    endif()
    set(compiled
        "${PANGU_PROJECT_OWNER_BUILD}/Generated/TriangleShaders/${projectTarget}_Shaders/${CMAKE_BUILD_TYPE}/CompiledShaders/${backend}"
    )
    if(NOT IS_DIRECTORY "${compiled}" OR NOT IS_DIRECTORY "${destination}" OR IS_SYMLINK "${destination}")
        return()
    endif()
    file(STRINGS "${log}" records REGEX "CompiledShaders")
    foreach(record IN LISTS records)
        if(NOT record MATCHES "\t([^\t]+)\t[0-9a-f]+$")
            continue()
        endif()
        set(copy "${CMAKE_MATCH_1}")
        cmake_path(ABSOLUTE_PATH copy BASE_DIRECTORY "${CMAKE_BINARY_DIR}" NORMALIZE)
        cmake_path(GET copy PARENT_PATH parent)
        cmake_path(GET copy FILENAME name)
        if(
            NOT parent
                STREQUAL
                destination
            OR NOT name
                MATCHES
                "^(Graph[.](vert|frag)|MeshTransform[.]vert)([.]metal)?$|^default[.]rootsig$"
        )
            continue()
        endif()
        if(
            EXISTS
                "${copy}"
            AND NOT IS_SYMLINK
                "${copy}"
            AND NOT IS_DIRECTORY
                "${copy}"
            AND EXISTS
                "${compiled}/${name}"
        )
            file(SHA256 "${copy}" copyHash)
            file(SHA256 "${compiled}/${name}" sourceHash)
            if(copyHash STREQUAL sourceHash)
                file(MAKE_DIRECTORY "${ownedDirectory}")
                file(WRITE "${ownedDirectory}/${name}" "${copyHash}\n${copy}")
            endif()
        endif()
    endforeach()
endfunction()

# 与运行库部署共用内容哈希和路径归属。空集也发布，从上一次成功的部署移除本项目仍拥有的文件。
function(pangu_stage_project_shaders projectTarget root)
    _pangu_shader_platform(backend)
    set(destination "${root}/${backend}")
    set(directory "${PANGU_PROJECT_OWNER_BUILD}/Generated/ShaderDeployment/${backend}")
    set(script "${directory}/Stage.cmake")
    set(stamp "${directory}/Stage.stamp")
    set(depfile "${stamp}.d")
    set(ownedDirectory "${directory}/Owned")
    set(guard "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageProjectShaders.cmake")
    include("${guard}")
    # Ninja 自动重配也必须沿用第一次配置绑定的物理目录。
    string(SHA256 ownerKey "${PANGU_PROJECT_OWNER_BUILD}")
    set(ownerCache "PANGU_PROJECT_SHADER_OWNER_${ownerKey}")
    if(NOT DEFINED CACHE{${ownerCache}})
        file(REAL_PATH "${PANGU_PROJECT_OWNER_BUILD}" physicalOwner)
        set("${ownerCache}" "${physicalOwner}" CACHE INTERNAL "Configured project shader owner")
    endif()
    set(physicalOwner "$CACHE{${ownerCache}}")
    _pangu_require_shader_directory("${PANGU_PROJECT_OWNER_BUILD}" "${physicalOwner}" "${destination}")
    _pangu_require_shader_directory("${PANGU_PROJECT_OWNER_BUILD}" "${physicalOwner}" "${ownedDirectory}")
    _pangu_import_shader_copies("${projectTarget}" "${backend}" "${destination}" "${ownedDirectory}")
    set(files)
    set(graphicsFiles "")
    set(agilityFiles "")
    if(TARGET "${projectTarget}_Shaders")
        get_property(files TARGET "${projectTarget}_Shaders" PROPERTY PANGU_SHADER_BINARIES)
    endif()
    if(TARGET "${projectTarget}_OverlayShaders")
        get_property(overlayFiles TARGET "${projectTarget}_OverlayShaders" PROPERTY PANGU_SHADER_BINARIES)
        # 场景和 UI 共用默认根签名。现有项目着色器提供该文件时只发布其副本。
        if(files MATCHES "/default[.]rootsig(;|$)")
            list(FILTER overlayFiles EXCLUDE REGEX "/default[.]rootsig$")
        endif()
        list(APPEND files ${overlayFiles})
    endif()
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageRuntimeFiles.cmake.in" "${script}" @ONLY)
    if(PANGU_PROJECT_CONSUMER)
        set_property(GLOBAL APPEND PROPERTY PANGU_PROJECT_CLEAN_SCRIPTS "${script}")
    endif()
    add_custom_command(
        OUTPUT
            "${stamp}"
        COMMAND
            "${CMAKE_COMMAND}" "-Downer=${PANGU_PROJECT_OWNER_BUILD}" "-DphysicalOwner=${physicalOwner}"
            "-Ddestination=${destination}" "-Drecipe=${script}" -P "${guard}"
        COMMAND
            "${CMAKE_COMMAND}" -E touch "${stamp}"
        DEPENDS
            "${script}"
            "${guard}"
            ${files}
        DEPFILE "${depfile}"
        VERBATIM
    )
    add_custom_target("${projectTarget}_StageShaders" DEPENDS "${stamp}")
    set(shaderFiles)
    foreach(file IN LISTS files)
        cmake_path(GET file FILENAME name)
        list(APPEND shaderFiles "${backend}/${name}")
    endforeach()
    set_property(
        TARGET
            "${projectTarget}_StageShaders"
        PROPERTY
            PANGU_SHADER_FILES
                "${shaderFiles}"
    )
    add_dependencies("${projectTarget}" "${projectTarget}_StageShaders")
endfunction()
