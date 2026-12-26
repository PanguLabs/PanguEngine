include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/PanguBuildTool.cmake")

function(pangu_add_render_assets projectTarget projectRoot projectJson)
    set(root "${CMAKE_CURRENT_BINARY_DIR}/${projectTarget}/CompiledAssets")
    set(state "${CMAKE_CURRENT_BINARY_DIR}/${projectTarget}/RenderAssetBuild")
    set_property(
        TARGET
            "${projectTarget}"
        PROPERTY
            PANGU_COMPILED_ASSET_ROOT
                "${root}"
    )
    set(inputs)
    set(outputs)
    set(assetDependencies)
    set(assetMap "{}")
    set(assetInitializers "")
    foreach(field IN ITEMS meshes baseColorTextures)
        string(
            JSON count
            ERROR_VARIABLE missing
            LENGTH "${projectJson}"
            assets
            "${field}"
        )
        if(missing OR count EQUAL 0)
            continue()
        endif()
        set(meshOptions)
        if(field STREQUAL "meshes")
            # 外层 Ninja 需在补丁变化时重新配置宿主工具，不能只跟踪旧可执行文件。
            set(forgeRoot "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/ThirdParty/TheForge")
            set(geometryPatch "${forgeRoot}/Patch/0004-asset-pipeline-deterministic-geometry.patch")
            file(READ "${geometryPatch}" patchText)
            string(SHA256 patchHash "${patchText}")
            set(meshOptions "-DgeometryPatchHash=${patchHash}")
            set_property(
                DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                "${geometryPatch}"
                "${forgeRoot}/Repo/Common_3/Tools/AssetPipeline/src/AssetPipeline.cpp"
                "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../BuildTools/ForgeAssetPipeline/CMakeLists.txt"
            )
        endif()
        math(EXPR last "${count}-1")
        foreach(i RANGE 0 ${last})
            string(
                JSON key
                GET "${projectJson}"
                assets
                "${field}"
                ${i}
            )
            set(source "${projectRoot}/Assets/${key}")
            if(field STREQUAL "meshes")
                cmake_path(REPLACE_EXTENSION key LAST_ONLY ".bin" OUTPUT_VARIABLE name)
                set(relative "Meshes/${name}")
                set(kind mesh)
            else()
                cmake_path(REPLACE_EXTENSION key LAST_ONLY ".tex" OUTPUT_VARIABLE name)
                set(relative "Textures/${name}")
                if(ANDROID OR IOS)
                    set(kind ktx)
                else()
                    set(kind dds)
                endif()
            endif()
            get_property(converter GLOBAL PROPERTY PANGU_FORGE_ASSET_PIPELINE_EXECUTABLE)
            if(NOT converter)
                pangu_prepare_build_tool(
                    tool
                    "${CMAKE_BINARY_DIR}"
                    ForgeAssetPipelineCmd
                )
                get_property(converter GLOBAL PROPERTY PANGU_FORGE_ASSET_PIPELINE_EXECUTABLE)
            endif()
            get_property(tool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
            get_property(assetTool GLOBAL PROPERTY PANGU_RENDER_ASSET_TOOL_EXECUTABLE)
            set(deps)
            if(kind STREQUAL "mesh")
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
                execute_process(
                    COMMAND
                        "${assetTool}" mesh "${projectRoot}/Assets" "${key}"
                    OUTPUT_VARIABLE dependencies
                    COMMAND_ERROR_IS_FATAL ANY
                )
                # 工具逐行输出依赖，行结束符前的空格属于文件名。
                string(
                    REGEX REPLACE "\r?\n"
                    ";"
                    deps
                    "${dependencies}"
                )
            endif()
            set(output "${root}/${relative}")
            string(JSON assetMap SET "${assetMap}" "${key}" "\"${relative}\"")
            string(APPEND assetInitializers "\n        {\"${key}\", \"${relative}\"},")
            set(driver "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ConvertRenderAsset.cmake")
            add_custom_command(
                OUTPUT
                    "${output}"
                COMMAND
                    "${CMAKE_COMMAND}" "-DassetRoot=${projectRoot}/Assets" "-Dkey=${key}" "-Dkind=${kind}"
                    "-Droot=${root}" "-Drelative=${relative}" "-Dstate=${state}" "-Dconverter=${converter}"
                    "-Dtool=${tool}" "-DassetTool=${assetTool}" ${meshOptions} -P "${driver}"
                DEPENDS
                    "${source}"
                    ${deps}
                    "${converter}"
                    "${tool}"
                    "${assetTool}"
                    "${driver}"
                COMMENT "Converting render asset ${key}"
                VERBATIM
            )
            list(APPEND outputs "${output}")
            list(APPEND assetDependencies "${output}")
            list(APPEND inputs "${relative}")
        endforeach()
    endforeach()
    string(JSON sceneCount ERROR_VARIABLE missing LENGTH "${projectJson}" assets scenes)
    if(NOT missing AND sceneCount GREATER 0)
        set(manifest "${ARGV3}")
        set(driver "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/CookSceneAsset.cmake")
        get_property(tool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
        math(EXPR last "${sceneCount}-1")
        foreach(i RANGE 0 ${last})
            string(JSON key GET "${projectJson}" assets scenes ${i} path)
            string(JSON member GET "${projectJson}" assets scenes ${i} member)
            set(output "${root}/${member}")
            string(SHA256 id "${member}")
            set(stamp "${state}/${id}.stamp")
            set(depfile "${state}/${id}.d")
            add_custom_command(
                # Ninja 在命令前创建输出父目录。实际 Recipe 由 depfile 追踪，
                # 固定目录的完成戳允许发布器先清退已获准迁移的旧路径。
                OUTPUT
                    "${stamp}"
                COMMAND
                    "${CMAKE_COMMAND}" "-Dtool=${tool}" "-Dmanifest=${manifest}" "-Dkey=${key}" "-Droot=${root}"
                    "-Drelative=${member}" "-Dstate=${state}" -P "${driver}"
                DEPENDS
                    "${manifest}"
                    "${tool}"
                    "${driver}"
                    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageProjectShaders.cmake"
                DEPFILE "${depfile}"
                COMMENT "Cooking scene ${key}"
                VERBATIM
            )
            string(JSON assetMap SET "${assetMap}" "${key}" "\"${member}\"")
            string(APPEND assetInitializers "\n        {\"${key}\", \"${member}\"},")
            list(APPEND outputs "${output}")
            list(APPEND assetDependencies "${stamp}")
            list(APPEND inputs "${member}")
        endforeach()
    endif()
    string(JSON inputCount ERROR_VARIABLE missing LENGTH "${projectJson}" assets inputMappings)
    if(PANGU_TARGET_KIND STREQUAL Game AND NOT missing AND inputCount GREATER 0)
        set(manifest "${ARGV3}")
        set(driver "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/CookInputAsset.cmake")
        set(inputState "${state}/Input")
        get_property(tool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
        file(REAL_PATH "${CMAKE_CURRENT_BINARY_DIR}" physicalOwner)
        set(inputArgs "-Dtool=${tool}" "-Dmanifest=${manifest}" "-Droot=${root}" "-Dstate=${inputState}"
            "-Downer=${CMAKE_CURRENT_BINARY_DIR}" "-DphysicalOwner=${physicalOwner}")
        set(inputRecipes)
        set(mappingSources)
        math(EXPR last "${inputCount}-1")
        foreach(i RANGE 0 ${last})
            string(JSON id GET "${projectJson}" assets inputMappings ${i} id)
            string(JSON key GET "${projectJson}" assets inputMappings ${i} path)
            set(member "Input/${id}.input.recipe")
            set(output "${root}/${member}")
            # 每个 Cook 仅依赖其登记，修改启动顺序或其他映射不会触及该 Recipe。
            file(CONFIGURE OUTPUT "${inputState}/${id}.source" CONTENT "@key@\n" @ONLY NEWLINE_STYLE LF)
            add_custom_command(OUTPUT "${output}"
                COMMAND "${CMAKE_COMMAND}" ${inputArgs} "-Did=${id}" "-Doutput=${output}" -P "${driver}"
                DEPENDS "${tool}" "${driver}" "${inputState}/${id}.source" "${projectRoot}/Assets/${key}"
                DEPFILE "${inputState}/${id}.d" COMMENT "Cooking input mapping ${key}" VERBATIM)
            string(JSON sourceMember ERROR_VARIABLE sameSpelling GET "${projectJson}" assets inputMappings ${i} sourceMember)
            if(sameSpelling)
                set(sourceMember "${key}")
            endif()
            list(APPEND mappingSources "${sourceMember}")
            list(APPEND inputRecipes "${output}")
            list(APPEND inputs "${member}")
        endforeach()
        set(output "${root}/Input/index.json")
        add_custom_command(OUTPUT "${output}"
            COMMAND "${CMAKE_COMMAND}" ${inputArgs} "-Doutput=${output}" -P "${driver}"
            DEPENDS ${inputRecipes} "${manifest}" "${tool}" "${driver}" COMMENT "Indexing input mappings" VERBATIM)
        list(APPEND inputs "Input/index.json")
        list(APPEND outputs ${inputRecipes} "${output}")
        list(APPEND assetDependencies ${inputRecipes} "${output}")
        set_property(TARGET "${projectTarget}" PROPERTY PANGU_INPUT_MAPPING_SOURCES "${mappingSources}")
    endif()
    if(outputs)
        string(APPEND assetInitializers "\n    ")
        list(JOIN inputs "\n" index)
        file(CONFIGURE OUTPUT "${state}/Outputs.txt" CONTENT "@index@\n" @ONLY NEWLINE_STYLE LF)
        add_custom_target("${projectTarget}_RenderAssets" DEPENDS ${assetDependencies})
        add_dependencies("${projectTarget}" "${projectTarget}_RenderAssets")
    endif()
    set_property(
        TARGET
            "${projectTarget}"
        PROPERTY
            PANGU_COMPILED_ASSET_FILES
                "${outputs}"
    )
    set_property(TARGET "${projectTarget}" PROPERTY PANGU_ASSET_MAP "${assetMap}")
    set_property(TARGET "${projectTarget}" PROPERTY PANGU_COMPILED_ASSET_DEPENDS "${assetDependencies}")
    set_property(TARGET "${projectTarget}" PROPERTY PANGU_ASSET_INITIALIZERS "${assetInitializers}")
endfunction()

# 用同一份编译文件列表发布开发目录、移动资源和可搬移的包。归属记录按目的地隔离。
function(pangu_render_asset_stage_script projectTarget destination label output)
    get_property(assetFiles TARGET "${projectTarget}" PROPERTY PANGU_COMPILED_ASSET_FILES)
    get_property(assetDependencies TARGET "${projectTarget}" PROPERTY PANGU_COMPILED_ASSET_DEPENDS)
    get_property(compiledRoot TARGET "${projectTarget}" PROPERTY PANGU_COMPILED_ASSET_ROOT)
    get_property(assetTool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
    set(state "${PANGU_PROJECT_OWNER_BUILD}/Generated/AssetDeployment/${label}")
    set(ownedDirectory "${state}/Owned")
    set(packageOwner "${PANGU_PROJECT_OWNER_BUILD}")
    # Shader 部署已在首次配置时绑定项目构建目录，重配不能重新认领其他物理目录。
    string(SHA256 ownerKey "${packageOwner}")
    set(physicalOwner "$CACHE{PANGU_PROJECT_SHADER_OWNER_${ownerKey}}")
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageProjectShaders.cmake")
    _pangu_require_shader_directory("${packageOwner}" "${physicalOwner}" "${destination}")
    _pangu_require_shader_directory("${packageOwner}" "${physicalOwner}" "${state}")
    set(claims "")
    set(textureKind dds)
    if(ANDROID OR IOS)
        set(textureKind ktx)
    endif()
    foreach(file IN LISTS assetFiles)
        cmake_path(RELATIVE_PATH file BASE_DIRECTORY "${compiledRoot}" OUTPUT_VARIABLE member)
        string(APPEND claims "${member}\n")
    endforeach()
    file(CONFIGURE OUTPUT "${state}/Outputs.txt" CONTENT "@claims@" @ONLY NEWLINE_STYLE LF)
    set(files "")
    set(graphicsFiles "")
    set(agilityFiles "")
    set(sharedRuntimeClosure "")
    set(packageManifest "")
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageRuntimeFiles.cmake.in" "${state}/Copy.cmake" @ONLY)
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageRenderAssets.cmake.in" "${state}/Stage.cmake" @ONLY)
    if(label STREQUAL Development)
        set(validator)
        if(assetFiles)
            set(validator "${assetTool}")
        endif()
        add_custom_command(
            OUTPUT "${state}/Stage.stamp"
            COMMAND "${CMAKE_COMMAND}" -P "${state}/Stage.cmake"
            COMMAND "${CMAKE_COMMAND}" -E touch "${state}/Stage.stamp"
            DEPENDS "${state}/Stage.cmake" "${state}/Copy.cmake" "${state}/Outputs.txt"
                "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageProjectShaders.cmake" ${validator} ${assetDependencies}
            DEPFILE "${state}/Stage.d"
            VERBATIM
        )
        add_custom_target("${projectTarget}_StageAssets" DEPENDS "${state}/Stage.stamp")
        add_dependencies("${projectTarget}" "${projectTarget}_StageAssets")
    endif()
    if(PANGU_PROJECT_CONSUMER)
        set_property(GLOBAL APPEND PROPERTY PANGU_PROJECT_CLEAN_SCRIPTS "${state}/Stage.cmake")
    endif()
    set("${output}" "${state}/Stage.cmake" PARENT_SCOPE)
endfunction()
