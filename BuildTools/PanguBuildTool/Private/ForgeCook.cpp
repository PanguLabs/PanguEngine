#include "ForgeCook.h"
#include "GeometryOutput.h"
#include "RenderAssetInputs.h"

#include <AssetBuildTask.h>
#include <AssetScan.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <PortableAssetPath.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep

#include <handleapi.h>
#include <minwindef.h>
#include <processthreadsapi.h>
#include <synchapi.h>
#include <winbase.h>
#else
#include <cerrno>
#include <csignal>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#else
extern char** environ;
#endif
#endif

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using asset_tools::BuildInput;
using asset_tools::BuildTask;
using asset_tools::BuildTaskKind;

constexpr auto kPoll = std::chrono::milliseconds{20};
constexpr auto kMaxFileBytes = std::uint64_t{2} * 1024 * 1024 * 1024;

[[nodiscard]] std::unexpected<ddc::Error> Fail(ddc::ErrorStage stage, std::string_view key, const fs::path& path,
                                               std::string reason, ddc::ErrorCode code = ddc::ErrorCode::kInvalid)
{
    return std::unexpected(
        ddc::Error{.Stage = stage, .Path = path, .Key = std::string{key}, .Reason = std::move(reason), .Code = code});
}

[[nodiscard]] ddc::Result<ddc::Bytes> ReadBytes(const fs::path& path, ddc::ErrorStage stage, std::string_view key)
{
    std::error_code error;
    const auto length = fs::file_size(path, error);
    if (error || length == 0 || length > kMaxFileBytes)
    {
        return Fail(stage, key, path, "无法读取 Forge 二进制文件或文件大小超限");
    }
    ddc::Bytes data(static_cast<std::size_t>(length));
    std::ifstream stream(path, std::ios::binary);
    // 文件流以 char 访问任意对象的字节表示。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    if (!stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())) ||
        stream.peek() != std::char_traits<char>::eof())
    {
        return Fail(stage, key, path, "Forge 文件读取失败或读取时内容长度变化");
    }
    return data;
}

[[nodiscard]] bool WriteBytes(const fs::path& path, std::span<const std::byte> bytes)
{
    std::ofstream stream(path, std::ios::binary);
    // 文件流以 char 访问任意对象的字节表示。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    stream.close();
    return stream.good();
}

struct Workspace
{
    fs::path Directory;
    Workspace() = default;
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;
    Workspace(Workspace&&) = delete;
    Workspace& operator=(Workspace&&) = delete;
    ~Workspace()
    {
        if (!Directory.empty())
        {
            std::error_code error;
            fs::remove_all(Directory, error);
        }
    }

    [[nodiscard]] bool Open(const fs::path& parent)
    {
        std::error_code error;
        const auto base = fs::absolute(parent, error);
        if (error)
        {
            return false;
        }
        fs::create_directories(base, error);
        if (error)
        {
            return false;
        }
        static std::atomic_uint64_t sequence{};
        for (unsigned attempt = 0; attempt < 32; ++attempt)
        {
            const auto time = std::chrono::steady_clock::now().time_since_epoch().count();
            auto directory = base / ("forge-" + std::to_string(time) + "-" + std::to_string(sequence++));
#ifdef _WIN32
            if (fs::create_directory(directory, error))
#else
            if (::mkdir(directory.c_str(), S_IRWXU) == 0)
#endif
            {
                Directory = std::move(directory);
                return true;
            }
#ifdef _WIN32
            if (error)
#else
            if (errno != EEXIST)
#endif
            {
                return false;
            }
        }
        return false;
    }
};

enum class ChildOutcome : std::uint8_t
{
    kSuccess,
    kStartFailed,
    kFailed,
    kInvalidGeometry,
    kTimedOut,
    kCancelled,
};

#ifdef _WIN32
// 按 CRT 参数边界转义引号及其前面的反斜杠。
void AppendArgument(std::wstring& command, const fs::path& argument)
{
    command += L'"';
    std::size_t slashes{};
    for (const auto letter : argument.native())
    {
        if (letter == L'\\')
        {
            ++slashes;
            continue;
        }
        command.append(letter == L'"' ? (slashes * 2U) + 1U : slashes, L'\\');
        command += letter;
        slashes = 0;
    }
    command.append(slashes * 2U, L'\\');
    command += L"\" ";
}

[[nodiscard]] ChildOutcome RunChild(const std::vector<fs::path>& arguments, const fs::path& cwd,
                                    const ForgeTools& tools, std::size_t* starts)
{
    if (tools.Stop.stop_requested())
    {
        return ChildOutcome::kCancelled;
    }
    std::wstring command;
    for (const auto& argument : arguments)
    {
        AppendArgument(command, argument);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(arguments.front().c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                       cwd.c_str(), &startup, &process) == 0)
    {
        return ChildOutcome::kStartFailed;
    }
    if (starts != nullptr)
    {
        ++*starts;
    }
    CloseHandle(process.hThread);
    const auto deadline = std::chrono::steady_clock::now() + tools.Timeout;
    auto outcome = ChildOutcome::kFailed;
    while (true)
    {
        const auto wait = WaitForSingleObject(process.hProcess, static_cast<DWORD>(kPoll.count()));
        if (wait == WAIT_OBJECT_0)
        {
            DWORD status{};
            if (GetExitCodeProcess(process.hProcess, &status) != 0)
            {
                if (status == 0)
                {
                    outcome = ChildOutcome::kSuccess;
                }
                else if (status == kInvalidGeometryExitCode)
                {
                    outcome = ChildOutcome::kInvalidGeometry;
                }
            }
            break;
        }
        if (wait == WAIT_FAILED || tools.Stop.stop_requested() || std::chrono::steady_clock::now() >= deadline)
        {
            if (wait != WAIT_FAILED)
            {
                outcome = tools.Stop.stop_requested() ? ChildOutcome::kCancelled : ChildOutcome::kTimedOut;
            }
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, INFINITE);
            break;
        }
    }
    CloseHandle(process.hProcess);
    return outcome;
}
#else
[[nodiscard]] ChildOutcome RunChild(const std::vector<fs::path>& arguments, const fs::path& cwd,
                                    const ForgeTools& tools, std::size_t* starts)
{
    if (tools.Stop.stop_requested())
    {
        return ChildOutcome::kCancelled;
    }
    std::vector<std::string> strings;
    strings.reserve(arguments.size());
    for (const auto& argument : arguments)
    {
        strings.push_back(argument.native());
    }
    std::vector<char*> argv;
    argv.reserve(strings.size() + 1U);
    for (auto& argument : strings)
    {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions{};
    if (posix_spawn_file_actions_init(&actions) != 0)
    {
        return ChildOutcome::kStartFailed;
    }
    pid_t child{};
    auto setup = posix_spawn_file_actions_addchdir_np(&actions, cwd.c_str());
    if (setup == 0)
    {
        // Forge 日志属于诊断，宿主 stdout 只承载命令的结构化结果。
        setup = posix_spawn_file_actions_adddup2(&actions, STDERR_FILENO, STDOUT_FILENO);
    }
#ifdef __APPLE__
    auto* const environment = *_NSGetEnviron();
#else
    auto* const environment = environ;
#endif
    const auto spawn = setup == 0
                           ? posix_spawn(&child, arguments.front().c_str(), &actions, nullptr, argv.data(), environment)
                           : setup;
    posix_spawn_file_actions_destroy(&actions);
    if (spawn != 0)
    {
        return ChildOutcome::kStartFailed;
    }
    if (starts != nullptr)
    {
        ++*starts;
    }
    const auto deadline = std::chrono::steady_clock::now() + tools.Timeout;
    int status{};
    while (true)
    {
        const auto waited = waitpid(child, &status, WNOHANG);
        if (waited == child)
        {
            if (WIFEXITED(status))
            {
                switch (WEXITSTATUS(status))
                {
                case 0:
                    return ChildOutcome::kSuccess;
                case kInvalidGeometryExitCode:
                    return ChildOutcome::kInvalidGeometry;
                default:
                    break;
                }
            }
            return ChildOutcome::kFailed;
        }
        if (waited < 0 && errno != EINTR)
        {
            return ChildOutcome::kFailed;
        }
        if (tools.Stop.stop_requested() || std::chrono::steady_clock::now() >= deadline)
        {
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR)
            {
            }
            return tools.Stop.stop_requested() ? ChildOutcome::kCancelled : ChildOutcome::kTimedOut;
        }
        std::this_thread::sleep_for(kPoll);
    }
}
#endif

[[nodiscard]] ddc::Result<void> Run(const std::vector<fs::path>& args, const fs::path& cwd, const BuildTask& task,
                                    const ForgeTools& tools, ddc::ErrorStage stage, std::size_t* starts = nullptr)
{
    const auto failure =
        stage == ddc::ErrorStage::kValidate ? ddc::ErrorCode::kValidationUnavailable : ddc::ErrorCode::kInvalid;
    const auto outcome = RunChild(args, cwd, tools, starts);
    if (stage == ddc::ErrorStage::kValidate &&
        (outcome == ChildOutcome::kSuccess || outcome == ChildOutcome::kInvalidGeometry))
    {
        const auto completion =
            outcome == ChildOutcome::kSuccess ? kValidGeometryCompletion : kInvalidGeometryCompletion;
        std::error_code error;
        if (!fs::is_directory(fs::symlink_status(cwd / completion, error)))
        {
            return Fail(stage, task.SourceKey, args.front(), "Forge 网格验证缺少与退出状态匹配的完成凭据", failure);
        }
    }
    switch (outcome)
    {
    case ChildOutcome::kSuccess:
        return {};
    case ChildOutcome::kStartFailed:
        return Fail(stage, task.SourceKey, args.front(), "无法启动 Forge 工具", failure);
    case ChildOutcome::kFailed:
        return Fail(stage, task.SourceKey, args.front(), "Forge 工具退出失败", failure);
    case ChildOutcome::kInvalidGeometry:
        return Fail(stage, task.SourceKey, args.front(),
                    stage == ddc::ErrorStage::kValidate ? "Forge 网格内容无效" : "Forge 工具退出失败");
    case ChildOutcome::kTimedOut:
        return Fail(stage, task.SourceKey, args.front(), "Forge 工具运行超时", failure);
    case ChildOutcome::kCancelled:
        return Fail(stage, task.SourceKey, args.front(), "Forge 工具运行已取消", failure);
    }
    std::unreachable();
}

[[nodiscard]] ddc::Result<void> CheckTools(const BuildTask& task, const ForgeTools& tools, ddc::ErrorStage stage)
{
    const auto failure =
        stage == ddc::ErrorStage::kValidate ? ddc::ErrorCode::kValidationUnavailable : ddc::ErrorCode::kInvalid;
    if (tools.Stop.stop_requested())
    {
        return Fail(stage, task.SourceKey, {}, "Forge 任务已取消", failure);
    }
    const auto observed = LoadForgeTools(tools.AssetTool, tools.Converter, tools.Patch);
    if (!observed)
    {
        return Fail(stage, task.SourceKey, observed.error().Path, observed.error().Reason, failure);
    }
    if (observed->Fingerprint != tools.Fingerprint || task.Fingerprint != tools.Fingerprint)
    {
        return Fail(stage, task.SourceKey, {}, "Forge 实际工具指纹与任务构建键不一致", failure);
    }
    return {};
}

[[nodiscard]] const BuildInput* FindSource(const BuildTask& task)
{
    const auto source =
        std::ranges::find_if(task.Inputs, [&](const auto& input) { return input.File.Key == task.SourceKey; });
    return source == task.Inputs.end() ? nullptr : &*source;
}

[[nodiscard]] bool ValidRelative(const fs::path& path)
{
    return !path.empty() && !path.has_root_path() && path == path.lexically_normal() &&
           std::ranges::all_of(path, asset::detail::IsPortableAssetComponent);
}

[[nodiscard]] ddc::Result<void> StageInputs(const BuildTask& task, const BuildInput& source, const fs::path& root,
                                            const fs::path& manifest)
{
    std::error_code error;
    std::ofstream declared(manifest, std::ios::binary);
    for (const auto& input : task.Inputs)
    {
        if (&input != &source &&
            (task.Kind != BuildTaskKind::kMesh || input.File.Role != asset_tools::FileRole::kAuxiliary))
        {
            continue;
        }
        const auto& relative = input.RelativePath;
        const auto file = root / relative;
        if (!ValidRelative(relative))
        {
            return Fail(ddc::ErrorStage::kGenerate, task.SourceKey, relative, "Forge 输入路径超出任务根");
        }
        fs::create_directories(file.parent_path(), error);
        if (error || fs::exists(file, error) || error || !WriteBytes(file, input.Bytes))
        {
            return Fail(ddc::ErrorStage::kGenerate, task.SourceKey, relative, "无法暂存 Forge 任务输入");
        }
        if (&input != &source)
        {
            const auto encoded = relative.generic_u8string();
            declared << std::string(encoded.begin(), encoded.end()) << '\n';
        }
    }
    declared.close();
    if (!declared)
    {
        return Fail(ddc::ErrorStage::kGenerate, task.SourceKey, manifest, "无法写入 Forge 外部缓冲声明");
    }
    return {};
}

[[nodiscard]] std::uint32_t UInt32(std::span<const std::byte> data, std::size_t offset, bool bigEndian = false)
{
    std::uint32_t value{};
    unsigned index{};
    for (const auto byte : data.subspan(offset, 4))
    {
        value |= std::to_integer<std::uint32_t>(byte) << (8U * (bigEndian ? 3U - index : index));
        ++index;
    }
    return value;
}

[[nodiscard]] bool Match(std::span<const std::byte> data, std::string_view signature)
{
    return data.size() >= signature.size() &&
           std::ranges::equal(data.first(signature.size()), std::as_bytes(std::span{signature}));
}

[[nodiscard]] bool TextureOutput(const BuildTask& task, std::span<const std::byte> data)
{
    const auto* source = FindSource(task);
    if (source == nullptr || source->Bytes.size() < 24 || !Match(source->Bytes, "\x89PNG\r\n\x1a\n") ||
        task.Outputs.size() != 1 || task.TextureMaxSize == 0)
    {
        return false;
    }
    const auto [width, height] =
        RenderTextureExtent(UInt32(source->Bytes, 16, true), UInt32(source->Bytes, 20, true), task.TextureMaxSize);
    if (width == 0 || height == 0 || std::uint64_t{width} * height > kMaxFileBytes / 4U)
    {
        return false;
    }
    // 当前 Forge 命令生成单层 RGBA8 sRGB 纹理，无 mip 链。
    const auto payload = std::uint64_t{width} * height * 4U;
    const auto& format = task.Outputs.front().Format;
    if (task.Target == "Android" || task.Target == "iOS")
    {
        constexpr std::size_t kHeader = 64;
        // TinyKTX 为 sRGB 数据使用 GL_SRGB_ALPHA 作为格式字段。
        constexpr std::uint32_t kSrgbAlpha = 0x8C42;
        constexpr std::uint32_t kSrgb8Alpha8 = 0x8C43;
        return format == "ktx" && data.size() >= kHeader + 4U && Match(data, "\xabKTX 11\xbb\r\n\x1a\n") &&
               UInt32(data, 12) == 0x04030201 && UInt32(data, 16) == 0x1401 && UInt32(data, 20) == 1 &&
               UInt32(data, 24) == kSrgbAlpha && UInt32(data, 28) == kSrgb8Alpha8 && UInt32(data, 32) == kSrgbAlpha &&
               UInt32(data, 36) == width && UInt32(data, 40) == (height == 1U ? 0U : height) && UInt32(data, 44) == 0 &&
               UInt32(data, 48) == 0 && UInt32(data, 52) == 1 && UInt32(data, 56) == 1 && UInt32(data, 60) == 0 &&
               UInt32(data, kHeader) == payload && data.size() == kHeader + 4U + payload;
    }
    constexpr std::size_t kDx10Header = 148;
    constexpr std::uint32_t kRgba8Srgb = 29;
    // TinyDDS 固定写入 CAPS、PIXELFORMAT、MIPMAPCOUNT；二维写 HEIGHT，单行写 WIDTH。
    constexpr std::uint32_t kBaseFlags = 0x00021001;
    constexpr std::uint32_t kHeightFlag = 0x00000002;
    constexpr std::uint32_t kWidthFlag = 0x00000004;
    constexpr std::uint32_t kTextureCaps = 0x00401008;
    const auto singleRowFlag = width > 1U ? kWidthFlag : 0U;
    const auto flags = kBaseFlags | (height > 1U ? kHeightFlag : singleRowFlag);
    const auto singleRowDimension = width > 1U ? 2U : 0U;
    const auto resourceDimension = height > 1U ? 3U : singleRowDimension;
    return format == "dds" && data.size() == kDx10Header + payload && Match(data, "DDS ") && UInt32(data, 4) == 124 &&
           UInt32(data, 8) == flags && UInt32(data, 12) == height && UInt32(data, 16) == width &&
           UInt32(data, 20) == 0 && UInt32(data, 24) == 0 && UInt32(data, 28) == 1 && UInt32(data, 76) == 32 &&
           UInt32(data, 80) == 4 && Match(data.subspan(84), "DX10") &&
           std::ranges::all_of(data.subspan(88, 20), [](std::byte byte) { return byte == std::byte{}; }) &&
           UInt32(data, 108) == kTextureCaps && UInt32(data, 112) == 0 && UInt32(data, 116) == 0 &&
           UInt32(data, 120) == 0 && UInt32(data, 128) == kRgba8Srgb && UInt32(data, 132) == resourceDimension &&
           UInt32(data, 136) == 0 && UInt32(data, 140) == 0 && UInt32(data, 144) == 0;
}
} // namespace

ddc::Result<ForgeTools> LoadForgeTools(const fs::path& assetTool, const fs::path& converter, const fs::path& patch)
{
    std::array<fs::path, 3> files{assetTool, converter, patch};
    std::string fingerprint{"Forge/mesh-1/texture-resize-1"};
    for (auto& file : files)
    {
        std::error_code error;
        file = fs::absolute(file, error);
        if (error)
        {
            return Fail(ddc::ErrorStage::kMakeBuildKey, {}, file, "无法定位 Forge 指纹输入");
        }
        const auto bytes = ReadBytes(file, ddc::ErrorStage::kMakeBuildKey, {});
        if (!bytes)
        {
            return std::unexpected(bytes.error());
        }
        fingerprint += "/" + ddc::HashBytes(*bytes).ToHex();
    }
    return ForgeTools{
        .AssetTool = std::move(files.at(0)),
        .Converter = std::move(files.at(1)),
        .Patch = std::move(files.at(2)),
        .Fingerprint = std::move(fingerprint),
    };
}

ddc::Result<ddc::Bytes> RunForge(const BuildTask& task, const ForgeTools& tools, const fs::path& scratch)
{
    constexpr auto kStage = ddc::ErrorStage::kGenerate;
    if (auto verified = CheckTools(task, tools, kStage); !verified)
    {
        return std::unexpected(std::move(verified.error()));
    }
    const auto* source = FindSource(task);
    const bool mesh = task.Kind == BuildTaskKind::kMesh;
    if (source == nullptr || task.Outputs.size() != 1 || (!mesh && task.Kind != BuildTaskKind::kTexture) ||
        (mesh && (task.Outputs.front().Format != "geometry-tf" || !task.MeshSettings.empty())) ||
        (!mesh && task.TextureMaxSize == 0))
    {
        return Fail(kStage, task.SourceKey, {}, "Forge 任务输入或参数不受支持");
    }
    Workspace work;
    if (!work.Open(scratch))
    {
        return Fail(kStage, task.SourceKey, scratch, "无法创建 Forge 私有暂存目录");
    }
    const auto& directory = work.Directory;
    const auto inputs = directory / "input";
    const auto manifest = directory / "declared-buffers.txt";
    if (auto staged = StageInputs(task, *source, inputs, manifest); !staged)
    {
        return std::unexpected(std::move(staged.error()));
    }
    std::error_code error;
    if (!fs::create_directory(directory / "src", error) || !fs::create_directory(directory / "out", error))
    {
        return Fail(kStage, task.SourceKey, directory, "无法创建 Forge 转换目录");
    }
    const auto stage = mesh ? Run({tools.AssetTool, "mesh", inputs, source->RelativePath, directory / "src", manifest},
                                  directory, task, tools, kStage)
                            : Run(
                                  {
                                      tools.AssetTool,
                                      "texture",
                                      inputs / source->RelativePath,
                                      directory / "src/texture.png",
                                      std::to_string(task.TextureMaxSize),
                                  },
                                  directory, task, tools, kStage);
    if (!stage)
    {
        return std::unexpected(stage.error());
    }
    std::vector<fs::path> command{
        tools.Converter, mesh ? "-pgltf" : "-pt",
        "--input-file",  mesh ? "src/mesh.gltf" : "src/texture.png",
        "--output",      "out/",
    };
    if (!mesh)
    {
        command.emplace_back(task.Target == "Android" || task.Target == "iOS" ? "--out-ktx" : "--out-dds");
    }
    command.emplace_back("--force");
    auto* starts = tools.Statistics == nullptr ? nullptr : &tools.Statistics->ConverterStarts;
    if (auto converted = Run(command, directory, task, tools, kStage, starts); !converted)
    {
        return std::unexpected(std::move(converted.error()));
    }
    auto bytes = ReadBytes(directory / (mesh ? "out/mesh.bin" : "out/texture.tex"), kStage, task.SourceKey);
    if (!bytes)
    {
        return bytes;
    }
    auto validation = tools;
    validation.ValidationScratch = directory;
    if (auto valid = ValidateForge(task, *bytes, validation); !valid)
    {
        return std::unexpected(std::move(valid.error()));
    }
    return bytes;
}

ddc::Result<void> ValidateForge(const BuildTask& task, std::span<const std::byte> bytes, const ForgeTools& tools)
{
    constexpr auto kStage = ddc::ErrorStage::kValidate;
    if (auto verified = CheckTools(task, tools, kStage); !verified)
    {
        return verified;
    }
    if (tools.Statistics != nullptr)
    {
        ++tools.Statistics->Validations;
    }
    if (task.Kind == BuildTaskKind::kTexture)
    {
        if (!TextureOutput(task, bytes))
        {
            return Fail(kStage, task.SourceKey, {}, "Forge 纹理容器尺寸、像素格式或数据长度不一致");
        }
        return {};
    }
    if (task.Kind != BuildTaskKind::kMesh || task.Outputs.size() != 1 || task.Outputs.front().Format != "geometry-tf")
    {
        return Fail(kStage, task.SourceKey, {}, "无法验证 Forge 任务输出格式");
    }
    Workspace work;
    std::error_code error;
    const auto temp = tools.ValidationScratch.empty() ? fs::temp_directory_path(error) : tools.ValidationScratch;
    if (error || !work.Open(temp) || !WriteBytes(work.Directory / "mesh.bin", bytes))
    {
        return Fail(kStage, task.SourceKey, temp, "无法暂存待验证的 Forge 网格",
                    ddc::ErrorCode::kValidationUnavailable);
    }
    auto valid = Run({tools.AssetTool, "validate-mesh", work.Directory / "mesh.bin", "--classify"}, work.Directory,
                     task, tools, kStage);
    if (!valid && valid.error().Code == ddc::ErrorCode::kValidationUnavailable)
    {
        return valid;
    }
    auto verified = CheckTools(task, tools, kStage);
    if (!verified)
    {
        return verified;
    }
    return valid;
}
} // namespace pg::build
