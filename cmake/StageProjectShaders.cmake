cmake_minimum_required(VERSION 4.0)

# 逐级解析已存在的目录。未创建的子目录只有在全部已有祖先都与配置期归属一致时才能使用。
function(_pangu_require_shader_directory owner physicalOwner directory)
    cmake_path(
        IS_PREFIX
        owner
        "${directory}"
        NORMALIZE
        contained
    )
    if(NOT contained)
        message(FATAL_ERROR "Shader deployment escaped project owner: ${directory}")
    endif()
    cmake_path(RELATIVE_PATH directory BASE_DIRECTORY "${owner}" OUTPUT_VARIABLE relative)
    string(
        REPLACE "/"
        ";"
        parts
        "${relative}"
    )
    set(path "${owner}")
    set(expected "${physicalOwner}")
    list(PREPEND parts ".")
    foreach(part IN LISTS parts)
        if(NOT part STREQUAL "." AND NOT part STREQUAL "")
            cmake_path(APPEND path "${part}")
            cmake_path(APPEND expected "${part}")
        endif()
        if(EXISTS "${path}" OR IS_SYMLINK "${path}")
            if(NOT IS_DIRECTORY "${path}")
                message(FATAL_ERROR "Invalid shader deployment directory: ${path}")
            endif()
            file(REAL_PATH "${path}" physical)
            set(expectedKey "${expected}")
            if(CMAKE_HOST_WIN32)
                string(TOLOWER "${physical}" physical)
                string(TOLOWER "${expectedKey}" expectedKey)
            endif()
            if(NOT physical STREQUAL expectedKey)
                message(
                    FATAL_ERROR
                    "Shader deployment owner mismatch: ${path} resolves to ${physical}; expected ${expected}"
                )
            endif()
        elseif(path STREQUAL owner)
            message(FATAL_ERROR "Missing shader project owner: ${owner}")
        endif()
    endforeach()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    _pangu_require_shader_directory("${owner}" "${physicalOwner}" "${destination}")
    if(DEFINED recipe)
        cmake_path(GET recipe PARENT_PATH stateDirectory)
        _pangu_require_shader_directory("${owner}" "${physicalOwner}" "${stateDirectory}/Owned")
        if(IS_SYMLINK "${recipe}")
            message(FATAL_ERROR "Invalid shader deployment recipe: ${recipe}")
        endif()
        include("${recipe}")
    endif()
endif()
