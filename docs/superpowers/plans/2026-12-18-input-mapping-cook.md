# 平台无关输入、动作映射与 Cook 第一期实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**目标**　在无窗口环境中用合成事件驱动游戏输入，证明源映射与部署 Recipe 产生相同的逐步结果，并通过独立 Project 验证构建、增量部署及依赖隔离。

**架构**　`Pangu::Input` 在一个宿主内维护一次设备状态，每个消费者独立求值。宿主工具和 Runtime 从同一组 C++ 源码构建映射编解码逻辑。Application 在同步模拟步借用结果，Module 在卸载接纳前保护动作所有者。

**技术栈**　C++23、Clang、CMake 4.0、GoogleTest、CTest、TomlPlusPlus、NlohmannJson，沿用现有 PanguBuildTool、Module、EngineHost 和 ECS。

**规格**　[跨平台窗口、输入系统与 SceneEditor 设计](../specs/2026-12-16-window-input-scene-editor-design.md)（2026-12-18 确认，代码基线 `9f46fdf`）。执行前同时阅读两份文档。下文的接口拼写、格式版本和测试参数是实施选择。

## 全局约束

- 遵守 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md)、[构建规范](../../../wiki/foundation/build-system.md) 和 [测试维护规范](../../../Tests/README.md)。保留 RTTI，禁用异常，公共失败用 `[[nodiscard]] pg::Result<T>` 或 `pg::Status`，诊断拥有文本。
- 一个真实 Runtime Module 对应一个 STATIC/SHARED 库。新增或修改的 CMakeLists.txt 使用 `cmake_minimum_required(VERSION 4.0)` 并检查 Clang。产物名不含平台。宿主工具不能加载目标游戏库。
- Input 不依赖 Window、Application、Renderer、ECS 或 ImGui。ECS 不依赖 Input。无窗口可执行文件不引入 Window 或图形依赖。Cook 只消费纯数据逻辑。
- 每次注册最多 256 条声明，一个集合占一条。一个持久动作键仅有一个所有者。每份映射使用非零的 32 位十六进制字符 ID，路径相对 `Assets/`。
- 同一 InputSystem 按接收顺序分配 Sequence，不按 Timestamp 重排，不合并原始事件。焦点先于映射。持续轴分量限幅到 `[-1, 1]`，Delta 不限幅。确定性比较使用相同的事件、焦点、映射请求和步边界，测试绝对误差 `1e-5F`。
- 首期不引入 Action 回调、用户重绑、录制回放、多人设备分配、移动编辑器或额外触发器。阶段一不实现原生事件泵、窗口请求或 Overlay。
- 当前 [Application](../../../Source/Runtime/Application/CMakeLists.txt) 公开链接 Renderer。任务 9 的 World 桥测试属于 Application 集成测试，无窗口验收用任务 12 的独立二进制。阶段二在新宿主可用后一次迁移旧按键调用和 OriginGame，避免中途破坏现有实窗流程。

## 评审重点

1. 断开后复用同一设备编号，旧按下不得在重连时复活（任务 5）。
2. 同一次摇杆采样的两个分量共同影响一个动作，不应产生瞬时中间值（任务 3）。
3. 普通失焦后尚未推进即最小化，既不能丢掉原取消原因，也不能重放待交付按下（任务 5）。
4. 同一批次先有效停用再引用不存在的映射，不得留下顺序、迟滞或取消副作用（任务 4）。
5. 清单删除最后一份映射后重新部署，旧成员须退出发布集合且不得覆盖用户改过的文件（任务 11）。

---

## 文件布局与执行约定

以下路径均相对仓库根。为缩短任务清单，`I/` 表示 `Source/Runtime/Input/`，`M/` 表示 `Source/Runtime/Module/`，`H/` 表示 `Source/Runtime/EngineHost/`，`A/` 表示 `Source/Runtime/Application/`，`B/` 表示 `BuildTools/PanguBuildTool/`，`T/` 表示 `Tests/Input/`。花括号表示列出的各个文件。

| 文件组 | 唯一职责 |
| --- | --- |
| I/Public/InputModule.h、InputAction.h、InputEvent.h、InputMapping.h、InputContext.h、InputSystem.h | Module 身份、动作类型、标准化值、不可变映射、步查询、设备与路由 |
| I/Private/Content/ | 不含 Module 符号的源文件、Recipe、索引编解码和结构校验 |
| I/Private/ 下其余实现 | 求值、映射事务、焦点与触摸、声明汇总和会话寿命 |
| M/、H/ | 通用声明数据和使用期保护，不认识动作或映射 |
| A/Private/WorldInput.cpp | 将输入借给当前 World，维持现有变换队列和退出语义 |
| B/Private/、cmake/ | C++ 解析、Cook 和发布验证，CMake 只连依赖和部署 |
| T/、Tests/Module/、Tests/Renderer/Acceptance/ | 合成输入、生命周期、真实工具和独立项目回归 |

**运行方法。** 每个任务先接入测试，再运行指定筛选，记录预期失败，完成实现后原样重跑。以下 PowerShell 函数在仓库根执行，作为各步骤的完整命令。首次及修改 CMake 后重新配置。使用 full 的注册集合做定向筛选，避免漏掉集成测试。若新接口尚未声明，红灯应是对应的编译或链接错误，空筛选和无关配置错误不算红灯。

```powershell
cmake --preset windows-tests -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
function Invoke-InputCheck([string]$Filter, [string]$Target = 'PanguInputTests') {
    cmake --build --preset windows-full --target $Target
    if ($LASTEXITCODE) { throw '构建失败' }
    ctest --preset windows-full -R $Filter --no-tests=error --output-on-failure
    if ($LASTEXITCODE) { throw '测试失败' }
}
```

每个任务的绿灯要求匹配其全部新增用例、零失败、零意外跳过。测试示例是夹具内的关键断言，局部变量由步骤指定的输入产生。每个任务新增的源文件同步加入所属 CMakeLists.txt。提交前对改动的自有 C++ 执行 `clang-format --dry-run --Werror <文件>` 和 `clang-tidy -p <实际目标编译数据库目录> <翻译单元>`，头文件通过消费它的目标检查。用 `git diff --check` 检查差异。每个提交只暂存该任务清单中的实际改动及计划勾选，核对 `git diff --cached --stat` 后执行所列提交命令。日志放在 `.superpowers/sdd/2026-12-18-input-mapping-cook/`，正式用例不得读取该目录。

## 第一阶段任务

### 任务 1　建立可独立消费的 Input 与强类型动作

**文件**　新增 `I/CMakeLists.txt`、`I/Public/{InputModule,InputAction,InputEvent}.h`、`I/Private/InputModule.cpp`、`T/{CMakeLists.txt,ActionTests.cpp}`。修改根 `CMakeLists.txt` 与 `Tests/CMakeLists.txt`。

**接口**　沿用 `pangu_module_library_type`、`pangu_configure_module`、`pangu_export_module_query`。在 `pg::input` 定义 `enum class Behavior { kState, kDelta }`、`struct Axis2 { float X, Y; }` 和仅接受 bool/float/Axis2 的 `template<class T, Behavior B> struct Action`，字段 `std::string_view Key`，别名 `ValueType = T`。约束 bool 只允许 State。提供 `ActionDefinition Describe(Action<T, B> action)`，结果拥有键、值类型和行为。事件用 `Event` 表达单调时间戳、系统分配的 uint64 序号、设备 ID、可选窗口 ID 和有类型的载荷。

- [x] **红灯用例**　在 `InputAction.TypedDefinition` 用 `constexpr Action<bool, Behavior::kState> interact{"OriginGame.Interact"}`，断言 `EXPECT_EQ(Describe(interact).Key, "OriginGame.Interact");`。用依赖模板参数的 requires 检查 `static_assert(!CanDeclareDelta<bool>);` 和 float、Axis2 正例。
- [x] **验证红灯**　运行 `Invoke-InputCheck 'PanguInputTests[.]InputAction[.]'`，应缺少输入类型。
- [x] **实现类型和模块**　声明 `kInputModuleId`、`QueryInputModule` 和 `PG_INPUT_API`，按现有 Runtime 注册与导出模式加入根目录和 engineModules。事件包含物理键、逻辑键、鼠标按钮/位置/相对量/滚轮、标准手柄按钮/扳机/完整摇杆、触点阶段、文本提交/组合/选区和设备连接状态。设备样本不含平台句柄。在 ActionTests.cpp 声明测试概念 `template<class T> concept CanDeclareDelta = requires { typename Action<T, Behavior::kDelta>; };`。测试使用 `pangu_register_gtest(TARGET PanguInputTests AREA input BOUNDARY unit TIER fast)` 并调用 `pangu_stage_host_runtime`。
- [x] **验证绿灯**　重跑上述命令，检查测试目标链接 Input 及底层依赖，不链接 Renderer。
- [x] **提交**　`git commit -m "feat: 建立独立输入模块与强类型动作声明"`

### 任务 2　定义受校验的映射源格式

**文件**　新增 `I/Public/InputMapping.h`、`I/Private/Content/{MappingCodec.h,MappingCodec.cpp,BindingValidation.cpp}`、`T/MappingCodecTests.cpp`、`T/Fixtures/Gameplay.input.json`。修改 `I/CMakeLists.txt`、`T/CMakeLists.txt`。

**接口**　使用任务 1 的值类型。动作、事件、映射与清单的纯值定义仅含标准库依赖，导出接口与 Module 身份另放，避免宿主工具要求目标平台生成的导出头。定义 `MappingId`（16 字节值）、`MappingContext`（ID、阻断标志、有序 Binding）。纯数据层 `pg::input::content` 提供 `std::expected<MappingContext, MappingError> DecodeSource(MappingId id, std::string_view json)` 和 `std::expected<void, MappingError> Validate(const MappingContext& mapping)`。错误含资源 ID、字段路径、绑定下标和原因。首版合法输入如下。

```json
{"version":1,"block":false,"bindings":[
  {"action":"OriginGame.Interact","type":"Digital","behavior":"State",
   "device":"Keyboard","control":"Keyboard.E","consume":true}
]}
```

- [x] **红灯用例**　`InputCodec.SourceContract` 断言 `ASSERT_EQ(mapping.Bindings.size(), 1U);`。新增 fast 测试目标 PanguInputCodecTests，编入 Content 源与 MappingCodecTests.cpp，避免从 SHARED 访问私有符号。在 `InputCodec.RejectsInvalidBinding` 逐字段变异，断言 `EXPECT_EQ(error.BindingIndex, 0U);` 并核对字段和原因。包含重复绑定、分量重叠、未知字段/设备/控件/版本、错误转换、非有限值、死区越界和颠倒或相等的阈值。
- [x] **验证红灯**　`Invoke-InputCheck 'PanguInputCodecTests[.]InputCodec[.]' PanguInputCodecTests` 应缺少解码器。
- [x] **实现格式**　用现有 NlohmannJson 无异常解析，验证必填字段、设备与控件前缀、物理键及完整手柄控件表。可选字段为 `inputComponent`、`outputComponent`（X/Y）、`convert`（DigitalToAxis/AxisToDigital）、`scale`（默认 1，负值反转）、`deadZone`（[0,1)）、`press` 与 `release`（0 ≤ release < press ≤ 1）。只允许适用字段。例如数字转轴用 scale 表示按下贡献，模拟转数字以选定分量自身判定，达到 press 按下，降至 release 释放。禁止数字输出缩放、State/Delta 混用。完整二维占 X 和 Y，两轴独立绑定合法。设备未连接不参与合法性判断。
- [x] **验证绿灯**　重跑上述命令，增加一份含桌面与移动绑定的合法输入，检查声明顺序不变。
- [x] **提交**　`git commit -m "feat: 定义输入映射格式与共享校验规则"`

### 任务 3　从标准化事件求值到只读模拟步

**文件**　新增 `I/Public/{InputSystem,InputContext}.h`、`I/Private/{InputSystem,InputContext,BindingEvaluation}.cpp`、`T/{InputFixture.h,StepTests.cpp,AxisTests.cpp}`。修改 `I/CMakeLists.txt`、`T/CMakeLists.txt`。

**接口**　消费任务 2 的映射。定义 `Result<ContextId> InputSystem::CreateContext(std::span<const MappingContext> mappings, std::span<const MappingActivation> initial)`，其中激活项为 ID 与 int32 优先级，系统持有不可变映射。初始测试由 InputFixture.h 构建，固定一个有焦点的游戏上下文，未绑定的已声明动作读默认值。提供 `Status Submit(Event event, std::optional<ContextId> receiver)`、`Result<StepView> BeginStep(ContextId id)`、`Status EndStep(ContextId id)`、`Status DestroyContext(ContextId id)`，均为 InputSystem 成员。StepView 的 const 查询有 `std::span<const Event> RawEvents()`、`std::span<const Change> Changes()` 及接收 `Action<T, B>` 的 `Changes`、`T Value`、`bool Held`、`bool Canceled`。Digital State 另有 `bool Pressed`、`bool Released`、`std::size_t PressCount`。持续查询仅用于 State。Change 拥有或在步内借用动作键，记录变化种类、值和可选取消原因。

- [x] **红灯用例**　`InputStep.CountsAndOrder` 输入 E 按、放、按，断言 `EXPECT_EQ(step.PressCount(interact), 2U);` 且 Pressed、Released、Held 同真，下一步仅 Held。用 requires 拒绝对 Axis2 调用 PressCount。倒序及同时间戳、超过预留容量的移动中穿插边沿，检查完整 Sequence 和两次只读查询一致。无步暂存，首步读 +4、−4 两条原始和动作变化，`EXPECT_FLOAT_EQ(step.Value(look).X, 0.F);`，次步无变化。
- [x] **红灯用例**　`InputAxis.Composition` 验证 A/D 的 −1、0、−1、0，W 与摇杆 −0.5/+0.5 的 0.5/1，二维 (1,1) 不归一化。阈值 0.6/0.4 输入 0.5、0.6、0.5、0.4 得假真真假。死区 0.5 输入 (0.4,0.4) 两轴均非零。X、Y 同事件对同一动作抵消时 `EXPECT_TRUE(step.Changes(move).empty());`。
- [x] **验证红灯**　`Invoke-InputCheck 'PanguInputTests[.]Input(Step|Axis)[.]'` 应缺少步接口。
- [x] **实现求值**　每个事件仅更新一次设备状态，路由后保存原始输入。按完整向量长度 r 处理径向死区 d，r ≤ d 输出零，否则方向乘 `(min(r,1)-d)/(1-d)`，扳机按单轴重映射，再拆分、转换、缩放与合并。测试显式指定死区，默认值集中配置，实机校准留给桌面阶段。按设备与绑定保留未限幅贡献和迟滞，数字取或，持续轴求和后限幅，增量逐条记录并按步累加。按首个参与绑定的次序输出每个动作最终变化。EndStep 使借用失效并清空瞬时量，借用中拒绝嵌套推进和销毁。
- [x] **验证绿灯**　重跑上述命令，追加摇杆 0 → 0.8 → 0.3 → 0 的三次 ValueChanged 和缩放反转断言。
- [x] **提交**　`git commit -m "feat: 按模拟步交付原始事件和强类型动作快照"`

### 任务 4　上下文隔离、消费和原子切换

**文件**　修改 `I/Public/{InputContext,InputSystem}.h`、`I/Private/{InputContext,InputSystem}.cpp`、`I/CMakeLists.txt`、`T/CMakeLists.txt`。新增 `I/Private/MappingTransaction.cpp`、`T/MappingTransactionTests.cpp`。

**接口**　沿用任务 3 的 BeginStep/EndStep。增加 `Status InputSystem::QueueMappings(ContextId id, std::span<const MappingRequest> batch)` 和 `bool StepView::IsMappingActive(MappingId id) const`。MappingRequest 用 ActivateMapping、DeactivateMapping、SetMappingPriority 三种操作携带 ID 和优先级。单项也是一批。

- [x] **红灯用例**　`InputLayers.AtomicSwitch` 创建两个共享映射的上下文，仅在一个中提交停用 Gameplay、激活不存在的 Vehicle，断言 `EXPECT_FALSE(system.QueueMappings(game, invalidBatch));`，下步仍保持 W、扳机迟滞、同级次序且 Changes 为空。成功批次只出现最终差异，同步查询仍见原状态。
- [x] **红灯用例**　`InputLayers.WholeControl` 验证上层仅消费右摇杆 Y 也屏蔽下层 X、Y、XY，左摇杆仍可用。阈值未达到也消费，阻断层拦截未匹配输入。取消消费后对照上层 Y、X、下层的输出顺序及不变的 RawEvents。
- [x] **验证红灯**　`Invoke-InputCheck 'PanguInputTests[.]InputLayers[.]'` 应缺少事务接口。
- [x] **实现事务**　将请求复制到当前上下文，按已接受批次的预期结果校验下一批，失败整批拒绝。EndStep 按提交顺序逐批发布，变更产生的变化留给下一步。优先级降序，同级后激活者先，重复同优先级无操作，改优先级保留原激活序号。停用已停用的登记项无操作，调整未激活项报错。每批仅比较首尾，按旧归属清除贡献，区分 MappingBlocked 与 MappingDeactivated，持久键按 UTF-8 字节升序，恢复后等待释放或回中。
- [x] **验证绿灯**　重跑上述命令，交换动作注册次序后对照多层停用结果，用未注册映射 ID 验证另一上下文不受影响。
- [x] **提交**　`git commit -m "feat: 隔离输入上下文并原子切换映射"`

### 任务 5　焦点、设备与暂停清理

**文件**　修改 `I/Public/InputSystem.h`、`I/Private/{InputSystem,InputContext}.cpp`、`I/CMakeLists.txt`、`T/CMakeLists.txt`。新增 `I/Private/InputLifecycle.cpp`、`T/LifecycleTests.cpp`。

**接口**　新增 `Status InputSystem::SetFocus(std::optional<ContextId> owner)`、`Status InputSystem::SetSuspended(ContextId id, bool suspended)`、`Status InputSystem::LoseCapture(ContextId id)`。连接、断连和设备起始状态使用任务 3 的 Submit。测试夹具显式赋焦，未路由的样本仅更新共享设备状态。

- [x] **红灯用例**　`InputLifecycle.FirstTermination` 上步已持有指针和 E，依次丢捕获、失焦、最小化。恢复步断言 `ASSERT_EQ(step.Changes().size(), 2U);` 并逐项比对 CaptureLost、FocusLost。对照直接暂停的 SessionSuspended、先正常释放、抵消期间暂停、待交付的新按下和 Delta 被丢弃。
- [x] **红灯用例**　`InputLifecycle.ReconnectHeld` 两手柄和 E 共同按下，断开一个后 `EXPECT_TRUE(step.Held(interact));`，仅最后来源断连产生 DeviceDisconnected。复用相同 ID 并带按住按钮和偏转轴重连，先释放与回中才允许触发。编辑器持焦时手柄不得交给游戏。
- [x] **验证红灯**　`Invoke-InputCheck 'PanguInputTests[.]InputLifecycle[.]'` 应缺少生命周期处理。
- [x] **实现清理**　按宿主顺序处理路由与生命周期，记录原接收者，配对释放清旧贡献。捕获丢失仅影响关联指针。普通失焦保留原始输入、动作变化和 Delta。暂停与最近已交付状态对照，仅保留首次结束及原顺序，其余仍持续者统一取消。清空所有贡献和原始队列，不清映射与优先级。重获焦点时同样执行释放和回中门槛。
- [x] **验证绿灯**　重跑上述命令并检查失焦后注入的编辑器事件、合成释放均不进入游戏，恢复首步先结束旧状态再接收新按下。
- [x] **提交**　`git commit -m "feat: 按焦点和设备生命周期清理持续输入"`

### 任务 6　主触点分组与系统取消

**文件**　新增 `I/Private/TouchRouting.cpp`、`T/TouchTests.cpp`。修改 `I/Private/{InputSystem,InputContext,InputLifecycle}.cpp`、`I/CMakeLists.txt`、`T/CMakeLists.txt`。

**接口**　复用 `InputSystem::Submit(Event, std::optional<ContextId>)`。触点以设备及接触 ID 标识，Event 区分 Begin、Move、End、Cancel 和由触摸合成的鼠标事件。动作控件为 `Touch.Primary`。

- [x] **红灯用例**　`InputTouch.PrimaryGroup` 验证第二指、主指离开后新增手指、移动与合成鼠标均不增加次数，全部离开后再按可触发。后台恢复拒绝无 Begin 的旧移动。真实附加触点始终保留在原始序列中。
- [x] **红灯用例**　`InputTouch.CancelPending` 输入首指、另一动作、E、首指取消，检查另一动作在前，`EXPECT_EQ(step.PressCount(interact), 1U);`、Held 真、Released 假。插入 E 释放则 Held 假、Released 真，均无 Canceled。仅首指立即取消为零次，跨步取消已交付的最后来源只产生 SystemCanceled。
- [x] **验证红灯**　`Invoke-InputCheck 'PanguInputTests[.]InputTouch[.]'` 应出现待交付计数或顺序差异。
- [x] **实现分组与撤销**　跟踪组内全部触点，不晋升。仅保存本次待交付区间所需的贡献变化及原求值位置。删除被取消的未交付接触贡献，从区间初态重算受影响动作，其他来源沿用原路由与映射。已交付贡献在取消处撤销。原始 Begin 与 Cancel 不删，暂停按任务 5 清空。
- [x] **验证绿灯**　重跑上述命令，连同任务 4、5 的测试核对七种取消原因均有断言。
- [x] **提交**　`git commit -m "feat: 处理主触点分组与未交付触摸取消"`

### 任务 7　Module 声明数据和卸载前保护

**文件**　修改 `M/Public/{RegistrationContext,ModuleManager}.h`、`M/Private/{RegistrationContext,ModuleManager}.cpp`、`H/Public/EngineHost.h`、`H/Private/EngineHost.cpp`、`Tests/Module/CMakeLists.txt`、`wiki/core/{module-api,module-registration-lifetime}.md`。新增 `M/Public/ModuleUse.h`、`Tests/Module/ModuleUseTests.cpp`、`wiki/decisions/0027-module-declaration-use.md`，更新 `wiki/decisions/README.md`。

**接口**　扩展现有 `RegisteredDeclaration`，用 `DeclarationId Kind` 和自有字节向量保存可复制数据。新增 `Status RegistrationContext::DeclareData(DeclarationId id, DeclarationId kind, std::span<const std::byte> data, std::string_view displayName)`。新增 `Result<ModuleUse> ModuleManager::AcquireUse(ModuleHandle handle) const` 和 `Result<module::ModuleUse> EngineHost::AcquireModuleUse(module::ModuleId owner) const`。ModuleUse 是仅移动的 RAII 使用凭证，独立于 CodePin 和 ScopeBorrow。

- [x] **红灯用例**　`ModuleUse.Admission` 在已有可卸载候选上获取两份凭证并移动一份，断言 `EXPECT_FALSE(manager.BeginUnload(handle, report));`、错误 kDependencyInUse、状态 Active，仍能新取业务 Pin。释放一份仍拒绝，最后一份退出后可卸载，旧句柄不能重新获取。另测普通 CodePin 原有清理语义不变。
- [x] **红灯用例**　`ModuleUse.DeclarationTransaction` 用临时字节提交声明，改变源缓冲后验证快照仍有原数据。失败事务无残留，同一 ID 冲突，第 256 项成功、第 257 项失败，撤销后回收。
- [x] **验证红灯**　将新文件接入 PanguModuleUnitTests，运行 `Invoke-InputCheck 'PanguModuleUnitTests[.]ModuleUse[.]' PanguModuleUnitTests` 应缺少声明与凭证接口。
- [x] **实现声明**　复用 Declare 的预算、冲突检查、错误锁存和 Pending 提交路径，字段追加在聚合末尾。失败不发布，撤销随原记录移除，不引入 Input 依赖。
- [x] **实现接纳保护**　获取限 Active 和开放的业务入口。与 BeginUnload 的前置判断按现有 Manager 串行契约同步，在调用 ScopeRuntime::BeginUnload 前拒绝仍被使用的可卸载记录。按记录身份持有独立计数，凭证释放不触发清理。整体关闭禁止新获取，宿主先排空输入会话。未释放时返回可重试 Busy，保留既有常驻、显式依赖和关停顺序。在 ModuleUse.Admission 中补充整体关闭重试断言。ADR 记录凭证、CodePin 和 ScopeBorrow 的差异及释放顺序。
- [x] **验证绿灯**　重跑上述命令，再运行 `Invoke-InputCheck '^PanguModule' PanguTestsFull`，确认已有卸载、重入及 Shutdown 用例通过。
- [x] **提交**　`git commit -m "feat: 支持事务声明数据与模块卸载前使用保护"`

### 任务 8　动作集合与会话初始化

**文件**　新增 `I/Public/{ActionSet,InputSession}.h`、`I/Private/{ActionSet,InputSession}.cpp`、`T/SessionTests.cpp`。修改 `I/CMakeLists.txt`、`I/Private/InputModule.cpp`、`T/CMakeLists.txt`。

**接口**　`Status DeclareActionSet(module::RegistrationContext& registration, module::DeclarationId id, std::span<const ActionDefinition> actions)`。使用任务 7 的数据声明，固定 Kind 区分动作集合，ID 由各 Module 独立提供。`Result<InputSession> OpenSession(const engine::EngineHost& host, InputSystem& system, std::span<const MappingContext> mappings, std::span<const MappingActivation> initial)`。仅移动的 InputSession 持有使用凭证及上下文，以 `ContextId Context() const` 访问，析构先清上下文再释放保护，宿主和 system 须保活。

- [x] **红灯用例**　`InputSession.Ownership` 用真实 Game/Plugin 测试 Module 各贡献一个集合，其中一个含 300 个动作，检查声明增量为 2。显式依赖引用不重复登记。集合内和跨集合重复同类型键均失败，诊断含双方所有者和键。无绑定动作查询为默认值。
- [x] **红灯用例**　`InputSession.Rollback` 让未激活映射引用未知键、错误值类型或行为，断言 `EXPECT_FALSE(OpenSession(host, system, mappings, initial));` 且可立即清理。替换合法集合后新会话从零开始。通过可直接操作 Manager 的测试夹具验证映射停用前后均拒绝卸载，重新激活仍可触发，清理后卸载、重新登记变更的集合并重验。
- [x] **验证红灯**　注册 `PanguInputIntegrationTests`（area input、integration、precommit）并运行 `Invoke-InputCheck 'PanguInputIntegrationTests[.]InputSession[.]' PanguInputIntegrationTests`，应缺少集合入口。
- [x] **实现注册与汇总**　Input 仅向下连接 Module 与 EngineHost 及其基础依赖，CMake 传递链接与运行时声明保持一致。集合编码只存拥有型键、类型与行为，注册不创建会话。通过 EngineHost::InspectDeclarations 取本域快照，按当前 Active 所有者取得使用凭证，拒绝同一 Owner 多集合。将汇总校验和取得保护拆成共用内部路径，Manager 夹具复用它，无须在 EngineHost 暴露管理器。先校验全部登记映射与初始 ID，再建上下文，失败逆序释放。未登记且初始列表空时允许启动。
- [x] **验证绿灯**　重跑上述命令，检查两个会话共享所有者时，只有最后一个结束才解除保护。
- [x] **提交**　`git commit -m "feat: 汇总模块动作集合并校验游戏输入会话"`

### 任务 9　将步视图借给 World

**文件**　修改 `A/Public/WorldInput.h`、`A/Private/WorldInput.cpp`、`A/CMakeLists.txt`、`A/Private/{ApplicationModule,GraphicsApplication}.cpp`、`Source/Runtime/ProjectHost/{ProjectLaunch.cpp,AndroidGame.cpp,IOSApplication.mm}`、`Projects/OriginGame/Tests/DoorTrajectoryTests.cpp`、`Tests/SceneGraph/EditorHostTests.cpp`、`T/CMakeLists.txt`，新增 `T/WorldInputTests.cpp`。

**接口**　保留 `std::optional<SimulationInput> ReadSimulationInput(ecs::World& world) noexcept`，在 SimulationInput 末尾加 `std::optional<input::StepView> Actions`。新增 `Result<bool> AdvanceInputSimulation(ecs::World& world, double deltaSeconds, input::InputSystem& system, input::ContextId id) noexcept`，和旧 AdvanceSimulation 共用一次 Progress 的内部路径。

- [x] **红灯用例**　`WorldInputStep.SharedView` 两个 ECS 系统反复读取同一步 PressCount、Changes 和 RawEvents，断言两者均读到两次按下。第一个系统提交映射修改，第二个仍见旧状态，下步见新状态且无重复事件。推进后 `EXPECT_FALSE(ReadSimulationInput(world).has_value());`。覆盖嵌套借用拒绝、退出返回 false 和错误路径释放。
- [x] **验证红灯**　新增独立的 `PanguWorldInputTests` 集成目标，运行 `Invoke-InputCheck '^PanguWorldInputTests[.]' PanguWorldInputTests`，应缺少新入口。
- [x] **实现桥接**　Application 声明并传播 Input 依赖。在所列宿主与测试的显式 Query 列表中补入 `input::QueryInputModule`，同步调整固定数组长度，避免与生成 Catalog 重复登记。进入 Progress 前 BeginStep，退出后清除 World 借用并 EndStep，所有返回路径恢复状态。现有 QueueLocalTransform 的提交顺序不变。新入口不同时解释 Keys，旧入口不构造新动作。不要将此目标链接到独立无窗口夹具。
- [x] **验证绿灯**　重跑上述命令，再运行 `Invoke-InputCheck '^(SceneGraph[.]OriginGameDoor|PanguSceneEditorCoreTests[.])' PanguTestsFull`，确认过渡期未改变旧行为。
- [x] **提交**　`git commit -m "feat: 在同步模拟步借用游戏输入快照"`

### 任务 10　项目登记、共享 Recipe 与宿主 Cook

**文件**　新增 `I/Public/InputManifest.h`、`I/Private/Content/{InputRecipe.h,InputRecipe.cpp}`、`B/Private/{InputCook.h,InputCook.cpp}`、`Tests/BuildTools/PanguBuildTool/InputCookTests.cmake`、`T/RecipeTests.cpp`。修改 `B/Private/{ProjectManifest.h,ProjectManifest.cpp,Main.cpp}`、`B/CMakeLists.txt`、`cmake/PanguPlugins.cmake`、`I/CMakeLists.txt`、`T/CMakeLists.txt`、`Tests/BuildTools/PanguBuildTool/CMakeLists.txt`。

**接口**　任务 2 的 content 命名空间增加 `std::expected<std::vector<std::byte>, MappingError> EncodeRecipe(const MappingContext& mapping)`、`std::expected<MappingContext, MappingError> DecodeRecipe(MappingId expected, std::span<const std::byte> bytes)`。工具入口 `std::expected<void, std::string> pg::build::CookInput(const InputCookRequest& request)` 对应 `PanguBuildTool input-cook --project <Project.toml> --id <32hex> --output <file> --depfile <file>`。

- [x] **红灯用例**　将 RecipeTests.cpp 加入 PanguInputCodecTests。`InputRecipe.RoundTrip` 比较 DecodeSource 与 DecodeRecipe 产生的全部绑定和顺序，断言 `EXPECT_FALSE(DecodeRecipe(otherId, bytes));`，另测截断、未知版本、损坏类型、尾随数据。注册根 `Input.Cook` 和工具独立图 `InputCook`，共用脚本，验证中文空格路径、无声明兼容、零 ID、跨 Scene/Prefab 重复 ID、规范化冲突、越界和未激活的坏源文件。未知动作键但结构正确必须 Cook 成功。
- [x] **验证红灯**　`Invoke-InputCheck 'InputRecipe[.]|^Input[.]Cook$' PanguTestsFull`，应缺少 Recipe 接口或 CLI。
- [x] **实现清单**　沿用 ProjectManifest 的路径认领与 ID 集合，扩展 `[assets].inputMappings`。初始项使用 `[input]` 表的 `initialMappings = [{id = "00000000000000000000000000003000", priority = 0}]`，有序、ID 已登记、不可重复。生成项目描述时保留有序初始项与登记路径，不按目录扫描。在 `I/Public/InputManifest.h` 定义 `pg::input::InputManifest`，只依赖标准库及映射值类型。工具新增输入清单读取入口 `std::expected<pg::input::InputManifest, std::string> ReadInputManifest(const std::filesystem::path& manifest)`，返回登记项与初始项。
- [x] **实现工具**　仿照 PanguSceneCookCore，在独立工具图编译普通静态目标 PanguInputCookCore，仅编译纯数据源，更新工具缓存输入列表。Recipe v1 使用严格解析的 CBOR 对象，包含固定标识 `PGINPUT`、独立 recipeVersion、ID 和规范化映射数据，禁用异常并在解码后调用 Validate。按 ID 只读目标源文件，成功后原子发布，depfile 列出清单与该源文件，不读取目标游戏库或生成 Action Schema。
- [x] **验证绿灯**　重跑上述命令，核对失败时不替换有效 Recipe，错误指向资源和绑定。额外运行 `Invoke-InputCheck '^SceneCook[.]WorkspaceParity$' PanguTestsFull`。
- [x] **提交**　`git commit -m "feat: 登记项目输入映射并生成版本化配方"`

### 任务 11　增量构建、部署映射与正式包过滤

**文件**　新增 `cmake/CookInputAsset.cmake`、`I/Private/Content/{InputIndex.h,InputIndex.cpp}`、`T/Deployment.cmake`、`T/Fixtures/Deployment/Project.toml`。修改 `B/Private/{Main.cpp,InputCook.h,InputCook.cpp,RenderAssetDeployment.cpp,RenderAssetPayload.cpp}`、`B/CMakeLists.txt`、`I/CMakeLists.txt`、`cmake/{PanguPlugins.cmake,PanguRenderAssets.cmake,StageRenderAssets.cmake.in,PanguRuntimeDeployment.cmake,PanguProject/CMakeLists.txt}`、`T/CMakeLists.txt`。

**接口**　新增 CLI `PanguBuildTool input-index --project <Project.toml> --root <CompiledAssets> --output <index>`。输出 `Input/<id>.input.recipe` 与 `Input/index.json`。索引含 version=1、有序 initialMappings 和按 ID 排序的 entries（id、相对 path、digest）。共享 `std::uint64_t RecipeDigest(std::span<const std::byte> bytes) noexcept`，采用 FNV-1a 64 位并写为 16 位小写十六进制，仅作内容一致性检查。发布层沿用原有归属和 SHA256 校验。

- [x] **红灯用例**　注册 full 集成测试 `Input.Deployment`。复用 `Tests/SceneGraph/SceneProjectFixture.cmake` 的独立 Project 构建入口，在测试目录生成项目副本，使用 Deployment/Project.toml 放两份映射和未登记的同后缀文件，初建、空构建、只修改第一份、保留 ID 改路径、移除登记、删最后一份分别执行部署。断言 `if(NOT beforeSecond STREQUAL afterSecond)` 时报告第二份被多余重建，另检查构建日志中 Cook 调用次数依次为 2、0、1。正式包禁止登记源，开发源、未登记文件和其他资产保留。
- [x] **验证红灯**　`Invoke-InputCheck '^Input[.]Deployment$' PanguTestsFull` 应报告缺少已登记的部署成员。
- [x] **接线**　在 Game 构建为每个 ID 生成单独输出及 depfile，索引依赖输出集合和初始项。改变清单触发重配置。将产物纳入 PANGU_COMPILED_ASSET_FILES 和对应依赖，给 StageRenderAssets、目的地校验和 HasCompleteRenderAssetPayload 同步增加 `input` 与 `input-index` 分派，防止 Input 成员被当作纹理。Editor 仅保留源登记信息，坏映射不得阻止编辑预览。无映射时不要求索引。
- [x] **发布**　从 PanguRuntimeDeployment 收集的正式资源列表中按规范化精确路径剔除登记源，勿按扩展名全局排除。验证索引只引用预期成员，沿用现有发布归属清理陈旧产物。人工改过的目的地拒绝覆盖并保留。移动正式包过滤在各自打包入口补验。
- [x] **验证绿灯**　重跑上述命令，核对改路径后 ID 不变、删除最后项后无旧索引或 Recipe、人工改写时部署失败且文件内容不变。
- [x] **提交**　`git commit -m "feat: 增量部署输入配方并排除已登记映射源"`

### 任务 12　无窗口独立 Project 与源文件、部署结果对照

**文件**　新增 `I/Public/InputAssets.h`、`I/Private/InputAssets.cpp`、`T/{ParityTests.cpp,IndependentProject.cmake}`、`T/Fixtures/InputProject/{Project.toml,CMakeLists.txt,Main.cpp}`、`wiki/runtime/input.md`。修改 `I/CMakeLists.txt`、`T/CMakeLists.txt`、`Tests/Renderer/Acceptance/{BuildProject,Headless}.cmake`、`Tests/README.md`、`wiki/README.md`、`wiki/foundation/build-system.md` 和本计划。

**接口**　定义 `MappingBundle`，拥有映射列表和初始项。提供 `Result<MappingBundle> LoadSources(const InputManifest& manifest, const ReadAsset& read)` 和 `Result<MappingBundle> LoadRecipes(const InputManifest& manifest, const ReadAsset& read)`。InputManifest 是任务 10 在 `I/Public/InputManifest.h` 定义的纯数据类型，登记 ID、路径和初始项由宿主传入，ReadAsset 是 `std::function<Result<std::vector<std::byte>>(std::string_view)>`，参数为相对路径。将结果传给任务 8 的 OpenSession。

- [x] **红灯用例**　`InputParity.SameSteps` 分别从源和实际 Cook 产物加载，输入相同的 WASD、斜向摇杆、扳机、热插拔、两次 E、触摸取消、映射切换与步边界。逐步断言 `EXPECT_EQ(source.PressCount(interact), cooked.PressCount(interact));`，对照 RawEvents、Changes 的顺序与原因、Held、Value 和 Delta。源文件改动后重开可见，原会话不变。
- [x] **红灯用例**　`InputParity.RejectsBrokenDeployment` 覆盖索引缺项、多项、错 ID、重复、越界、版本、摘要、成员结构错误及未激活映射错误。用读取记录断言 `EXPECT_EQ(sourceReadCount, 0U);`，未知版本提示重新 Cook。另测缺省项目、仅工具/预览不访问输入资源。
- [x] **验证红灯**　将对照测试接入任务 8 的目标，使用 `PANGU_BUILD_TOOL_EXECUTABLE` 的真实 input-cook 与 input-index 生成测试目录内的素材，注册 `Input.IndependentProject`，运行 `Invoke-InputCheck 'InputParity[.]|^Input[.]IndependentProject$' PanguTestsFull`，应缺少加载入口或无法独立消费 Input。
- [x] **实现加载**　从同一纯数据头共享 InputManifest，不让公共头依赖 BuildTools。按清单核对索引和初始项，再对每项先验摘要、身份、版本与结构，全部成功才发布 bundle。源加载走任务 2 的解码器，每次重新读盘。错误通过项目诊断通道保留资源、绑定位置和原因。无登记且无初始项直接返回空 bundle。
- [x] **实现独立验收**　按 [现有独立夹具](../../../Tests/Renderer/Acceptance/BuildProject.cmake) 在隔离目录构建 HEADLESS 消费者，显式链接 `Pangu::Input` 和所需底层能力，注册 Query，启动会话、执行合成输入并正常清理。分别运行支持的 Modular 和 Monolithic 组合。检查目标的编译依赖、链接和实际加载模块，排除 Renderer、Window 和平台图形依赖。原 Renderer.Headless 无 Input 要求仍能独立通过。嵌套构建标记 subprocess、nested-build，使用仓库作业预算。
- [x] **验证绿灯**　重跑上述命令，再运行下面的阶段验收。把实际支持范围、失败处理、资源格式和调用顺序写入 wiki 并链接 ADR。记录命令、源码 tree、实际计数、未验收项与关键提交。按仓库规则归档必要结论，通过评审且无运行任务依赖后清理本计划的临时目录。
- [x] **提交**　`git commit -m "feat: 验证无窗口项目与输入映射两条加载路径"`

## 阶段验收与记录

在 Windows 仓库根执行。先用 `ctest --preset windows-full -N -R 'Input|Renderer[.]Headless|SceneGraph[.]OriginGameDoor'` 核对发现清单。逐项检查所有命名测试确实执行，缺目标、零匹配、意外跳过或进程失败均不能记为通过。

```powershell
Invoke-InputCheck '^(Pangu(Input|WorldInput|Module).*Tests[.]|Input[.]|Renderer[.]Headless$|SceneGraph[.]OriginGameDoor$|SceneCook[.]WorkspaceParity$)' PanguTestsFull
cmake --workflow --preset windows-precommit
```

在 Ubuntu 和 macOS 分别从共享源码根运行 `cmake --preset linux-tests`、`cmake --build --preset linux-full --target PanguTestsFull`、`ctest --preset linux-full -R '^(Pangu(Input|WorldInput).*Tests[.]|Input[.]|Renderer[.]Headless$)' --no-tests=error --output-on-failure`，Mac 将 linux 换成 macos。使用 `ssh -o BatchMode=yes moozen-ubuntu` 与 `ssh -o BatchMode=yes moozen-macos`，根目录分别为 `/home/moozen/WindowsGit/PanguEngine` 和 `/Users/moozen/WindowsGit/PanguEngine`。由 preset 选择隔离 BuildRoot。移动 Query 接线变更按 [构建系统测试](../../../Tests/BuildSystem/README.md) 做 Android、iOS 宿主编译和最终链接，单列证据。

| 范围 | 当前状态 | 完成判据 |
| --- | --- | --- |
| 任务 1–6 | 已通过 | 合成序列、类型约束、取消和确定性通过 |
| 任务 7–9 | 已通过 | 声明回滚、卸载前保护、World 借用及旧入口回归通过 |
| 任务 10–12 | 已通过 | 工具、部署、无窗口两种链接模式和源/Recipe 对照通过 |
| 跨平台与静态检查 | 已分平台验证，限制见下表 | 分宿主记录构建、链接、运行及检查范围，不以合成事件代替真机 |

### 第一阶段验收记录（2026-12-19）

本阶段以 `b04c60a`（tree `9b4f2a2085bd9c59a3deed9c0801127845f30bdf`）为跨平台验收基准。表内各轮独立记录，未放宽超时、禁用版本锁或跳过失败用例。实现范围与使用约束见 [Input](../../../wiki/runtime/input.md) 和 [ADR-0027](../../../wiki/decisions/0027-module-declaration-use.md)。

| 执行宿主与目标 | 命令和实际结果 |
| --- | --- |
| Windows x64 | 按上文配置、构建 `PanguTestsFull`、核对发现清单并筛选，144/144 通过。早期 `956ba00` 启动的首轮在源码修订期间运行，143/144，门轨迹独立项目的 Scene Cook 临时路径达到 260 字符。在原夹具复现并修复后，门轨迹、Input.Cook、SceneCook.WorkspaceParity 3/3 通过。 |
| Windows 预提交与增量 | `cmake --workflow --preset windows-precommit` 首次 527/528，MetaClang.AcceptsCompatibleClang 超时。错开重型构建后按原命令重跑 528/528 通过。`cmake -Dcase=Incremental -P Tests/BuildSystem/ProjectContracts/Run.cmake` 通过，含工具缓存失效和恢复。 |
| Ubuntu x64 | 按上文在挂载目录配置、构建、运行。首次配置补设 `LLVM_ROOT=/opt/llvm-23.1.0` 后触发 libc++ 的 `char_traits<std::byte>` 编译错误，修复后编解码 14/14。首次筛选 58/60，两个嵌套项目在共享源码变更期间被 Git 版本锁拒绝。固定验收基准后 59/60，`Input.Deployment` 达 1800 秒上限，首次单跑仍超时。串行刷新 Git 文件状态后按相同预设用 `-R '^Input[.]Deployment$'` 复验 1/1 通过（436.26 秒），覆盖大小写敏感目录。 |
| macOS | 按上文从共享源码构建。首次两轮在 Foundation、Log 的 GoogleTest 发现阶段超时。冷启动列举用例耗时 5.85 秒和 8.24 秒，重复列举均低于 0.01 秒。对已注册的测试程序执行 `--gtest_list_tests` 预热后，原筛选 58/60，独立项目和部署在同机交叉编译期间超时。串行以 `ctest --preset macos-full -R '^Input[.](Deployment\|IndependentProject)$' -j1 --no-tests=error --output-on-failure` 复验 2/2 通过（660.35 秒、992.66 秒）。 |
| Windows → Android arm64 | 按 [MobileLink](../../../Tests/BuildSystem/README.md) 的 `android-arm64` 流程以 Monolithic、Modular 分别配置、构建和执行 `CrossCompileTests.cmake`，两种模式的真实宿主与业务最终链接、架构、Query 检查通过。`cmake -P Tests/BuildSystem/ProjectIntegration/Android/AndroidPackageTests.cmake` 通过，覆盖 Debug APK、映射源过滤与编译产物。 |
| macOS → iOS arm64 | 从共享源码目录按 `ios-arm64` 流程构建 Monolithic、Modular 并分别执行 `CrossCompileTests.cmake`。两种模式均通过真实 Runtime、业务宿主和 ECS 最终链接、目标平台、架构、Query 和应用包成员检查。 |

两个 Unix 宿主均从规定的共享源码目录工作，使用各自本地 BuildRoot。SSH 命令临时设置 `GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.autocrlf GIT_CONFIG_VALUE_0=true`。串行复验先在各子模块和仓库执行 `git status --porcelain --untracked-files=no` 刷新文件状态，不修改版本锁。Windows NTFS 另在启用 8.3 短名的卷复验输出别名冲突和登记路径保护，未实测 UNC。

关键提交包括 `7d22549`、`20facea`、`a1108cb`、`c3493f4`、`c440c5b`、`3eb55c8`（类型、校验、求值、事务与生命周期），`70e5e77`、`f14f58b`、`d3e557d`（卸载保护、会话、World 准入），`a5fe4b2`、`d9dd652`、`1875755`、`b04c60a`（Cook、部署、双路径与跨平台修复）。无窗口项目自带 `main` 注册 Query，原 Headless 入口单独回归。

改动的自有 C++ 按任务执行格式检查和实际编译数据库的定向 clang-tidy，移动入口在 Windows 做格式检查并由各自工具链编译。Windows 仍有既有尾逗号、图形和编辑器代码、MSVC 系统头诊断及 SDK 链接提示。Ubuntu 初次缺少模块映射，完整构建后对 InputRecipe、InputAssets、RecipeTests 和 ParityTests 复跑 clang-tidy 成功，仍有 ModuleIdentity.h 三条提示及两处测试尾逗号提示。移动端未安装或运行设备程序，未验证签名、原生事件或实窗 PIE。现有 Keys 入口按第二阶段计划迁移。

### 整分支评审与定向复验

整分支评审覆盖 `4d86f72..801d548`。修复 `286bf2e`（tree `4736a7a572f3f2e864e55c73a0444aa2ef05fcb6`）已通过限定范围复审。极限缩放的旧实现能在相反位移抵消时产生 NaN。现用 double 完成 Delta 缩放与累计，只有发布到 float 时才对超出表示范围的分量使用同号最大有限值。新增回归还覆盖所有者凭证获取中途失败、跨步优先级竞争、动作键所有权、诊断原因和工作线程内释放。

- Windows 重建 Input、Codec、Integration 和 ModuleUnit 测试，极限缩放测试先复现失败，修复后定向 56/56 通过。全部改动 C++ 文件通过 clang-format，九个相关翻译单元完成 clang-tidy 检查和修正。两轮 `cmake --workflow --preset windows-precommit` 均为 529/530，首轮 MetaClang 的 Automatic、ValidationFailureRetries 超时，次轮这组通过而 LogInitializationFailures 的 minimum-stack 超时。保持原时限运行 `ctest --preset windows-precommit -j 1 --no-tests=error --output-on-failure`，530/530 通过。并发时的间歇性超时仍需关注。
- Ubuntu 和 macOS 使用各自 full 构建预设重建上述目标及 WorldInput 测试，按 `^(Pangu(Input|WorldInput).*Tests[.]|PanguModuleUnitTests[.]ModuleUse[.])` 过滤，各 60/60 通过。Ubuntu 复查 RecipeTests 和 ParityTests，两处新增尾逗号诊断已消除，仅余既有 ModuleIdentity.h 提示。这一轮未重跑独立项目、部署及交叉链接，上表这些专项的实测版本仍为 `b04c60a`。
- 后续将通过实际编辑器入口验证登记了坏映射时仍可预览。当前空清单读取计数只证明空项目零读取。逐事件暂存向量是否复用，留待高频输入性能测量后决定。

## 后续里程碑与依赖

各阶段开始前根据上一阶段的真实接口另写实施计划。按规格顺序交付，缺少设备或签名条件的项保留未验收记录，其他工作可继续。

| 阶段 | 依赖 | 交付与退出条件 |
| --- | --- | --- |
| 2 Windows / D3D12 | 1 的 Input、会话、资产与 World 桥 | 新增独立 Window，打通原生泵、窗口配置、主线程请求与迟到确认、表面代次、焦点与 IME。Game 读 Recipe，PIE 每次读源。迁移 Door、旧键盘消费者和测试后删除 Keys 入口。验证同轨迹、关闭取消、捕获重授权、真实手柄、两档缩放、独立 Project 和正式包。 |
| 3 Ubuntu Wayland / Vulkan | 2 的宿主接口与编辑器路由 | Wayland 表面、原生输入与中文 IME，Vulkan Overlay、字体与 Shader 部署。完成独立 Game、编辑器实窗、手柄、缩放、打包回归。 |
| 4 macOS / Metal | 2 的公共宿主路径及 3 验证过的跨后端绘制数据 | View/Metal layer、原生输入、IME 与 Metal Overlay，完成同等桌面流程，三桌面各测标准手柄且合计至少两个厂商。 |
| 5 Android | 1 的触摸与 Recipe，2 的会话与表面生命周期 | 沿用 RunGraphicsSession，验证正式包、主指反向、后台恢复、同步解绑、旧代次隔离及 Vulkan 重建保留进度。 |
| 6 iOS | 1 的资源和触摸、4 的 Metal 经验、5 的恢复契约 | 显示回调补齐单次模拟推进，验证 Metal layer 恢复。App 模板、打包、签名、Provisioning 和安装专项是正式包真机验收前置条件。 |

阶段二至六共同遵守[规格的完整验收清单](../specs/2026-12-16-window-input-scene-editor-design.md#分阶段交付与验收)。第一阶段完成不意味着原生输入、实窗 PIE 或任何移动真机已通过。
