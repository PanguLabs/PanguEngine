include_guard(GLOBAL)

# JSON SET 的值必须是 JSON 原语；路径中的引号、反斜线和控制字符均不直接拼接。
function(_pangu_meta_quote output value)
    string(
        REPLACE "\\"
        "\\\\"
        value
        "${value}"
    )
    string(
        REPLACE "\""
        "\\\""
        value
        "${value}"
    )
    set(hex 0123456789abcdef)
    foreach(code RANGE 1 31)
        string(ASCII ${code} character)
        math(EXPR hi "${code}/16")
        math(EXPR lo "${code}%16")
        string(SUBSTRING "${hex}" ${hi} 1 hi)
        string(SUBSTRING "${hex}" ${lo} 1 lo)
        string(
            REPLACE "${character}"
            "\\u00${hi}${lo}"
            value
            "${value}"
        )
    endforeach()
    set(${output} "\"${value}\"" PARENT_SCOPE)
endfunction()
