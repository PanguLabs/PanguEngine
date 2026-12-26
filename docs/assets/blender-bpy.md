# 用 Blender bpy 参数化生成游戏 3D 模型

每次制作模型，都把 **描述造型的 `.py`、可以调节的 `.json` 和生成好的模型文件** 一起交付。拿到文件的人可以直接看模型、改参数生成变体，也可以修改脚本扩展造型。

这篇指南适用于可重复生成的静态网格。第一次尝试可以直接从[旋转体示例](#用轮廓生成旋转体)开始。跟着做一遍，再用[长凳示例](#用部件拼装长凳)练习如何更换建模方法。两个例子可独立于引擎运行。

## 一类模型用一份脚本，一款造型用一份参数

以同一条轮廓绕轴旋转为例。中间半径比两端大时得到桶形，比两端小时得到收腰形。两款共用 `lathe.py`。要做长凳，就换成描述座板和支撑板如何拼装的 `bench.py`。

```text
lathe/
├── lathe.py                 建模规则和导出入口
├── lathe.json               默认款参数
├── spool.json               收腰款参数
└── out/
    ├── lathe/
    │   ├── lathe.blend      可打开检查的 Blender 工程
    │   ├── lathe.glb        方便单文件预览和交换
    │   ├── lathe.gltf       引擎导入用的网格描述
    │   └── lathe.bin        glTF 引用的二进制缓冲
    └── spool/               同样四个文件，以 spool 命名
```

| 想做什么 | 改哪里 | 怎样保留已有工作 |
| --- | --- | --- |
| 调整尺寸、数量、轮廓或细节 | 改这款的 JSON，重新运行脚本 | 同名输出会被替换，先关闭正在查看的生成工程 |
| 保留旧款，再做一个变体 | 复制 JSON，改文件名和参数，指定新文件运行 | 输出目录随 JSON 文件名变化，两个款式可以并存 |
| 增加新部件、改变拓扑或添加参数 | 改 Python 建模规则，给已有 JSON 补齐新字段 | 批量重做前，先选一款比较新旧结果 |
| 保留手工雕刻或修形 | 将生成工程另存到 `out/` 之外 | 若每款都需要同样的调整，把规律写回生成脚本 |

交付时让脚本和默认 JSON 同名，附上 Blender 版本及一条可复制的命令。示例生成三种格式，实际项目按用途保留。使用外部贴图、节点组或模板时，把依赖和相对路径一起交付，换台机器再检查一次。

## 从造型推导参数

### 先确定轮廓和支点

先看模型的正面、侧面和俯视轮廓，找出重复单元、对称轴、截面和连接处。再决定原点放在哪里。落地道具适合底面中心，门扇适合铰链轴，模块化墙段适合拼接端点。改变尺寸后，支点仍应落在原处。

| 形状特征 | 可用方法 | 适合交给 JSON 的参数 | 让 Python 推导 |
| --- | --- | --- | --- |
| 木箱、长凳、栅栏等重复部件 | 拼装基础几何体，沿轴或路径排列 | 总长、板数、间隙、厚度 | 单板宽度、中心位置、两端余量 |
| 桶、柱、轮毂等轴对称轮廓 | 将纵截面绕轴旋转 | 高度、半径、环向分段数 | 顶点环、封口、侧面接缝 |
| 管道、扶手、线缆 | 沿曲线扫掠截面 | 控制点、截面半径、采样密度 | 切线、截面朝向、弯道连接 |
| 门窗、建筑立面 | 分区、挤出、倒角，可用 BMesh 处理局部拓扑 | 洞口尺寸、边框宽度、层数 | 余下墙段和边框位置 |
| 石块、树冠、碎片群 | 对基础网格施加受控扰动，或用 Geometry Nodes 散布 | 尺寸范围、密度、扰动幅度、种子 | 每个部件的位置、旋转和缩放 |

选择能表达主要轮廓的最简单方法。复杂道具可以分部件使用多种方法。例如路灯的底座用旋转体，灯臂沿曲线扫掠，灯罩单独建模。需要独立移动或单独绑定材质的部件应提前约定支点与输出文件。

### 区分独立参数和计算结果

- **写清单位**。示例用米，长度字段以 `_m` 结尾。角度可用 `_deg`，进入三角函数前再转成弧度。数量用整数，相对位置可用 0 到 1 的比例。
- **每个尺寸只决定一次**。给出总宽、板数和板缝后，单板宽度就能算出。若设计要求单板宽度固定，可把它暴露为参数，改由脚本计算总宽。
- **先校验组合，再创建网格**。除了字段名、类型和范围，还要检查板缝是否占满总宽、内半径是否小于外半径、倒角是否超过最薄部件。报告出错字段和原因，便于直接修改 JSON。
- **把变化控制在需要的地方**。需要随机性时，把 `seed` 存入 JSON，在脚本中使用局部的 `random.Random(seed)`。给树干、树冠等独立部件分别设定稳定的随机序列，避免改变叶片数时连树干也变了。
- **把细节等级和外形分开**。先固定支点和外轮廓，再用分段数、倒角段数、曲线采样密度控制面数。做 LOD 时让各版共用尺寸和支点，在目标观看距离检查轮廓。

## 组织生成脚本

下面的两个例子共用同一套读取和导出代码。制作新的静态道具时，先换掉 `build(p)` 和参数文件即可。若要生成多个对象、曲线或材质，也相应调整对象创建与导出部分。

1. **读取**。默认读取脚本旁的同名 JSON，也可以在命令行 `--` 后指定另一个参数文件。显式路径相对运行命令的目录解析。用 UTF-8 保存 JSON，不写注释或尾随逗号。
2. **建模**。`build(p)` 返回顶点、面索引和按面角排列的 UV。顶点位置按模型支点计算。共用一个顶点的相邻面可以有不同 UV，因而接缝处能同时用 U = 0 和 U = 1。
3. **生成对象**。在独立后台进程的空场景中创建网格，检查无效面和退化三角形。使用修改器或 Geometry Nodes 时，在导出前检查求值后的网格与实例是否都已包含。
4. **导出**。以参数文件名区分款式，写入该 JSON 所在目录下的 `out/<款式名>/`。示例只输出几何、法线和一套 UV，不附带材质和纹理。正式替换项目资产前先检查这一组输出，避免把导出中途失败的文件带入项目。

## 用轮廓生成旋转体

新建一个 `lathe/` 目录，保存下面两个文件。示例用 Blender 5.3.1 自带的 Python 执行，无需单独安装 `bpy`。

### 保存参数文件 `lathe.json`

```json
{
  "height_m": 1,
  "end_radius_m": 0.38,
  "mid_radius_m": 0.48,
  "segments": 16
}
```

`end_radius_m` 是上下两端的半径，`mid_radius_m` 是中部半径。脚本在高度的 0%、25%、50%、75%、100% 处取五圈顶点。相对高度为 t 时，用 `4t(1−t)` 在两端和中部半径之间插值。两端取值为 0，中间取值为 1。将两个半径设成相同值就会得到直筒。

### 保存生成脚本 `lathe.py`

```python
import json
import math
import sys
from pathlib import Path

import bpy


def dimensions(p, names):
    if not isinstance(p, dict) or set(p) != set(names):
        raise ValueError(f"参数字段应为 {names}，收到 {p!r}")
    for name, value in p.items():
        if type(value) not in (int, float) or not math.isfinite(value) or value <= 0:
            raise ValueError(f"{name} 需要有限正数，收到 {value!r}")
    return (p[name] for name in names)


def build(p):
    h, end, middle, n = dimensions(p, ("height_m", "end_radius_m", "mid_radius_m", "segments"))
    if type(n) is not int or not 3 <= n <= 256:
        raise ValueError("segments 应为 3 到 256 的整数")

    # 纵截面从下往上排列。半径由两端向中部平滑过渡。
    rings = [(t, end + (middle - end) * 4 * t * (1 - t))
             for t in (0, 0.25, 0.5, 0.75, 1)]
    circle = [(math.cos(math.tau * i / n), math.sin(math.tau * i / n)) for i in range(n)]
    vertices = [(r * x, r * y, t * h) for t, r in rings for x, y in circle]
    faces, uvs = [], []
    for row in range(len(rings) - 1):
        bottom, top = rings[row][0], rings[row + 1][0]
        for i in range(n):
            a, b = row * n + i, row * n + (i + 1) % n
            faces.append((a, b, b + n, a + n))
            # 最后一段共享首列顶点，但接缝两侧的 U 分别为 1 和 0。
            left, right = i / n, (i + 1) / n
            uvs.extend([(left, bottom), (right, bottom), (right, top), (left, top)])

    for row, order in [(0, reversed(range(n))), (len(rings) - 1, range(n))]:
        face = [row * n + i for i in order]
        faces.append(face)
        for index in face:
            x, y = circle[index % n]
            uvs.append(((x + 1) / 2, (y + 1) / 2))
    return vertices, faces, uvs


def main():
    if not bpy.app.background:
        raise RuntimeError("请在独立的 Blender 后台进程中运行")
    args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if len(args) > 1:
        raise ValueError("每次仅指定一个 JSON 文件")
    source = Path(args[0] if args else __file__).resolve()
    if not args:
        source = source.with_suffix(".json")
    if source.suffix.lower() != ".json":
        raise ValueError("参数文件须为 .json")
    params = json.loads(source.read_text(encoding="utf-8-sig"))
    vertices, faces, uvs = build(params)

    bpy.ops.wm.read_factory_settings(use_empty=True)
    mesh = bpy.data.meshes.new(source.stem)
    mesh.from_pydata(vertices, [], faces)
    if mesh.validate():
        raise ValueError("网格存在错误，请检查面索引和重复顶点")
    layer = mesh.uv_layers.new(name="UVMap")
    for loop, uv in zip(mesh.loops, uvs, strict=True):
        layer.uv[loop.index].vector = uv
    mesh.update()
    mesh.calc_loop_triangles()
    if not mesh.loop_triangles or any(t.area <= 0 for t in mesh.loop_triangles):
        raise ValueError("网格为空或存在退化三角形")
    obj = bpy.data.objects.new(source.stem, mesh)
    bpy.context.scene.collection.objects.link(obj)
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj

    folder = source.parent / "out" / source.stem
    folder.mkdir(parents=True, exist_ok=True)
    bpy.context.preferences.filepaths.save_version = 0
    blend = folder / (source.stem + ".blend")
    if bpy.ops.wm.save_as_mainfile(filepath=str(blend)) != {"FINISHED"}:
        raise RuntimeError("保存 Blender 工程失败")
    for ext, fmt in [(".glb", "GLB"), (".gltf", "GLTF_SEPARATE")]:
        result = bpy.ops.export_scene.gltf(
            filepath=str(folder / (source.stem + ext)), export_format=fmt,
            use_selection=True, export_yup=True, export_texcoords=True,
            export_normals=True, export_materials="NONE", export_animations=False,
        )
        if result != {"FINISHED"}:
            raise RuntimeError(f"导出 {ext} 失败")
    print(source.name, len(mesh.loop_triangles), "triangles", folder)


main()
```

### 运行和调参

在 `lathe/` 目录打开终端。以下命令假定 `blender` 已加入 PATH。在 PowerShell 使用完整路径时，可把开头的 `blender` 换成 `& "实际安装路径\blender.exe"`。

```powershell
blender --background --factory-startup --disable-autoexec --python-exit-code 1 --python lathe.py
```

打开 `out/lathe/lathe.blend`，选中物体，执行 **View → Frame Selected** 聚焦。按 `N`，在 **Item → Dimensions** 查看尺寸。默认造型的直径为 0.96 m，高为 1 m。切到线框模式，能看到五圈顶点和每圈 16 段的轮廓。

接着把下面的内容存成同目录的 `spool.json`，保留原来的两个文件。

```json
{
  "height_m": 0.6,
  "end_radius_m": 0.32,
  "mid_radius_m": 0.18,
  "segments": 32
}
```

```powershell
blender --background --factory-startup --disable-autoexec --python-exit-code 1 --python lathe.py -- spool.json
```

打开 `out/spool/spool.blend`。中段变细，高度降到 0.6 m，每圈增加到 32 段。想单独观察分段数对轮廓的影响，可以只改 `segments` 后再次运行这条命令。

## 用部件拼装长凳

新建 `bench/`，复制上面的 `lathe.py` 并改名为 `bench.py`。仅用下方的函数替换原来的整个 `build(p)`，保留 `dimensions()`、`main()` 和文件末尾的调用。以后调整长凳款式只需修改 JSON。

座板沿 X 轴延伸，按 Y 轴排列，Z 轴向上。五块板只有四条缝。先从进深扣除所有缝隙，再均分余下宽度。支撑板的位置由端部向内量取，因此增加总长时，两端伸出的距离保持不变。

### 保存参数文件 `bench.json`

```json
{
  "length_m": 1.8,
  "depth_m": 0.45,
  "height_m": 0.45,
  "slats": 5,
  "gap_m": 0.012,
  "top_m": 0.04,
  "leg_m": 0.06,
  "inset_m": 0.1
}
```

`top_m` 和 `leg_m` 分别表示座板和支撑板厚度，`inset_m` 是支撑板中心到最近端部的距离。

### 替换 `bench.py` 的建模函数

```python
def build(p):
    length, depth, height, count, gap, top, leg, inset = dimensions(
        p, ("length_m", "depth_m", "height_m", "slats", "gap_m",
            "top_m", "leg_m", "inset_m"))
    if type(count) is not int or not 2 <= count <= 32:
        raise ValueError("slats 应为 2 到 32 的整数")
    width = (depth - (count - 1) * gap) / count
    if width <= 0 or top >= height or not leg / 2 <= inset < (length - leg) / 2:
        raise ValueError("请检查板缝总宽、座板厚度和两侧支撑板位置")

    vertices, faces, uvs = [], [], []

    def box(x, y, z, dx, dy, dz):
        start = len(vertices)
        for k in (-1, 1):
            for i, j in [(-1, -1), (1, -1), (1, 1), (-1, 1)]:
                vertices.append((x + i * dx / 2, y + j * dy / 2, z + k * dz / 2))
        for face in [(3, 2, 1, 0), (4, 5, 6, 7), (0, 1, 5, 4),
                     (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]:
            faces.append(tuple(start + i for i in face))
            uvs.extend([(0, 0), (1, 0), (1, 1), (0, 1)])

    for i in range(count):
        y = -depth / 2 + width / 2 + i * (width + gap)
        box(0, y, height - top / 2, length, width, top)
    for side in (-1, 1):
        x = side * (length / 2 - inset)
        box(x, 0, (height - top) / 2, leg, depth, height - top)
    return vertices, faces, uvs
```

### 生成两种长度

将 `bench.json` 复制为 `bench-long.json`，仅把 `length_m` 改为 `2.4`、`slats` 改为 `7`。在 `bench/` 运行两条命令。

```powershell
blender --background --factory-startup --disable-autoexec --python-exit-code 1 --python bench.py
blender --background --factory-startup --disable-autoexec --python-exit-code 1 --python bench.py -- bench-long.json
```

标准款板宽为 80.4 mm，加长款为 54 mm。两款座高都应为 0.45 m。若只想加长并保持板宽，保留原来的 `slats` 即可。

## 交付前怎么检查

先拿默认款和一个差异明显的变体做对照。下表给出四组示例的参考值。尺寸按 Blender 的 X、Y、Z 轴排列，每个长方体有 12 个三角形。旋转体有四段侧壁和两个封口，共 `8n + 2(n - 2)` 个三角形，n 为环向分段数。

| 参数文件 | 外包尺寸（米） | 三角形数 |
| --- | --- | ---: |
| `lathe.json` | 0.96 × 0.96 × 1.00 | 156 |
| `spool.json` | 0.64 × 0.64 × 0.60 | 316 |
| `bench.json` | 1.80 × 0.45 × 0.45 | 84 |
| `bench-long.json` | 2.40 × 0.45 × 0.45 | 108 |

- **造型与支点**。从正面、侧面、俯视检查比例和部件连接。放到地面或拼接网格上，切换款式后检查落地点、对齐点和朝向。用不对称的标记检查镜像和轴向。
- **拓扑与法线**。开启 **Face Orientation** 检查外表面朝向，查看线框与三角形统计。按用途检查开口、穿插和重复面。长凳由多个相接的板件组成，若需要连续封闭的外壳还要处理内部面。
- **UV 与材质**。临时绑定带箭头的方格纹理。长凳示例把每个面铺满整张图，长面会拉伸。旋转体封口与侧面会重用纹理区域。正式制作按纹理密度展开，使用独立烘焙贴图时分开重叠的 UV 岛。
- **导出结果**。重新导入 GLB 或 glTF，核对部件数量、尺寸、材质槽和贴图路径。UV 接缝或硬边可能让导出顶点数增加，性能预算按实际交付的网格统计。
- **重复生成**。保留脚本、参数、外部依赖和工具版本。在干净目录重跑，比较几何、UV、三角形数和包围盒。再试一次非法输入，例如 `segments = 1` 或板缝总宽超过进深，确认命令返回失败且原有文件未被此次参数错误覆盖。

## 接入 PanguEngine

当前 [OriginGame 项目清单](../../Projects/OriginGame/Project.toml) 显式登记 glTF 和 PNG。以标准长凳为例：

1. 把 `out/bench/bench.gltf` 和 `bench.bin` 一起放到 `Projects/OriginGame/Assets/Meshes/`，保留二者的相对路径。脚本和 JSON 作为制作源单独保存。
2. 在 `[assets].meshes` 数组追加 `"Meshes/bench.gltf"`，保留已有条目。缓冲由 glTF 的 `buffers[].uri` 引用，无需单独登记。
3. 在场景中放置实例并显式绑定已登记的基色纹理。按[构建脚本说明](../../Scripts/README.md)构建项目，检查落地位置、尺寸和贴图方向。示例导出时已转为 Y 向上。

当前[场景渲染流程](../superpowers/specs/2026-12-11-renderer-retained-scene-tvb2-design.md)将同一 glTF 整体加载，各绘制范围共用实例材质。像长凳这样固定在一起的部件，应把相对支点的位置写入顶点。需要分别运动或绑定不同材质时，可分文件导出，再用 Prefab 组合。

进一步查阅 [Blender Mesh API](https://docs.blender.org/api/current/bpy.types.Mesh.html)、[glTF 导出手册](https://docs.blender.org/manual/en/5.2/addons/scene_gltf2.html)和[命令行参数说明](https://docs.blender.org/manual/en/5.0/advanced/command_line/arguments.html)。
