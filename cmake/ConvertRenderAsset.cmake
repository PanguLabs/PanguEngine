cmake_minimum_required(VERSION 4.0)
string(SHA256 id "${relative}")
string(SUBSTRING "${id}" 0 16 shortId)
set(work "${state}/${shortId}")
cmake_path(GET relative FILENAME name)
# Forge v1.63 用输入目录长度检查输出路径的尾斜杠。src 和 out 等长。
file(MAKE_DIRECTORY "${work}/src" "${work}/out")
file(LOCK "${work}/Convert.lock" GUARD PROCESS TIMEOUT 300)
if(kind STREQUAL "mesh")
    # 外部缓冲单独变更也必须通过与配置期相同的校验，再暂存为 Forge 支持的访问器布局。
    execute_process(
        COMMAND
            "${assetTool}" mesh "${assetRoot}" "${key}" "${work}/src"
        OUTPUT_QUIET
        COMMAND_ERROR_IS_FATAL ANY
    )
    set(operation -pgltf)
    set(converterInput src/mesh.gltf)
    set(candidate "${work}/out/mesh.bin")
    set(magic 47656f6d657472795446)
    set(minimumBytes 10)
else()
    set(converterInput src/texture.png)
    execute_process(
        COMMAND "${assetTool}" texture "${assetRoot}/${key}" "${work}/${converterInput}"
        COMMAND_ERROR_IS_FATAL ANY
    )
    set(operation -pt)
    set(candidate "${work}/out/texture.tex")
    set(format "--out-${kind}")
    if(kind STREQUAL "dds")
        set(magic 44445320)
        set(minimumBytes 128)
    else()
        set(magic ab4b5458203131bb0d0a1a0a)
        set(minimumBytes 64)
    endif()
endif()
file(REMOVE "${candidate}")
execute_process(
    COMMAND
        "${converter}" "${operation}" --input-file "${converterInput}" --output out/ ${format} --force
    WORKING_DIRECTORY "${work}"
    COMMAND_ERROR_IS_FATAL ANY
)
if(NOT EXISTS "${candidate}")
    message(FATAL_ERROR "Forge produced no ${name} for ${key}")
endif()
file(SIZE "${candidate}" size)
string(LENGTH "${magic}" length)
math(EXPR bytes "${length}/2")
file(READ "${candidate}" header LIMIT "${bytes}" HEX)
if(size LESS_EQUAL minimumBytes OR NOT header STREQUAL magic)
    message(FATAL_ERROR "Invalid Forge ${kind} container for ${key} (header ${header}, ${size} bytes)")
endif()

if(kind STREQUAL "mesh")
    execute_process(COMMAND "${assetTool}" validate-mesh "${candidate}" COMMAND_ERROR_IS_FATAL ANY)
endif()

# 并发转换只在检查产物归属和原子发布时共享锁。
file(LOCK "${state}/Publish.lock" GUARD PROCESS TIMEOUT 300)
set(output "${root}/${relative}")
cmake_path(GET output PARENT_PATH directory)
file(MAKE_DIRECTORY "${root}")
execute_process(
    COMMAND
        "${tool}" render-asset-destination --root "${root}" --key "${relative}" --outputs "${state}/Outputs.txt"
        --candidate "${candidate}" --kind "${kind}"
    COMMAND_ERROR_IS_FATAL ANY
)
set(owner "${state}/${id}.owner")
if(EXISTS "${output}" AND NOT EXISTS "${owner}")
    # 旧拼写可能仍占用同一目录项。首先清退已撤销的缓存归属，再让实际文件系统解析新名称。
    file(STRINGS "${state}/Outputs.txt" claims ENCODING UTF-8)
    include("${CMAKE_CURRENT_LIST_DIR}/StageProjectShaders.cmake")
    file(REAL_PATH "${root}" physicalRoot)
    file(GLOB records "${state}/*.owner")
    foreach(record IN LISTS records)
        file(STRINGS "${record}" lines ENCODING UTF-8)
        list(GET lines 0 previous)
        string(SHA256 previousId "${previous}")
        if(previous IN_LIST claims OR NOT record STREQUAL "${state}/${previousId}.owner")
            continue()
        endif()
        list(LENGTH lines lineCount)
        if(EXISTS "${root}/${previous}")
            cmake_path(GET previous PARENT_PATH previousDirectory)
            _pangu_require_shader_directory("${root}" "${physicalRoot}" "${root}/${previousDirectory}")
            if(IS_SYMLINK "${root}" OR IS_SYMLINK "${root}/${previous}" OR IS_DIRECTORY "${root}/${previous}")
                message(FATAL_ERROR "Invalid obsolete compiled asset: ${previous}")
            endif()
            file(SHA256 "${root}/${previous}" actualHash)
            if(lineCount EQUAL 1)
                # 旧缓存只登记名称。首次清退前保留原字节，以免将无法核对归属的修改丢失。
                set(backup "${state}/LegacyOutputs/${actualHash}")
                file(MAKE_DIRECTORY "${state}/LegacyOutputs")
                if(NOT EXISTS "${backup}")
                    file(COPY_FILE "${root}/${previous}" "${backup}")
                endif()
            elseif(lineCount EQUAL 2)
                list(GET lines 1 previousHash)
                if(NOT actualHash STREQUAL previousHash)
                    continue()
                endif()
            else()
                continue()
            endif()
        endif()
        execute_process(COMMAND "${tool}" render-asset-retire --root "${root}" --key "${previous}"
            COMMAND_ERROR_IS_FATAL ANY)
        file(REMOVE "${record}")
    endforeach()
endif()
file(MAKE_DIRECTORY "${directory}")
if(EXISTS "${output}" AND NOT EXISTS "${owner}")
    message(FATAL_ERROR "Render asset destination is already occupied: ${output}")
endif()
file(SHA256 "${candidate}" publishedHash)
file(RENAME "${candidate}" "${output}")
file(CONFIGURE OUTPUT "${owner}" CONTENT "@relative@\n@publishedHash@" @ONLY)
