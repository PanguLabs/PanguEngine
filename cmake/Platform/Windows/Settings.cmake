# Windows uses upstream Clang 23 and MSVC STL/CRT.
# Windows x86/x64 are supported; Windows ARM is outside ABI Profile v1.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM|arm|aarch)")
    message(FATAL_ERROR "PanguEngine ABI Profile v1 does not support Windows ARM.")
endif()

# Game 的 __FILE__ 和 source_location 可能来自第三方头、生成源码或外部 Project。
# 在生产图和消费图都映射这些前缀，保留诊断文件名而不发布开发机目录。
if(PANGU_TARGET_KIND STREQUAL "Game")
    foreach(root IN ITEMS "${CMAKE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}" "${PANGU_ENGINE_SOURCE_DIR}" "${PANGU_ENGINE_BUILD_ROOT}")
        if(root)
            add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-fmacro-prefix-map=${root}=.>")
            # 依赖契约校验只接受平台在这里实际注入的选项。
            set_property(DIRECTORY APPEND PROPERTY PANGU_GAME_PREFIX_OPTIONS
                "$<$<COMPILE_LANGUAGE:C,CXX>:-fmacro-prefix-map=${root}=.>")
        endif()
    endforeach()
endif()
