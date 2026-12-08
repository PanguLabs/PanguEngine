cmake_minimum_required(VERSION 4.0)
set(PANGU_SWITCH_ONLY ON)
include("${CMAKE_CURRENT_LIST_DIR}/BuildLayoutTests.cmake")
set(baselineEngineBuild "${engineBuild}")
set(alternateEngineBuild "${PANGU_TEST_ROOT}/AlternateEngineBuild")

function(_pangu_check_meta_request name config key)
    set(root "${engineBuild}/Generated/PanguMeta/${config}/PanguLayoutValue")
    file(READ "${root}/Meta.request.json" request)
    string(JSON actualConfig GET "${request}" config)
    string(JSON actualSource GET "${request}" project_source)
    string(
        JSON actualDatabase
        GET "${request}"
        context
        database
    )
    if(
        NOT actualConfig
            STREQUAL
            config
        OR NOT actualSource
            STREQUAL
            "${enginePlugins}"
        OR NOT actualDatabase
            STREQUAL
            "${engineBuild}/compile_commands.json"
    )
        message(FATAL_ERROR "Stale cross-project/configuration request: ${request}")
    endif()
    file(READ "${root}/Public/Context.gen.h" generated)
    _pangu_require_test_text("${generated}" ".Key = \"${key}\"")
endfunction()

function(_pangu_check_current_project name)
    set(projectBuild "${PANGU_TEST_ROOT}/${name}Build")
    file(READ "${projectBuild}/ProjectBuildIdentity.cmake" identity)
    _pangu_require_test_text("${identity}" "${PANGU_TEST_ROOT}/${name}/Project.toml")
    _pangu_require_test_text("${identity}" "${engineBuild}")
endfunction()

# 检查实际产物，防止重新配置后沿用另一配置的第三方对象。
function(_pangu_check_third_party_configuration name config)
    if(NOT EXISTS "${PANGU_TEST_INSPECTOR}")
        message(FATAL_ERROR "ProjectSwitch requires the selected LLVM object inspector")
    endif()
    file(READ "${engineBuild}/compile_commands.json" commands)
    string(JSON count LENGTH "${commands}")
    math(EXPR last "${count}-1")
    set(found 0)
    foreach(index RANGE 0 ${last})
        string(
            JSON source
            GET "${commands}"
            ${index}
            file
        )
        string(
            REPLACE "\\"
            "/"
            source
            "${source}"
        )
        if(NOT source MATCHES "/(Fmt/Repo/src/format[.]cc|Spdlog/Repo/src/spdlog[.]cpp)$")
            continue()
        endif()
        string(
            JSON command
            GET "${commands}"
            ${index}
            command
        )
        string(
            REPLACE "\\"
            "/"
            command
            "${command}"
        )
        string(
            REGEX MATCH "-o ([^ ]+)"
            ignored
            "${command}"
        )
        set(object "${CMAKE_MATCH_1}")
        cmake_path(ABSOLUTE_PATH object BASE_DIRECTORY "${engineBuild}" NORMALIZE)
        if(CMAKE_HOST_WIN32)
            _pangu_run_project_command(
                PASS
                ""
                "${PANGU_TEST_INSPECTOR}"
                --coff-directives
                "${object}"
            )
            if(config STREQUAL "Debug")
                _pangu_require_test_text("${commandOutput}" "msvcrtd")
                _pangu_require_test_text("${commandOutput}" "_ITERATOR_DEBUG_LEVEL=2")
            else()
                _pangu_reject_test_text("${commandOutput}" "msvcrtd")
                _pangu_require_test_text("${commandOutput}" "_ITERATOR_DEBUG_LEVEL=0")
            endif()
        else()
            _pangu_run_project_command(
                PASS
                ""
                "${PANGU_TEST_INSPECTOR}"
                --sections
                "${object}"
            )
            set(debug OFF)
            if(commandOutput MATCHES "([.]debug_info|__debug_info)")
                set(debug ON)
            endif()
            if(config STREQUAL "Debug" AND NOT debug)
                message(FATAL_ERROR "Debug graph kept a non-Debug third-party object: ${object}")
            elseif(config STREQUAL "Release" AND debug)
                message(FATAL_ERROR "Release graph kept a Debug third-party object: ${object}")
            endif()
        endif()
        file(
            APPEND "${PANGU_TEST_ROOT}/ThirdPartyConfigurations.txt"
            "${name}/${config}: ${object}\n${commandOutput}\n"
        )
        math(EXPR found "${found}+1")
    endforeach()
    if(NOT found EQUAL 2)
        message(FATAL_ERROR "Expected actual fmt and spdlog object commands, got ${found}")
    endif()
endfunction()

# 同参数的两个项目消费图各自生成；构建 Alternate 后 Baseline 的成功记录仍然有效。
set(stamp "${engineBuild}/Generated/PanguMeta/Debug/PanguLayoutValue/Meta.stamp")
_pangu_configure_layout_fixture("${baselineProject}" 17 Debug)
# 冷启动宿主工具可能更新共享输入清单。记录 Baseline 的成功标记前先让构建图读到新清单。
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${engineBuild}"
    --target PanguMetaToolHost --parallel "${PANGU_TEST_BUILD_JOBS}")
_pangu_build_layout_fixture("${baselineProject}")
_pangu_build_layout_fixture("${baselineProject}")
_pangu_require_test_text("${buildOutput}" "no work to do")
_pangu_run_layout_fixture("${baselineProject}" 17)
_pangu_check_current_project("${baselineProject}")
_pangu_check_meta_request("${baselineProject}" Debug A)
file(
    TIMESTAMP "${stamp}"
    baselineStamp
    "%s.%f"
)
if(baselineStamp STREQUAL "")
    message(FATAL_ERROR "Initial Baseline build must publish a success stamp")
endif()
set(engineBuild "${alternateEngineBuild}")
_pangu_configure_layout_fixture("${alternateProject}" 17 Debug)
_pangu_check_current_project("${alternateProject}")
_pangu_build_layout_fixture("${alternateProject}")
_pangu_run_layout_fixture("${alternateProject}" 17)
_pangu_check_current_project("${alternateProject}")
_pangu_check_meta_request("${alternateProject}" Debug A)
file(
    TIMESTAMP "${alternateEngineBuild}/Generated/PanguMeta/Debug/PanguLayoutValue/Meta.stamp"
    alternateStamp
    "%s.%f"
)
if(alternateStamp STREQUAL "")
    message(FATAL_ERROR "Alternate must publish its own success stamp")
endif()
set(engineBuild "${baselineEngineBuild}")
_pangu_build_layout_fixture("${baselineProject}")
_pangu_run_layout_fixture("${baselineProject}" 17)
_pangu_check_current_project("${baselineProject}")
_pangu_check_meta_request("${baselineProject}" Debug A)
file(
    TIMESTAMP "${stamp}"
    restoredStamp
    "%s.%f"
)
if(NOT restoredStamp STREQUAL baselineStamp)
    message(FATAL_ERROR "Alternate must preserve the success stamp in Baseline's Engine production graph")
endif()
_pangu_build_layout_fixture("${baselineProject}")
_pangu_require_test_text("${buildOutput}" "no work to do")
file(
    TIMESTAMP "${stamp}"
    noOpStamp
    "%s.%f"
)
if(NOT restoredStamp STREQUAL noOpStamp)
    message(FATAL_ERROR "Restored Baseline with the same arguments must preserve the success stamp on no-op")
endif()

foreach(config IN ITEMS Debug Release)
    _pangu_configure_layout_fixture("${baselineProject}" 17 Debug)
    _pangu_build_layout_fixture("${baselineProject}")
    _pangu_run_layout_fixture("${baselineProject}" 17)
    _pangu_check_third_party_configuration("${baselineProject}" Debug)
    set(baselineOutput "${runOutput}")
    _pangu_check_meta_request("${baselineProject}" Debug A)
    _pangu_check_layout_object_root("${baselineProject}")
    set(baselineFoundationObject "${objectCommand}")
    set(baselineValueObject "${valueObject}")
    set(engineBuild "${alternateEngineBuild}")
    _pangu_configure_layout_fixture("${alternateProject}" 29 "${config}")
    _pangu_build_layout_fixture("${alternateProject}")
    _pangu_run_layout_fixture("${alternateProject}" 29)
    _pangu_check_third_party_configuration("${alternateProject}" "${config}")
    set(alternateOutput "${runOutput}")
    _pangu_check_meta_request("${alternateProject}" "${config}" B)
    if(config STREQUAL "Debug")
        configure_file(
            "${engineBuild}/Generated/PanguMeta/Debug/PanguLayoutValue/Meta.request.json"
            "${PANGU_TEST_ROOT}/StaleDebug.request.json"
            COPYONLY
        )
    else()
        if(CMAKE_HOST_WIN32)
            set(toolSuffix .exe)
        endif()
        _pangu_run_project_command(
            FAIL
            "invalid_context"
            "${PANGU_META_HOST_BUILD_ROOT}/BuildTools/PanguMetaTool/PanguMetaTool${toolSuffix}"
            generate
            --request
            "${PANGU_TEST_ROOT}/StaleDebug.request.json"
        )
        if(NOT commandResult STREQUAL "1")
            message(FATAL_ERROR "Stale Debug request must fail semantically, not crash: ${commandResult}")
        endif()
    endif()
    _pangu_check_layout_object_root("${alternateProject}")
    # 两个源码嵌入调用者的对象属于各自的构建树。
    set(alternateFoundationObject "${objectCommand}")
    if(baselineFoundationObject STREQUAL alternateFoundationObject OR baselineValueObject STREQUAL valueObject)
        message(
            FATAL_ERROR
            "Embedded projects must keep separate Engine object paths: ${baselineFoundationObject} / ${alternateFoundationObject}"
        )
    endif()
    set(engineBuild "${baselineEngineBuild}")
    _pangu_build_layout_fixture("${baselineProject}")
    _pangu_run_layout_fixture("${baselineProject}" 17)
    _pangu_check_third_party_configuration("${baselineProject}" Debug)
    _pangu_check_meta_request("${baselineProject}" Debug A)
    set(restoredOutput "${runOutput}")
    _pangu_require_test_text("${baselineOutput}" "value=17")
    _pangu_require_test_text("${alternateOutput}" "value=29")
    _pangu_require_test_text("${restoredOutput}" "value=17")
    _pangu_build_layout_fixture("${baselineProject}")
    _pangu_require_test_text("${buildOutput}" "no work to do")
endforeach()
# Alternate 的 Meta 扫描失败后，直接构建参数不变的 Baseline，验证其请求和产物仍然正确。
set(engineBuild "${alternateEngineBuild}")
_pangu_configure_layout_fixture("${alternateProject}" 29 Debug)
file(READ "${enginePlugins}/Plugins/Value/Context.h" originalContext)
string(
    REPLACE "pga::Type"
    "pga::Type(42)"
    invalidContext
    "${originalContext}"
)
file(WRITE "${enginePlugins}/Plugins/Value/Context.h" "${invalidContext}")
_pangu_run_project_command(
    FAIL
    "invalid_type_id"
    "${CMAKE_COMMAND}"
    --build
    "${alternateBuild}"
    --target
    LayoutHost
    --parallel
    "${PANGU_TEST_BUILD_JOBS}"
)
if(NOT commandResult STREQUAL "1")
    message(FATAL_ERROR "Failed switch must report a normal build failure, not crash: ${commandResult}")
endif()
file(WRITE "${enginePlugins}/Plugins/Value/Context.h" "${originalContext}")
set(engineBuild "${baselineEngineBuild}")
_pangu_build_layout_fixture("${baselineProject}")
_pangu_run_layout_fixture("${baselineProject}" 17)
_pangu_check_meta_request("${baselineProject}" Debug A)
_pangu_build_layout_fixture("${baselineProject}")
_pangu_require_test_text("${buildOutput}" "no work to do")
if(CMAKE_HOST_WIN32)
    function(_pangu_check_meta_host_runtime host)
        get_filename_component(hostDirectory "${host}" DIRECTORY)
        _pangu_run_project_command(PASS "value=17" "${host}")
        file(
            TIMESTAMP "${host}"
            hostBefore
            "%s.%f"
        )
        # 改变 DLL 文件而保留导入库，模拟无需 Host 重链接的 Runtime 更新。
        file(APPEND "${engineBuild}/Bin/PanguLayoutValue.dll" "deployment-update")
        _pangu_build_layout_fixture("${baselineProject}")
        file(
            TIMESTAMP "${host}"
            hostAfter
            "%s.%f"
        )
        file(SHA256 "${engineBuild}/Bin/PanguLayoutValue.dll" engineHash)
        file(SHA256 "${hostDirectory}/PanguLayoutValue.dll" stagedHash)
        if(NOT hostBefore STREQUAL hostAfter OR NOT engineHash STREQUAL stagedHash)
            message(FATAL_ERROR "Runtime deployment must update without Host relinking")
        endif()
        _pangu_run_project_command(PASS "value=17" "${host}")
        _pangu_build_layout_fixture("${baselineProject}")
        _pangu_require_test_text("${buildOutput}" "no work to do")
        file(REMOVE "${hostDirectory}/PanguLayoutValue.dll")
        _pangu_build_layout_fixture("${baselineProject}")
        if(NOT EXISTS "${hostDirectory}/PanguLayoutValue.dll")
            message(FATAL_ERROR "Missing deployed Runtime DLL was not restored by ordinary build")
        endif()
        _pangu_run_project_command(PASS "value=17" "${host}")
        file(
            TIMESTAMP "${host}"
            hostAfterRestore
            "%s.%f"
        )
        if(NOT hostAfter STREQUAL hostAfterRestore)
            message(FATAL_ERROR "Restoring a deployed Runtime DLL must not relink Host")
        endif()
        _pangu_build_layout_fixture("${baselineProject}")
        _pangu_require_test_text("${buildOutput}" "no work to do")
    endfunction()

    _pangu_check_meta_host_runtime("${baselineBuild}/Bin/LayoutHost.exe")
    _pangu_run_project_command(
        PASS
        ""
        "${CMAKE_COMMAND}"
        -S
        "${baselineSource}"
        -B
        "${baselineBuild}"
        -DPANGU_LAYOUT_CONFIG_HOST_DIR=ON
    )
    _pangu_build_layout_fixture("${baselineProject}")
    file(STRINGS "${baselineBuild}/Layout.txt" hostEntry REGEX "^host=")
    string(
        REGEX REPLACE "^host="
        ""
        configuredHost
        "${hostEntry}"
    )
    _pangu_require_test_text("${configuredHost}" "/Bin/Debug/LayoutHost.exe")
    _pangu_check_meta_host_runtime("${configuredHost}")
    _pangu_run_project_command(
        PASS
        ""
        "${CMAKE_COMMAND}"
        --build
        "${baselineBuild}"
        --target
        LayoutOtherHost
        --parallel
        "${PANGU_TEST_BUILD_JOBS}"
    )
    file(READ "${baselineBuild}/OtherHost.txt" otherHost)
    _pangu_require_test_text("${otherHost}" "/Bin/OtherDebug/LayoutOtherHost.exe")
    _pangu_run_project_command(PASS "value=17" "${otherHost}")
    _pangu_run_project_command(
        FAIL
        "unsupported output-directory generator expression"
        "${CMAKE_COMMAND}"
        -S
        "${baselineSource}"
        -B
        "${PANGU_TEST_ROOT}/UnsupportedHostBuild"
        -G
        Ninja
        ${projectCompilerArgs}
        -DCMAKE_BUILD_TYPE=Debug
        -DPANGU_LINK_MODE=Modular
        -DPANGU_PROJECT_VALUE=17
        "-DPANGU_ENGINE_SOURCE_DIR=${enginePlugins}" -DPANGU_TARGET_KIND=Game ${layoutToolArgs}
        "-DPANGU_ENGINE_BUILD_ROOT=${PANGU_TEST_ROOT}/UnsupportedEngineBuild"
        -DPANGU_LAYOUT_CONFIG_HOST_DIR=Unsupported
        -DBUILD_TESTING=OFF
        -DPANGU_BUILD_ENGINE_TESTS=OFF
    )
endif()
message(STATUS "Independent project graph isolation and Debug/Release object verification passed")
