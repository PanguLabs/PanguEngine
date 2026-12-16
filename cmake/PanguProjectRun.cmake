function(pangu_project_run_manifest projectTarget)
    set(inputs)
    set(metadata "{\"modules\":[],\"shaders\":[]}")
    if(projectAssetRoot)
        cmake_path(RELATIVE_PATH projectAssetRoot BASE_DIRECTORY "${PANGU_PROJECT_OWNER_BUILD}" OUTPUT_VARIABLE assetRoot)
        _pangu_meta_quote(quoted "${assetRoot}")
        string(JSON metadata SET "${metadata}" assetRoot "${quoted}")
        get_property(assetMap TARGET "${projectTarget}" PROPERTY PANGU_ASSET_MAP)
        string(JSON metadata SET "${metadata}" assetFiles "${assetMap}")
    endif()
    set(shaderFiles)
    foreach(suffix IN ITEMS Shaders OverlayShaders)
        if(TARGET "${projectTarget}_${suffix}")
            get_property(files TARGET "${projectTarget}_${suffix}" PROPERTY PANGU_SHADER_FILES)
            list(APPEND shaderFiles ${files})
        endif()
    endforeach()
    list(REMOVE_DUPLICATES shaderFiles)
    set(shaderIndex 0)
    foreach(file IN LISTS shaderFiles)
        _pangu_meta_quote(quoted "${file}")
        string(JSON metadata SET "${metadata}" shaders ${shaderIndex} "${quoted}")
        math(EXPR shaderIndex "${shaderIndex}+1")
    endforeach()
    foreach(
        field
        IN
        ITEMS
            project
            kind
            sourceRoot
            resourceRoot
            shaderRoot
    )
        if(field STREQUAL "project")
            set(value "${PANGU_PROJECT_NAME}")
        elseif(field STREQUAL "kind")
            set(value "${PANGU_TARGET_KIND}")
        elseif(field STREQUAL "sourceRoot")
            set(value "${PANGU_PROJECT_OWNER_SOURCE}")
        elseif(field STREQUAL "resourceRoot")
            set(value "${PANGU_PROJECT_OWNER_SOURCE}/Assets")
        elseif(projectDesktopEditor)
            cmake_path(RELATIVE_PATH projectShaderRoot BASE_DIRECTORY "${PANGU_PROJECT_OWNER_BUILD}" OUTPUT_VARIABLE value)
        else()
            set(value "${projectShaderRoot}")
        endif()
        _pangu_meta_quote(quoted "${value}")
        string(
            JSON metadata
            SET "${metadata}"
            "${field}"
            "${quoted}"
        )
    endforeach()
    set(index 0)
    foreach(module IN LISTS ARGN)
        get_target_property(binding "${module}" PANGU_META_MODULE_BINDING)
        string(JSON symbol GET "${binding}" id_symbol)
        string(JSON header GET "${binding}" identity_header)
        set(object "${projectTarget}_Identity_${index}")
        configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ProjectIdentity.cpp.in" "${object}.cpp" @ONLY)
        add_library("${object}" OBJECT "${CMAKE_CURRENT_BINARY_DIR}/${object}.cpp")
        target_link_libraries(
            "${object}"
            PRIVATE
                "${module}"
                PanguBuildOptions
        )
        list(
            APPEND inputs
            "$<TARGET_OBJECTS:${object}>"
            "$<TARGET_FILE:${module}>"
        )
        _pangu_meta_quote(path "$<TARGET_FILE:${module}>")
        _pangu_meta_quote(identity "$<TARGET_OBJECTS:${object}>")
        string(
            JSON metadata
            SET "${metadata}"
            modules
            ${index}
            "{\"path\":${path},\"object\":${identity}}"
        )
        math(EXPR index "${index}+1")
    endforeach()
    set(recipe "${CMAKE_CURRENT_BINARY_DIR}/Project.run.inputs.json")
    set(output "${PANGU_PROJECT_OWNER_BUILD}/Project.run.json")
    file(GENERATE OUTPUT "${recipe}" CONTENT "${metadata}")
    set(writer "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WriteProjectRun.cmake")
    if(TARGET "${projectTarget}_StageAssets")
        list(APPEND inputs "${projectTarget}_StageAssets")
    endif()
    if(projectDesktopEditor)
        list(APPEND inputs "${projectTarget}_StageShaders")
    endif()
    add_custom_command(
        OUTPUT
            "${output}"
        COMMAND
            "${CMAKE_COMMAND}" "-Drecipe=${recipe}" "-Doutput=${output}" -P "${writer}"
        DEPENDS
            "${recipe}"
            "${writer}"
            ${inputs}
        VERBATIM
    )
    add_custom_target("${projectTarget}_Run" DEPENDS "${output}")
    if(PANGU_LINK_MODE STREQUAL Modular)
        add_dependencies("${projectTarget}" "${projectTarget}_Run")
    endif()
endfunction()
