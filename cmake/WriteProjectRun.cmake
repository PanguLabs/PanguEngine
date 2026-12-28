cmake_minimum_required(VERSION 4.0)
file(READ "${recipe}" json)
file(READ "${desktopRecipe}" desktop)
if(relativeProjectModules)
    include("${CMAKE_CURRENT_LIST_DIR}/PanguJson.cmake")
    cmake_path(GET output PARENT_PATH projectBuild)
endif()
string(JSON deployment ERROR_VARIABLE missing TYPE "${json}" deployment)
if(missing)
    foreach(field IN ITEMS window assets input)
        string(JSON value GET "${desktop}" "${field}")
        string(JSON json SET "${json}" "${field}" "${value}")
    endforeach()
endif()
string(JSON count LENGTH "${json}" modules)
math(EXPR last "${count}-1")
foreach(index RANGE ${last})
    if(relativeProjectModules)
        string(JSON modulePath GET "${json}" modules "${index}" path)
        cmake_path(IS_PREFIX projectBuild "${modulePath}" NORMALIZE projectOwned)
        if(projectOwned)
            cmake_path(RELATIVE_PATH modulePath BASE_DIRECTORY "${projectBuild}")
            _pangu_meta_quote(quotedPath "${modulePath}")
            string(JSON json SET "${json}" modules "${index}" path "${quotedPath}")
        endif()
    endif()
    string(
        JSON object
        GET "${json}"
        modules
        ${index}
        object
    )
    file(STRINGS "${object}" identity REGEX "^PanguModuleIdV01[0-9a-f]+$")
    string(LENGTH "${identity}" length)
    if(NOT length EQUAL 48)
        message(FATAL_ERROR "Module identity missing in ${object}")
    endif()
    string(SUBSTRING "${identity}" 16 32 id)
    string(
        JSON json
        REMOVE "${json}"
        modules
        ${index}
        object
    )
    string(
        JSON json
        SET "${json}"
        modules
        ${index}
        id
        "\"${id}\""
    )
    if(index EQUAL 0)
        string(
            JSON json
            SET "${json}"
            gameModuleId
            "\"${id}\""
        )
    endif()
endforeach()
file(LOCK "${output}.lock" GUARD PROCESS TIMEOUT 30)
file(WRITE "${output}.tmp" "${json}\n")
file(RENAME "${output}.tmp" "${output}")
