cmake_minimum_required(VERSION 4.0)
include("${engineSource}/cmake/Testing/TestWorkDirectory.cmake")
_pangu_begin_test_run("${testRoot}")
set(projectRoot "${testRoot}/Source")
file(COPY "${engineSource}/Projects/OriginGame/Assets" DESTINATION "${projectRoot}")
file(MAKE_DIRECTORY "${projectRoot}/Assets/Textures/彩色")
file(RENAME "${projectRoot}/Assets/Textures/tile.png" "${projectRoot}/Assets/Textures/彩色/tile.png")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(meshDir "${projectRoot}/Assets/Meshes")
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" -c
        [=[
import json, pathlib, sys
root = pathlib.Path(sys.argv[1])
doc = json.loads((root / "wall.gltf").read_bytes())
data = (root / "wall-data.bin").read_bytes()
(root / "mixed-indices.bin").write_bytes(data[120:])
near = root / "coords.bin"
near.write_bytes(data[:120])
coords = root / "coords.bin "
if not coords.exists():
    coords.write_bytes(data[:120])
distinct = not coords.samefile(near)
doc["buffers"] = [dict(uri="mixed-indices.bin", byteLength=24),
                  dict(uri="coords.bin%20" if distinct else "coords.bin", byteLength=120)]
for view in doc["bufferViews"][:2]:
    view["buffer"] = 1
doc["bufferViews"][2].update(buffer=0, byteOffset=0)
first, second = doc["meshes"]
first["primitives"][1] = dict(mode=1, attributes={"POSITION": 0})
doc["accessors"].append(dict(componentType=5126, type="VEC3", count=1, min=[0]*3, max=[0]*3))
second["primitives"].insert(0, dict(mode=0, attributes={"POSITION": len(doc["accessors"]) - 1}))
(root / "mixed.gltf").write_text(json.dumps(doc))
print(int(distinct))
]=]
        "${meshDir}"
    OUTPUT_VARIABLE distinctSpaceName
    OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY
)
file(
    WRITE "${projectRoot}/CMakeLists.txt"
    [=[
cmake_minimum_required(VERSION 4.0)
project(RenderAssetAcceptance LANGUAGES NONE)
include("${engineSource}/cmake/PanguRenderAssets.cmake")
set(projectJson [[{"assets":{"meshes":["Meshes/wall.gltf","Meshes/mixed.gltf"],"baseColorTextures":["Textures/brick.png","Textures/彩色/tile.png"]}}]])
foreach(platform IN ITEMS Desktop Android)
    if(platform STREQUAL "Android")
        set(ANDROID ON)
    endif()
    add_custom_target("${platform}")
    pangu_add_render_assets("${platform}" "${CMAKE_SOURCE_DIR}" "${projectJson}")
    get_target_property(root "${platform}" PANGU_COMPILED_ASSET_ROOT)
    file(WRITE "${CMAKE_BINARY_DIR}/${platform}.txt" "${root}")
endforeach()
get_property(tool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
file(WRITE "${CMAKE_BINARY_DIR}/tool.txt" "${tool}")
get_property(assetTool GLOBAL PROPERTY PANGU_RENDER_ASSET_TOOL_EXECUTABLE)
get_property(converter GLOBAL PROPERTY PANGU_FORGE_ASSET_PIPELINE_EXECUTABLE)
file(WRITE "${CMAKE_BINARY_DIR}/converter.txt" "${converter}")
file(WRITE "${CMAKE_BINARY_DIR}/asset-tool.txt" "${assetTool}")
]=]
)

function(_pangu_build_assets expectedCalls)
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" --build "${binary}" --target "${platform}"
        RESULT_VARIABLE status
        OUTPUT_VARIABLE log
        ERROR_VARIABLE error
    )
    string(
        REGEX MATCHALL "Converting render asset "
        calls
        "${log}"
    )
    list(LENGTH calls callCount)
    if(NOT status EQUAL 0 OR NOT callCount EQUAL expectedCalls)
        message(FATAL_ERROR "Expected ${expectedCalls} conversions, got ${callCount} (${status})\n${log}\n${error}")
    endif()
endfunction()

function(_pangu_check_header path magic)
    string(LENGTH "${magic}" length)
    math(EXPR bytes "${length}/2")
    file(READ "${path}" header LIMIT "${bytes}" HEX)
    if(NOT header STREQUAL magic)
        message(FATAL_ERROR "Unexpected header in ${path}: ${header}")
    endif()
endfunction()

set(binary "${testRoot}/Graph")
execute_process(
    COMMAND
        "${CMAKE_COMMAND}" -S "${projectRoot}" -B "${binary}" -G Ninja "-DengineSource=${engineSource}"
    COMMAND_ERROR_IS_FATAL ANY
)
foreach(platform IN ITEMS Desktop Android)
    _pangu_build_assets(4)
    file(READ "${binary}/${platform}.txt" root)
    set(geometry "${root}/Meshes/Meshes/wall.bin")
    _pangu_check_header("${geometry}" 47656f6d657472795446)
    if(platform STREQUAL "Android")
        set(container ab4b5458203131bb0d0a1a0a)
    else()
        set(container 44445320)
    endif()
    foreach(name IN ITEMS brick "彩色/tile")
        _pangu_check_header("${root}/Textures/Textures/${name}.tex" "${container}")
    endforeach()
endforeach()

# 只更新时间戳，避免触发 glTF 清单重新配置。
file(READ "${binary}/Desktop.txt" root)
set(mixedGeometry "${root}/Meshes/Meshes/mixed.bin")
set(platform Desktop)
file(READ "${binary}/converter.txt" forge)
file(READ "${binary}/asset-tool.txt" assetTool)
foreach(mesh IN ITEMS wall mixed)
    if(mesh STREQUAL "wall")
        set(dependency wall-data.bin)
    else()
        set(dependency mixed-indices.bin)
    endif()
    set(output "${root}/Meshes/Meshes/${mesh}.bin")
    file(COPY_FILE "${output}" "${testRoot}/${mesh}.reference")
    # 绕开发布脚本，确保确定性来自 Forge 写入器，而不是宿主事后改写。
    set(stage "${testRoot}/Direct/${mesh}")
    file(MAKE_DIRECTORY "${stage}/src" "${stage}/out")
    execute_process(
        COMMAND "${assetTool}" mesh "${projectRoot}/Assets" "Meshes/${mesh}.gltf" "${stage}/src"
        COMMAND_ERROR_IS_FATAL ANY
    )
    foreach(attempt RANGE 1 2)
        file(REMOVE "${stage}/out/mesh.bin")
        execute_process(
            COMMAND "${forge}" -pgltf --input-file src/mesh.gltf --output out/ --force
            WORKING_DIRECTORY "${stage}"
            COMMAND_ERROR_IS_FATAL ANY
        )
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E compare_files "${stage}/out/mesh.bin" "${output}"
            RESULT_VARIABLE different
        )
        if(different)
            message(FATAL_ERROR "Raw Forge output differs from published ${mesh}, run ${attempt}")
        endif()
    endforeach()
    foreach(attempt RANGE 2 4)
        file(TOUCH "${meshDir}/${dependency}")
        _pangu_build_assets(1)
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E compare_files "${testRoot}/${mesh}.reference" "${output}"
            RESULT_VARIABLE different
        )
        if(different)
            message(FATAL_ERROR "Non-deterministic GeometryTF output for ${mesh}, run ${attempt}")
        endif()
    endforeach()
endforeach()
_pangu_build_assets(0)
# 核对最终 GeometryTF 的两个绘制范围、重定位索引、位置和 half2 UV。
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" -c
        [=[
import pathlib, struct, sys
geometry, source = (pathlib.Path(arg).read_bytes() for arg in sys.argv[1:])
# Forge v1.63 的 Geometry 固定为 352 字节，随后是按 16 字节对齐的 draw args 数组。
size, = struct.unpack_from("<I", geometry, len(b"GeometryTF"))
draws = struct.iter_unpack("<5I", geometry[14 + 352:14 + 352 + 40])
if size != 352 + 48 or list(draws) != [(3, 1, 0, 0, 0), (6, 1, 3, 0, 0)]:
    raise RuntimeError("wrong draw ranges")
indices = struct.unpack_from("<12H", source, 120)
expected = struct.pack("<9H", *indices[:3], *(i + 6 for i in indices[6:]))
expected += source[:72] * 2 + struct.pack("<12e", *struct.unpack_from("<12f", source, 72)) * 2
if not geometry.endswith(expected):
    raise RuntimeError("wrong triangle indices, positions or UVs")
]=]
        "${mixedGeometry}" "${meshDir}/wall-data.bin"
    COMMAND_ERROR_IS_FATAL ANY
)

# 验证只读校验拒绝污染的指针和不支持的布局，不修改候选字节。
file(READ "${binary}/tool.txt" tool)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" -c
        [=[
import pathlib, struct, subprocess, sys
tool, target = sys.argv[1], pathlib.Path(sys.argv[2])
original = target.read_bytes()
geometry = len(b"GeometryTF") + 4
data = geometry + struct.unpack_from("<I", original, geometry - 4)[0] + 4
shadow = data + struct.unpack_from("<I", original, data - 4)[0] + 4
# v1.63 的 Geometry 以 16 个缓冲地址开头，ShadowData 有索引和 19 个属性地址。
command = [tool, "validate-mesh", target]
subprocess.run(command, check=True)
if target.read_bytes() != original:
    raise RuntimeError("validator modified a valid mesh")

def expect_rejection(candidate, offset):
    target.write_bytes(candidate)
    result = subprocess.run(command, capture_output=True)
    if result.returncode != 1 or b"Incomplete Forge mesh or unsupported GeometryTF layout:" not in result.stderr:
        raise RuntimeError(f"unexpected validation result at offset {offset}: {result}")
    if target.read_bytes() != candidate:
        raise RuntimeError(f"validator modified invalid mesh at offset {offset}")

for start, length in [(geometry + 16*8, 8), (shadow, 8), (shadow + 8, 19*8)]:
    if any(original[start:start+length]):
        raise RuntimeError(f"nonzero pointer at offset {start}")
    candidate = bytearray(original)
    candidate[start:start+length] = b"\xa5" * length
    expect_rejection(candidate, start)
for offset in (geometry - 4, geometry + 352, data, shadow - 4, shadow + 20*8 + 4):
    invalid = bytearray(original)
    struct.pack_into("<I", invalid, offset, 0xffffffff)
    expect_rejection(invalid, offset)
]=]
        "${assetTool}" "${testRoot}/wall.reference"
    COMMAND_ERROR_IS_FATAL ANY
)
# 模拟转换器正常退出但候选被截断或索引越界，沿用正式发布入口。
file(
    WRITE "${testRoot}/truncate.py"
    [=[
import os, pathlib, struct, sys
source = pathlib.Path(os.environ["RENDER_ASSET_TEST_ORIGINAL"])
mesh_or_texture = pathlib.Path(sys.argv[sys.argv.index("--input-file") + 1])
output = pathlib.Path(sys.argv[sys.argv.index("--output") + 1])
candidate = bytearray(source.read_bytes())
if os.environ["RENDER_ASSET_TEST_FAULT"] == "index":
    # wall 有 18 个顶点；仅破坏最后一个索引，保留段长和绘制范围。
    offset = len(b"GeometryTF")
    for _ in range(2):
        offset += 4 + struct.unpack_from("<I", candidate, offset)[0]
    indices = offset + 4 + 312
    if len(candidate) - indices != 12*2 + 18*(12+4):
        raise RuntimeError("unexpected wall geometry layout")
    struct.pack_into("<H", candidate, indices + 11*2, 18)
else:
    candidate.pop()
(output / mesh_or_texture.with_suffix(source.suffix).name).write_bytes(candidate)
]=]
)
if(CMAKE_HOST_WIN32)
    set(converter "${testRoot}/truncate.cmd")
    file(WRITE "${converter}" "@\"${Python3_EXECUTABLE}\" \"${testRoot}/truncate.py\" %*\r\n")
else()
    set(converter "${testRoot}/truncate")
    file(WRITE "${converter}" "#!/bin/sh\nexec \"${Python3_EXECUTABLE}\" \"${testRoot}/truncate.py\" \"$@\"\n")
    file(
        CHMOD
            "${converter}"
        PERMISSIONS
            OWNER_READ
            OWNER_WRITE
            OWNER_EXECUTE
    )
endif()
function(_pangu_expect_invalid_candidate kind fault)
    set(target Desktop)
    set(key Textures/brick.png)
    set(relative Textures/Textures/brick.tex)
    if(kind STREQUAL "mesh")
        set(key Meshes/wall.gltf)
        set(relative Meshes/Meshes/wall.bin)
    elseif(kind STREQUAL "ktx")
        set(target Android)
    endif()
    file(READ "${binary}/${target}.txt" root)
    set(published "${root}/${relative}")
    string(SHA256 id "${relative}")
    set(owner "${binary}/${target}/RenderAssetBuild/${id}.owner")
    file(SHA256 "${owner}" ownerBefore)
    file(SHA256 "${published}" before)
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -E env "RENDER_ASSET_TEST_ORIGINAL=${published}" "RENDER_ASSET_TEST_FAULT=${fault}"
            "${CMAKE_COMMAND}"
            "-DassetRoot=${projectRoot}/Assets" "-Dkey=${key}" "-Dkind=${kind}" "-Droot=${root}"
            "-Drelative=${relative}" "-Dstate=${binary}/${target}/RenderAssetBuild" "-Dconverter=${converter}"
            "-Dtool=${tool}" "-DassetTool=${assetTool}" -P "${engineSource}/cmake/ConvertRenderAsset.cmake"
        RESULT_VARIABLE status
        OUTPUT_VARIABLE log
        ERROR_VARIABLE error
    )
    file(SHA256 "${published}" after)
    file(SHA256 "${owner}" ownerAfter)
    if(status EQUAL 0 OR NOT before STREQUAL after OR NOT ownerBefore STREQUAL ownerAfter
       OR NOT "${log}\n${error}" MATCHES "Incomplete Forge")
        message(FATAL_ERROR "Invalid ${kind} candidate (${fault}) was not rejected before publication: ${log}\n${error}")
    endif()
endfunction()
foreach(kind IN ITEMS mesh dds ktx)
    _pangu_expect_invalid_candidate("${kind}" truncate)
endforeach()
_pangu_expect_invalid_candidate(mesh index)

set(platform Desktop)
file(READ "${binary}/Desktop.txt" root)
set(geometry "${root}/Meshes/Meshes/wall.bin")
set(texture "${root}/Textures/Textures/brick.tex")
set(buffer "${meshDir}/wall-data.bin")
file(SHA256 "${geometry}" before)
file(SHA256 "${texture}" textureBefore)
file(
    TIMESTAMP "${texture}"
    stampBefore
    "%s.%f"
)
function(_pangu_change_vertex value)
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -c
            "import struct,sys; f=open(sys.argv[1],'r+b'); f.write(struct.pack('<f',float(sys.argv[2]))); f.close()"
            "${buffer}" "${value}"
        COMMAND_ERROR_IS_FATAL ANY
    )
endfunction()
if(distinctSpaceName)
    set(buffer "${meshDir}/coords.bin ")
    _pangu_change_vertex(-0.5)
    _pangu_build_assets(1)
    file(READ "${mixedGeometry}" data HEX)
    if(NOT data MATCHES "000000bf000080bf00000000")
        message(FATAL_ERROR "Final buffer URI ending in %20 did not update the geometry")
    endif()
    set(buffer "${meshDir}/coords.bin")
    _pangu_change_vertex(-0.25)
    _pangu_build_assets(0)
    set(buffer "${meshDir}/wall-data.bin")
endif()
_pangu_change_vertex(-0.875)
_pangu_build_assets(1)
file(SHA256 "${geometry}" after)
file(READ "${geometry}" data HEX)
# 前两个顶点的 float3 字节保证变化来自真实几何，排除 Forge 文件中宿主指针值的干扰。
if(before STREQUAL after OR NOT data MATCHES "000060bf000080bf0000000000000000000080bf00000000")
    message(FATAL_ERROR "External buffer edit did not change geometry")
endif()
file(SHA256 "${texture}" textureAfter)
file(
    TIMESTAMP "${texture}"
    stampAfter
    "%s.%f"
)
if(NOT textureBefore STREQUAL textureAfter OR NOT stampBefore STREQUAL stampAfter)
    message(FATAL_ERROR "Unrelated texture was rewritten")
endif()
_pangu_build_assets(0)

file(COPY_FILE "${buffer}" "${meshDir}/replacement data.bin")
file(READ "${meshDir}/wall.gltf" gltf)
string(
    REPLACE "wall-data.bin"
    "replacement%20data.bin"
    gltf
    "${gltf}"
)
file(WRITE "${meshDir}/wall.gltf" "${gltf}")
_pangu_build_assets(1)
_pangu_change_vertex(-0.75)
_pangu_build_assets(0)
set(buffer "${meshDir}/replacement data.bin")
_pangu_change_vertex(-0.625)
_pangu_build_assets(1)
file(SHA256 "${geometry}" lastGood)
file(READ "${geometry}" data HEX)
if(after STREQUAL lastGood OR NOT data MATCHES "000020bf000080bf0000000000000000000080bf00000000")
    message(FATAL_ERROR "Replacement buffer edit did not change geometry")
endif()
function(_pangu_expect_conversion_failure path expectedHash reason)
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" --build "${binary}" --target Desktop
        RESULT_VARIABLE status
        OUTPUT_VARIABLE log
        ERROR_VARIABLE error
    )
    file(SHA256 "${path}" preserved)
    if(status EQUAL 0 OR NOT expectedHash STREQUAL preserved OR NOT "${log}\n${error}" MATCHES "${reason}")
        message(FATAL_ERROR "Expected '${reason}' and preserved ${path}: ${log}\n${error}")
    endif()
endfunction()

file(READ "${meshDir}/mixed.gltf" mixed)
file(SHA256 "${mixedGeometry}" mixedHash)
string(
    JSON noTriangles
    SET "${mixed}"
    meshes
    0
    primitives
    0
    mode
    0
)
string(
    JSON noTriangles
    SET "${noTriangles}"
    meshes
    1
    primitives
    1
    mode
    0
)
file(WRITE "${meshDir}/mixed.gltf" "${noTriangles}")
_pangu_expect_conversion_failure("${mixedGeometry}" "${mixedHash}" "No convertible triangles: Meshes/mixed[.]gltf")
string(
    JSON missingUv
    REMOVE "${mixed}"
    meshes
    1
    primitives
    1
    attributes
    TEXCOORD_0
)
file(WRITE "${meshDir}/mixed.gltf" "${missingUv}")
_pangu_expect_conversion_failure("${mixedGeometry}" "${mixedHash}" "Expected indexed triangles")
file(WRITE "${meshDir}/mixed.gltf" "${mixed}")
_pangu_build_assets(1)

set(tile "${root}/Textures/Textures/彩色/tile.tex")
file(RENAME "${tile}" "${tile}.saved")
file(
    CREATE_LINK
        "${texture}"
        "${tile}"
)
file(TOUCH "${projectRoot}/Assets/Textures/brick.png")
_pangu_expect_conversion_failure("${texture}" "${textureBefore}" "destination alias")
file(REMOVE "${tile}")
file(RENAME "${tile}.saved" "${tile}")

file(WRITE "${projectRoot}/Assets/Textures/brick.png" "invalid")
_pangu_expect_conversion_failure("${texture}" "${textureBefore}" "Failed to decode texture")
file(
    COPY_FILE "${engineSource}/Projects/OriginGame/Assets/Textures/brick.png"
    "${projectRoot}/Assets/Textures/brick.png"
)
_pangu_build_assets(1)

file(COPY_FILE "${buffer}" "${buffer}.saved")
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" -c
        "from pathlib import Path; import struct,sys; p=Path(sys.argv[1]); b=bytearray(p.read_bytes()); struct.pack_into('<f',b,72,70000.0); p.write_bytes(b)"
        "${buffer}"
    COMMAND_ERROR_IS_FATAL ANY
)
_pangu_expect_conversion_failure("${geometry}" "${lastGood}" "Expected indexed triangles")
file(COPY_FILE "${buffer}.saved" "${buffer}")
foreach(offset IN ITEMS 0 72 120)
    # 偏移依次对应首个位置、UV 和索引，0xff 表示 NaN 或超出范围的无符号索引。
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -c
            "from pathlib import Path; import sys; p=Path(sys.argv[1]); b=bytearray(p.read_bytes()); n=int(sys.argv[2]); b[n:n+4]=bytes([255])*4; p.write_bytes(b)"
            "${buffer}" "${offset}"
        COMMAND_ERROR_IS_FATAL ANY
    )
    _pangu_expect_conversion_failure("${geometry}" "${lastGood}" "Expected indexed triangles")
    file(COPY_FILE "${buffer}.saved" "${buffer}")
endforeach()
file(WRITE "${buffer}" "invalid")
_pangu_expect_conversion_failure("${geometry}" "${lastGood}" "Invalid buffer length")

# 用同一份夹具验证交错位置及归一化 UV 的 Forge 产物布局。
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" -c
        [=[
import json, pathlib, struct, sys
root = pathlib.Path(sys.argv[1])
mesh = root / "wall.gltf"
doc = json.loads(mesh.read_text())
data = (root / "replacement data.bin.saved").read_bytes()
vertices = bytearray()
for i in range(6):
    uv = struct.unpack_from("<2f", data, 72 + i * 8)
    vertices += data[i * 12:i * 12 + 12] + struct.pack("<2H", *(round(v * 65535) for v in uv))
(root / "interleaved.bin").write_bytes(vertices + data[120:])
doc["buffers"] = [dict(uri="interleaved.bin", byteLength=120)]
doc["bufferViews"] = [dict(buffer=0, byteLength=96, byteStride=16), dict(buffer=0, byteOffset=96, byteLength=24)]
doc["accessors"][1].update(bufferView=0, byteOffset=12, componentType=5123, normalized=True)
for indices in doc["accessors"][2:]:
    indices["bufferView"] = 1
mesh.write_text(json.dumps(doc))
]=]
        "${meshDir}"
    COMMAND_ERROR_IS_FATAL ANY
)
_pangu_build_assets(1)
file(READ "${geometry}" data HEX)
if(
    NOT data
        MATCHES
        "000020bf000080bf0000000000000000000080bf00000000"
    OR NOT data
        MATCHES
        "0000003c0038003c0000000000380000003c003c003c0000"
)
    message(FATAL_ERROR "Interleaved position/normalized UV conversion did not preserve vertex data")
endif()

file(MAKE_DIRECTORY "${meshDir}/nested")
file(COPY_FILE "${meshDir}/interleaved.bin" "${meshDir}/nested/coords.bin")
if(UNIX)
    # Unix 允许同目录中存在名称含反斜杠的另一文件，其内容必须与 Forge 实际读取的子目录文件区分。
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -c
            "from pathlib import Path; import sys; (Path(sys.argv[1])/('nested'+chr(92)+'coords.bin')).write_bytes(b'x')"
            "${meshDir}"
        COMMAND_ERROR_IS_FATAL ANY
    )
endif()
file(READ "${meshDir}/wall.gltf" gltf)
string(
    REPLACE "interleaved.bin"
    "nested%5Ccoords.bin"
    gltf
    "${gltf}"
)
file(WRITE "${meshDir}/wall.gltf" "${gltf}")
_pangu_build_assets(1)
set(buffer "${meshDir}/nested/coords.bin")
_pangu_change_vertex(-0.5)
_pangu_build_assets(1)
file(READ "${geometry}" data HEX)
if(NOT data MATCHES "000000bf000080bf0000000000000000000080bf00000000")
    message(FATAL_ERROR "Escaped buffer separator did not track the file read by Forge")
endif()

# 将索引和顶点放入两份真实 buffer，检查 CMake 能否独立跟踪两个依赖。
file(SHA256 "${geometry}" lastGood)
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" -c
        [=[
import json, pathlib, sys
root = pathlib.Path(sys.argv[1])
mesh = root / "wall.gltf"
doc = json.loads(mesh.read_text())
data = (root / "nested/coords.bin").read_bytes()
(root / "data[.bin").write_bytes(data[:96])
(root / "data[0].bin").write_bytes(data[:96])
(root / "indices.bin").write_bytes(data[96:])
doc["buffers"] = [dict(uri="data%5B.bin", byteLength=96), dict(uri="indices.bin", byteLength=24)]
doc["bufferViews"][1].update(buffer=1, byteOffset=0)
mesh.write_text(json.dumps(doc))
]=]
        "${meshDir}"
    COMMAND_ERROR_IS_FATAL ANY
)
_pangu_expect_conversion_failure("${geometry}" "${lastGood}" "data\\[\\.bin.*CMake file lists")

file(READ "${meshDir}/wall.gltf" gltf)
string(REPLACE "data%5B.bin" "data%5B0%5D.bin" gltf "${gltf}")
file(WRITE "${meshDir}/wall.gltf" "${gltf}")
_pangu_build_assets(1)
foreach(dep IN ITEMS "data[0].bin" indices.bin)
    file(TOUCH "${meshDir}/${dep}")
    _pangu_build_assets(1)
    _pangu_build_assets(0)
endforeach()
