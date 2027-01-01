#include "PreviewWorker.h"

#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AuthorProject.h>
#include <ContentSha256.h>
#include <EditorAssetIndex.h>
#include <PanguPlatform.h>
#include <PreviewBuildQueue.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if PG_PLATFORM_WINDOWS
#include <type_traits>
#include <windows.h> // IWYU pragma: keep
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#if PG_PLATFORM_MACOS
#include <crt_externs.h>
#include <sys/event.h>
#else
#include <sys/inotify.h>
#endif
#endif

namespace pg::editor
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
using asset_tools::AssetPathUtf8;
using asset_tools::FormatAssetId;
using asset_tools::ProductId;
using Clock = std::chrono::steady_clock;
using Output = std::expected<std::string, std::string>;
constexpr std::size_t kOutputLimit = std::size_t{8} * 1024 * 1024;
constexpr std::size_t kDiagnosticLimit = 4096;
constexpr std::size_t kManifestLimit = std::size_t{64} * 1024 * 1024;

// 工具标准输出是严格的 JSON 协议。转换器可在成功时向标准错误输出日志，两路都必须排空。
struct ToolOutput
{
    std::string Reply;
    std::string Diagnostic;

    [[nodiscard]] bool WithinLimit() const noexcept { return Reply.size() + Diagnostic.size() <= kOutputLimit; }

    [[nodiscard]] Output Finish(int code) &&
    {
        if (code == 0)
        {
            return std::move(Reply);
        }
        const auto& detail = Diagnostic.empty() ? Reply : Diagnostic;
        return std::unexpected(std::format("PanguBuildTool ({}): {}", code, detail.substr(0, kDiagnosticLimit)));
    }
};

#if PG_PLATFORM_WINDOWS
// Win32 API 必须经 Windows.h 引入，SDK 内部头不能独立包含。
// NOLINTBEGIN(misc-include-cleaner)
struct Handle
{
    HANDLE Value{};
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&&) = delete;
    Handle& operator=(Handle&&) = delete;
    ~Handle() { Close(); }
    void Close()
    {
        if (Value != nullptr)
        {
            CloseHandle(std::exchange(Value, nullptr));
        }
    }
};

[[nodiscard]] Output Launch(const std::vector<fs::path>& args, const std::stop_token& stop)
{
    // 所有参数都是内部固定选项、十六进制或文件名，均无末尾分隔符和引号。
    std::wstring command;
    for (const auto& path : args)
    {
        if (path.native().contains(L'"') || path.native().ends_with(L'\\'))
        {
            return std::unexpected("Invalid tool path");
        }
        if (!command.empty())
        {
            command += L' ';
        }
        command += L'"' + path.native() + L'"';
    }
    const auto fail = [] { return std::unexpected(std::format("PanguBuildTool Win32 error {}", GetLastError())); };
    SECURITY_ATTRIBUTES inherit{
        .nLength = sizeof(SECURITY_ATTRIBUTES),
        .lpSecurityDescriptor = nullptr,
        .bInheritHandle = TRUE,
    };
    Handle reader;
    Handle writer;
    Handle errorReader;
    Handle errorWriter;
    Handle job;
    job.Value = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job.Value == nullptr ||
        (SetInformationJobObject(job.Value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) == 0) ||
        (CreatePipe(&reader.Value, &writer.Value, &inherit, 0) == 0) ||
        (SetHandleInformation(reader.Value, HANDLE_FLAG_INHERIT, 0) == 0) ||
        (CreatePipe(&errorReader.Value, &errorWriter.Value, &inherit, 0) == 0) ||
        (SetHandleInformation(errorReader.Value, HANDLE_FLAG_INHERIT, 0) == 0))
    {
        return fail();
    }

    // 只继承当前输出管道，避免延长宿主或其他批次打开的句柄寿命。
    SIZE_T size{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<std::byte> storage(size);
    // Win32 只公开不透明指针，缓冲区尺寸由上一次调用给出。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (InitializeProcThreadAttributeList(attributes, 1, 0, &size) == 0)
    {
        return fail();
    }
    const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>, decltype(&DeleteProcThreadAttributeList)>
        cleanup(attributes, &DeleteProcThreadAttributeList);
    std::array inherited{writer.Value, errorWriter.Value};
    if (UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                  static_cast<void*>(inherited.data()), inherited.size() * sizeof(HANDLE), nullptr,
                                  nullptr) == 0)
    {
        return fail();
    }
    // 进程挂起时先纳入本次 Job，取消时连同转换器一起回收。
    STARTUPINFOEXW info{};
    info.lpAttributeList = attributes;
    info.StartupInfo.cb = sizeof(info);
    info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    info.StartupInfo.hStdOutput = writer.Value;
    info.StartupInfo.hStdError = errorWriter.Value;
    PROCESS_INFORMATION child{};
    if (CreateProcessW(args.front().c_str(), command.data(), nullptr, nullptr, TRUE,
                       CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                       &info.StartupInfo, &child) == 0)
    {
        return fail();
    }
    Handle process;
    Handle thread;
    process.Value = child.hProcess;
    thread.Value = child.hThread;
    writer.Close();
    errorWriter.Close();
    if ((AssignProcessToJobObject(job.Value, process.Value) == 0) || ResumeThread(thread.Value) == MAXDWORD)
    {
        const auto error = fail();
        TerminateProcess(process.Value, 1);
        WaitForSingleObject(process.Value, INFINITE);
        return error;
    }
    ToolOutput output;
    const auto deadline = Clock::now() + std::chrono::minutes(5);
    std::array<char, 8192> buffer{};
    bool finished = false;
    while (!stop.stop_requested() && Clock::now() < deadline && output.WithinLimit())
    {
        bool received = false;
        const auto drain = [&](HANDLE pipe, std::string& stream)
        {
            DWORD available{};
            if (PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) == 0)
            {
                return GetLastError() == ERROR_BROKEN_PIPE;
            }
            if (available != 0)
            {
                DWORD count{};
                if (ReadFile(pipe, buffer.data(), std::min<DWORD>(available, buffer.size()), &count, nullptr) == 0)
                {
                    return false;
                }
                stream.append(buffer.data(), count);
                received = true;
            }
            return true;
        };
        if (!drain(reader.Value, output.Reply) || !drain(errorReader.Value, output.Diagnostic))
        {
            return fail();
        }
        if (received)
        {
            continue;
        }
        if (finished)
        {
            DWORD code{};
            if (GetExitCodeProcess(process.Value, &code) == 0)
            {
                return fail();
            }
            return std::move(output).Finish(static_cast<int>(code));
        }
        const auto waited = WaitForSingleObject(process.Value, 5);
        if (waited == WAIT_FAILED)
        {
            return fail();
        }
        finished = waited == WAIT_OBJECT_0;
    }
    job.Close();
    WaitForSingleObject(process.Value, INFINITE);
    return std::unexpected(stop.stop_requested() ? "Cancelled" : "PanguBuildTool timeout or output limit");
}
// NOLINTEND(misc-include-cleaner)
#else
struct ToolPipe
{
    int Reader{-1};
    int Writer{-1};
    ToolPipe() = default;
    ToolPipe(const ToolPipe&) = delete;
    ToolPipe& operator=(const ToolPipe&) = delete;
    ToolPipe(ToolPipe&&) = delete;
    ToolPipe& operator=(ToolPipe&&) = delete;
    ~ToolPipe()
    {
        if (Reader >= 0)
        {
            close(Reader);
        }
        CloseWriter();
    }
    void CloseWriter()
    {
        if (Writer >= 0)
        {
            close(std::exchange(Writer, -1));
        }
    }
    [[nodiscard]] bool Open()
    {
        std::array<int, 2> ends{};
        if (pipe(ends.data()) != 0)
        {
            return false;
        }
        Reader = ends.front();
        Writer = ends.back();
        // POSIX fcntl 的可变参数由命令指定，两个设置命令都接受 int。
        // NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)
        return fcntl(Reader, F_SETFL, O_NONBLOCK) == 0 && fcntl(Reader, F_SETFD, FD_CLOEXEC) == 0 &&
               fcntl(Writer, F_SETFD, FD_CLOEXEC) == 0;
        // NOLINTEND(cppcoreguidelines-pro-type-vararg)
    }
    [[nodiscard]] bool Redirect(posix_spawn_file_actions_t& actions, int target) const
    {
        return posix_spawn_file_actions_addclose(&actions, Reader) == 0 &&
               posix_spawn_file_actions_adddup2(&actions, Writer, target) == 0 &&
               posix_spawn_file_actions_addclose(&actions, Writer) == 0;
    }
};

[[nodiscard]] Output Launch(const std::vector<fs::path>& args, const std::stop_token& stop)
{
    std::vector<std::string> strings;
    strings.reserve(args.size());
    for (const auto& path : args)
    {
        strings.push_back(path.native());
    }
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (auto& arg : strings)
    {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    ToolPipe reply;
    ToolPipe diagnostic;
    if (!reply.Open() || !diagnostic.Open())
    {
        return std::unexpected("Cannot open preview pipe");
    }
    posix_spawn_file_actions_t actions{};
    posix_spawnattr_t attributes{};
    const auto init = posix_spawn_file_actions_init(&actions);
    const auto attrs = posix_spawnattr_init(&attributes);
    pid_t child{};
#if PG_PLATFORM_MACOS
    auto** environment = *_NSGetEnviron();
#else
    auto** environment = environ;
#endif
    const bool started = init == 0 && attrs == 0 && posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP) == 0 &&
                         posix_spawnattr_setpgroup(&attributes, 0) == 0 && reply.Redirect(actions, STDOUT_FILENO) &&
                         diagnostic.Redirect(actions, STDERR_FILENO) &&
                         posix_spawn(&child, argv.front(), &actions, &attributes, argv.data(), environment) == 0;
    if (init == 0)
    {
        posix_spawn_file_actions_destroy(&actions);
    }
    if (attrs == 0)
    {
        posix_spawnattr_destroy(&attributes);
    }
    reply.CloseWriter();
    diagnostic.CloseWriter();
    if (!started)
    {
        return std::unexpected("Cannot start PanguBuildTool");
    }

    const auto deadline = Clock::now() + std::chrono::minutes(5);
    ToolOutput output;
    std::array<char, 8192> buffer{};
    int status{};
    bool finished = false;
    while (!stop.stop_requested() && Clock::now() < deadline && output.WithinLimit())
    {
        bool received = false;
        const auto drain = [&](int pipe, std::string& stream)
        {
            const auto count = read(pipe, buffer.data(), buffer.size());
            if (count > 0)
            {
                stream.append(buffer.data(), static_cast<std::size_t>(count));
                received = true;
            }
            if (count < 0 && errno == EINTR)
            {
                received = true;
                return true;
            }
            return count >= 0 || errno == EAGAIN;
        };
        if (!drain(reply.Reader, output.Reply) || !drain(diagnostic.Reader, output.Diagnostic))
        {
            break;
        }
        if (received)
        {
            continue;
        }
        if (finished)
        {
            return std::move(output).Finish(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        }
        const auto waited = waitpid(child, &status, WNOHANG);
        if (waited < 0 && errno != EINTR)
        {
            return std::unexpected("Cannot reap PanguBuildTool");
        }
        finished = waited == child;
        if (!finished)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    if (!finished)
    {
        kill(-child, SIGKILL);
        while (waitpid(child, &status, 0) < 0 && errno == EINTR)
        {
        }
    }
    return std::unexpected(stop.stop_requested() ? "Cancelled" : "PanguBuildTool timeout, pipe error or output limit");
}
#endif

[[nodiscard]] const Json& Field(const Json& row, std::string_view key)
{
    static const Json kEmpty;
    const auto found = row.find(key);
    return found == row.end() ? kEmpty : *found;
}

[[nodiscard]] std::string Text(const Json& value)
{
    return value.is_string() ? value.get<std::string>() : std::string{};
}

[[nodiscard]] bool IsDigest(std::string_view hash)
{
    return hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

[[nodiscard]] Json ReadBound(const fs::path& file, std::string_view expected)
{
    std::ifstream stream(file, std::ios::binary);
    stream.seekg(0, std::ios::end);
    const std::streamoff length = stream.tellg();
    if (length <= 0 || std::cmp_greater(length, kManifestLimit))
    {
        return {};
    }
    stream.seekg(0, std::ios::beg);
    std::string bytes(static_cast<std::size_t>(length), '\0');
    if (!stream.read(bytes.data(), static_cast<std::streamsize>(length)) ||
        stream.peek() != std::char_traits<char>::eof())
    {
        return {};
    }
    std::string digest;
    for (const auto byte : asset::ContentSha256(std::as_bytes(std::span{bytes})))
    {
        digest += std::format("{:02x}", std::to_integer<unsigned>(byte));
    }
    if (digest != expected)
    {
        return {};
    }
    return Json::parse(bytes, nullptr, false);
}

[[nodiscard]] std::optional<ProductId> Product(const Json& id, const Json& sub)
{
    const auto parsed = asset_tools::ParseAssetId(Text(id));
    if (!parsed || !sub.is_number_unsigned() || sub.get<std::uint64_t>() > std::numeric_limits<std::uint32_t>::max())
    {
        return {};
    }
    return ProductId{.Asset = *parsed, .SubId = sub.get<std::uint32_t>()};
}

[[nodiscard]] bool ReadEvidence(PreviewResult& result, const Json& evidence)
{
    const auto& tasks = Field(evidence, "tasks");
    if (!tasks.is_array())
    {
        return false;
    }
    for (const auto& task : tasks)
    {
        if (!task.is_array() || task.empty() || !task.front().is_array())
        {
            return false;
        }
        const auto& member = task.front();
        // 输入索引仅有成员与任务键，不带源摘要表和产品 ID。其余产品仍须逐项校验。
        if (task.size() == 2 && member.size() == 6 && member.at(2) == "Input/Index.json" &&
            member.at(3) == "input-index" && IsDigest(Text(member.at(5))) && IsDigest(Text(task.at(1))))
        {
            continue;
        }
        if (task.size() != 3 || member.size() != 8)
        {
            return false;
        }
        const auto id = Product(member.at(6), member.at(7));
        PreviewProduct product{.InputHash = Text(task.at(1)), .ContentHash = Text(member.at(5))};
        if (!id || !IsDigest(product.InputHash) || !IsDigest(product.ContentHash) ||
            !result.Products.emplace(*id, std::move(product)).second)
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool ReadProducts(PreviewResult& result, const Json& rows, const Json& evidence)
{
    if (!rows.is_array() || !ReadEvidence(result, evidence) || rows.size() != result.Products.size())
    {
        return false;
    }
    auto found = result.Products.begin();
    for (const auto& row : rows)
    {
        const auto id = Product(Field(row, "asset"), Field(row, "subId"));
        const auto& rebuilt = Field(row, "rebuilt");
        if (!id || *id != found->first || Field(row, "inputHash") != found->second.InputHash || !rebuilt.is_boolean())
        {
            return false;
        }
        found->second.Rebuilt = rebuilt.get<bool>();
        ++found;
    }
    return true;
}

struct RequestFile
{
    explicit RequestFile(fs::path file)
        : Path(std::move(file))
    {
    }
    RequestFile(const RequestFile&) = delete;
    RequestFile& operator=(const RequestFile&) = delete;
    RequestFile(RequestFile&&) = delete;
    RequestFile& operator=(RequestFile&&) = delete;
    fs::path Path;
    bool Created{};
    ~RequestFile()
    {
        std::error_code error;
        if (Created)
        {
            fs::remove(Path, error);
        }
    }
    [[nodiscard]] bool Write(const Json& value)
    {
        const auto bytes = value.dump();
#if PG_PLATFORM_WINDOWS
        // 标准库 openmode 仅提供位标志组合。
        // NOLINTNEXTLINE(bugprone-signed-bitwise)
        std::ofstream file(Path, std::ios::binary | std::ios::noreplace);
        Created = file.is_open();
        file << bytes;
        file.close();
        return Created && file.good();
#else
        auto* file = std::fopen(Path.c_str(), "wbx");
        if (file == nullptr)
        {
            return false;
        }
        Created = true;
        const auto count = std::fwrite(bytes.data(), 1, bytes.size(), file);
        return std::fclose(file) == 0 && count == bytes.size();
#endif
    }
};

[[nodiscard]] Json BuildGraph(const PreviewRequest& request, const fs::path& workspace, const std::string& project)
{
    auto roots = Json::array();
    for (const auto& id : request.Roots)
    {
        roots.push_back({{"asset", FormatAssetId(id.Asset)}, {"subId", id.SubId}});
    }
    const auto& tools = request.Tools;
    return {
        {"engineRoot", AssetPathUtf8(tools.EngineRoot)},
        {"projectRoot", AssetPathUtf8(request.Project)},
        {"buildRoot", AssetPathUtf8(tools.BuildRoot)},
        {"projectId", project},
        {"target", tools.Platform},
        {
            "targetId",
            {
                {"platform", tools.Platform},
                {"architecture", tools.Architecture},
                {"configuration", tools.Configuration},
                {"variant", tools.Variant},
            },
        },
        {"strategy", "development"},
        {"layout", "bundle"},
        {"previewRoots", std::move(roots)},
        {
            "tools",
            {
                {"assetTool", AssetPathUtf8(tools.AssetTool)},
                {"converter", AssetPathUtf8(tools.Converter)},
                {"patch", AssetPathUtf8(tools.Patch)},
            },
        },
        {"supportFiles", Json::array()},
        {"workRoot", AssetPathUtf8(workspace / "Stage")},
        {"destination", AssetPathUtf8(workspace / "Delivery")},
    };
}

[[nodiscard]] bool VersionOne(const Json& row)
{
    return Field(row, "version").is_number_unsigned() && Field(row, "version") == 1;
}

[[nodiscard]] PreviewResult Fail(const PreviewStamp& stamp, std::string reason)
{
    PreviewResult result{};
    result.Stamp = stamp;
    result.Diagnostic = std::move(reason);
    return result;
}
} // namespace

PreviewTools ConfiguredPreviewTools()
{
    return {
        .EngineRoot = PG_PREVIEW_ENGINE,
        .BuildRoot = PG_PREVIEW_ROOT,
        .BuildTool = PG_PREVIEW_TOOL,
        .AssetTool = PG_PREVIEW_ASSET_TOOL,
        .Converter = PG_PREVIEW_CONVERTER,
        .Patch = PG_PREVIEW_ENGINE "/Source/ThirdParty/TheForge/Patch/0004-asset-pipeline-deterministic-geometry.patch",
        .Platform = PG_PREVIEW_PLATFORM,
        .Architecture = PG_PREVIEW_ARCH,
        .Configuration = PG_PREVIEW_CONFIG,
        .Variant = PG_PREVIEW_VARIANT,
        .Target = PG_PREVIEW_TARGET,
    };
}

PreviewResult PreviewWorker::Run(const PreviewRequest& request, const PreviewStamp& stamp)
{
    const auto& tools = request.Tools;
    if (!request.Inputs || (request.Inputs->Author() == nullptr) || request.Inputs->Disk().Stale ||
        !request.Inputs->Disk().Snapshot || request.Stop.stop_requested() || stamp.Target != tools.Target ||
        stamp.Fingerprint != request.Fingerprint || stamp.Revision != request.Revision)
    {
        return Fail(stamp, "Stale preview request");
    }
    const auto& author = *request.Inputs->Author();
    const auto checked = asset_tools::PreviewFingerprint(author, *request.Inputs->Disk().Snapshot, request.Roots);
    if (!checked || *checked != stamp.Fingerprint || author.ProjectRoot() != request.Project)
    {
        return Fail(stamp, "Preview inputs changed");
    }
    std::error_code error;
    for (const auto& path : {tools.BuildTool, tools.Converter, tools.AssetTool, tools.Patch})
    {
        if (!path.is_absolute() || !fs::is_regular_file(path, error))
        {
            return Fail(stamp, "Preview tool missing: " + AssetPathUtf8(path));
        }
    }
    const auto project = FormatAssetId(author.ProjectId());
    const auto workspace = tools.BuildRoot / "EditorPreview" / project / stamp.Target / stamp.Batch;
    const auto batch = workspace / "Stage/Batches" / stamp.Batch;
    const auto manifestPath = batch / "deployment.json";
    RequestFile source{tools.BuildRoot / ("preview-" + stamp.Batch + ".json")};
    RequestFile receipt{tools.BuildRoot / ("receipt-" + stamp.Batch + ".json")};
    if (!source.Write({
            {"version", 1},
            {"policy", AssetPathUtf8(request.Policy)},
            {"buildGraph", BuildGraph(request, workspace, project)},
        }))
    {
        return Fail(stamp, "Cannot write preview request");
    }

    const auto output =
        Launch({tools.BuildTool, "preview-assets", "--request", source.Path, "--batch", stamp.Batch}, request.Stop);
    if (!output)
    {
        return Fail(stamp, output.error());
    }
    const auto envelope = Json::parse(*output, nullptr, false);
    const auto& inner = Field(envelope, "receipt");
    const auto hash = Text(Field(inner, "manifestHash"));
    if (!VersionOne(envelope) || Field(envelope, "batch") != stamp.Batch ||
        Field(envelope, "fingerprint") != stamp.Fingerprint || !VersionOne(inner) ||
        Field(inner, "projectId") != project || Field(inner, "targetId") != stamp.Target ||
        Field(inner, "batch") != stamp.Batch || Field(inner, "manifestPath") != AssetPathUtf8(manifestPath) ||
        !IsDigest(hash))
    {
        return Fail(stamp, "Preview receipt identity mismatch");
    }
    if (request.Stop.stop_requested() || !receipt.Write(inner))
    {
        return Fail(stamp, "Cannot write verification receipt");
    }
    const auto verified = Launch(
        {tools.BuildTool, "verify-stage", "--request", source.Path, "--batch", stamp.Batch, "--receipt", receipt.Path},
        request.Stop);
    if (!verified)
    {
        return Fail(stamp, verified.error());
    }

    const auto manifest = ReadBound(manifestPath, hash);
    PreviewResult result{};
    result.Stamp = stamp;
    result.Payload = batch / "Payload";
    result.ProjectId = author.ProjectId();
    result.ManifestHash = hash;
    result.CatalogHash = Text(Field(envelope, "catalogHash"));
    result.InputManifestHash = Text(Field(envelope, "inputManifestHash"));
    if (!VersionOne(manifest) || Field(manifest, "projectId") != project || Field(manifest, "target") != stamp.Target ||
        Field(manifest, "batch") != stamp.Batch || Field(manifest, "layout") != "bundle" ||
        Field(manifest, "strategy") != "development" || Field(manifest, "payload") != AssetPathUtf8(result.Payload) ||
        !IsDigest(result.CatalogHash) || !IsDigest(result.InputManifestHash) ||
        Field(manifest, "catalogSetHash") != result.CatalogHash ||
        Field(manifest, "inputManifestHash") != result.InputManifestHash ||
        !ReadProducts(result, Field(envelope, "products"), ReadBound(batch / "inputs.json", result.InputManifestHash)))
    {
        return Fail(stamp, "Preview manifest or product evidence mismatch");
    }
    return result;
}

bool VerifyPreviewPublication(const PreviewResult& result, std::span<const std::byte> entry)
{
    if (entry.empty())
    {
        return false;
    }
    // JSON 的迭代器依赖 char_traits，libc++ 不提供 std::byte 的特化。
    std::string text(entry.size(), '\0');
    std::memcpy(text.data(), entry.data(), entry.size());
    const auto batch = result.Payload.parent_path();
    const auto manifest = ReadBound(batch / "deployment.json", result.ManifestHash);
    PreviewResult checked{};
    if (!VersionOne(manifest) || Field(manifest, "projectId") != asset_tools::FormatAssetId(result.ProjectId) ||
        Field(manifest, "target") != result.Stamp.Target || Field(manifest, "batch") != result.Stamp.Batch ||
        Field(manifest, "layout") != "bundle" || Field(manifest, "strategy") != "development" ||
        Field(manifest, "payload") != AssetPathUtf8(result.Payload) ||
        Field(manifest, "entry") != Json::parse(text, nullptr, false) ||
        Field(manifest, "catalogSetHash") != result.CatalogHash ||
        Field(manifest, "inputManifestHash") != result.InputManifestHash ||
        !ReadEvidence(checked, ReadBound(batch / "inputs.json", result.InputManifestHash)))
    {
        return false;
    }
    return std::ranges::equal(checked.Products, result.Products,
                              [](const auto& left, const auto& right)
                              {
                                  return left.first == right.first &&
                                         left.second.ContentHash == right.second.ContentHash &&
                                         left.second.InputHash == right.second.InputHash;
                              });
}

namespace
{
[[nodiscard]] PreviewResult Scan(const PreviewRequest& request, const PreviewStamp& stamp)
{
    const auto project =
        asset_tools::ReadAuthorProject(request.Project / "Project.toml", request.Policy, request.Tools.Platform);
    if (!project)
    {
        return Fail(stamp, project.error().Reason);
    }
    if ((request.Inputs->Author() != nullptr) && project->ProjectId() != request.Inputs->Author()->ProjectId())
    {
        return Fail(stamp, "Preview project identity changed");
    }
    // 在独立副本上更新，保留侧车恢复信息。后台不接触 UI、World 或作者工作区。
    auto index = std::make_shared<EditorAssetIndex>(*request.Inputs);
    if (!index->RefreshAuthor(*project) || request.Stop.stop_requested())
    {
        return Fail(stamp, "Incomplete preview scan");
    }
    const auto& snapshot = *index->Disk().Snapshot;
    auto disk = asset_tools::PreviewFingerprint(*project, snapshot, {});
    auto build = asset_tools::PreviewFingerprint(*project, snapshot, request.Roots);
    if (!disk || !build)
    {
        return Fail(stamp, "Preview inputs changed during scan");
    }
    PreviewResult result{};
    result.Stamp = stamp;
    result.ProjectId = project->ProjectId();
    result.Scanned = std::move(index);
    result.DiskFingerprint = std::move(*disk);
    result.BuildFingerprint = std::move(*build);
    return result;
}
} // namespace

bool VerifyPreviewInputs(const EditorAssetIndex& assets)
{
    const auto* author = assets.Author();
    const auto& snapshot = assets.Disk().Snapshot;
    if (author == nullptr || !snapshot || assets.Disk().Stale)
    {
        return false;
    }
    const auto scan = asset_tools::ScanAssets(author->Scan().Mounts);
    if (!scan.Complete || !std::ranges::equal(snapshot->ObservedMembers(), scan.Members) ||
        !std::ranges::equal(snapshot->ObservedFiles(), scan.Files))
    {
        return false;
    }
    // 按需发现的 glTF 缓冲不在枚举文件中。同轮重复引用的相同观察只复核一次。
    std::map<std::string_view, const asset_tools::FileRecord*> verified;
    for (const auto& file : scan.Files)
    {
        verified.emplace(file.Key, &file);
    }
    for (const auto* source : snapshot->FindSources())
    {
        for (const auto& input : source->Analysis.AuxiliaryInputs)
        {
            const auto& file = input.File;
            const auto [prior, inserted] = verified.emplace(file.Key, &file);
            if ((inserted || *prior->second != file) && !asset_tools::VerifyAssetInput(file))
            {
                return false;
            }
        }
    }
    return author->InputsUnchanged();
}

// 目录通知可能丢失或在共享文件系统上不可用。只请求提前复扫，不用它推断受影响产品。
struct PreviewMonitor::Watch
{
    explicit Watch(const asset_tools::AuthorProject& author)
    {
        for (const auto& mount : author.Scan().Mounts)
        {
            Add(mount.PhysicalRoot);
        }
    }
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;
    Watch(Watch&&) = delete;
    Watch& operator=(Watch&&) = delete;
#if PG_PLATFORM_WINDOWS
    // Windows 文件通知接口由 SDK 聚合头提供。
    // NOLINTBEGIN(misc-include-cleaner)
    std::vector<HANDLE> Handles;
    void Add(const fs::path& root)
    {
        constexpr DWORD kMask =
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE;
        auto* const handle = FindFirstChangeNotificationW(root.c_str(), TRUE, kMask);
        if (handle != INVALID_HANDLE_VALUE)
        {
            Handles.push_back(handle);
        }
    }
    ~Watch()
    {
        for (auto* handle : Handles)
        {
            FindCloseChangeNotification(handle);
        }
    }
    [[nodiscard]] bool Poll() const
    {
        return std::ranges::any_of(
            Handles, [](HANDLE handle)
            { return WaitForSingleObject(handle, 0) == WAIT_OBJECT_0 && FindNextChangeNotification(handle) != 0; });
    }
    // NOLINTEND(misc-include-cleaner)
#elif PG_PLATFORM_LINUX
    int Events{inotify_init1(IN_NONBLOCK | IN_CLOEXEC)};
    void Add(const fs::path& root)
    {
        if (Events >= 0)
        {
            inotify_add_watch(Events, root.c_str(),
                              IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE);
        }
    }
    ~Watch()
    {
        if (Events >= 0)
        {
            close(Events);
        }
    }
    [[nodiscard]] bool Poll() const
    {
        std::array<char, 4096> buffer{};
        return Events >= 0 && read(Events, buffer.data(), buffer.size()) > 0;
    }
#else
    int Events{kqueue()};
    std::vector<int> Descriptors;
    void Add(const fs::path& root)
    {
        if (Events < 0)
        {
            return;
        }
        const int fd = open(root.c_str(), O_EVTONLY | O_CLOEXEC);
        if (fd >= 0)
        {
            Descriptors.push_back(fd);
            struct kevent event{};
            EV_SET(&event, fd, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_WRITE | NOTE_DELETE | NOTE_RENAME, 0, nullptr);
            kevent(Events, &event, 1, nullptr, 0, nullptr);
        }
    }
    ~Watch()
    {
        for (const auto fd : Descriptors)
        {
            close(fd);
        }
        if (Events >= 0)
        {
            close(Events);
        }
    }
    [[nodiscard]] bool Poll() const
    {
        const timespec poll{};
        struct kevent event{};
        return Events >= 0 && kevent(Events, nullptr, 0, &event, 1, &poll) > 0;
    }
#endif
};

PreviewMonitor::PreviewMonitor(fs::path project, const fs::path& policy, PreviewTools tools,
                               task::TaskProtection protection)
    : Queue([](const PreviewRequest& request, const PreviewStamp& stamp)
            { return stamp.Fingerprint.empty() ? Scan(request, stamp) : PreviewWorker::Run(request, stamp); },
            std::move(protection))
{
    Request.Project = std::move(project);
    Request.Policy = Request.Project / policy;
    Request.Tools = std::move(tools);
}

void PreviewMonitor::Wake() noexcept { Next = {}; }

bool PreviewMonitor::ValidateDelivery(const EditorAssetIndex& assets, const PreviewResult& result) const
{
    if (!IsCurrent(result.Stamp) || assets.Epoch() != Epoch || !VerifyPreviewInputs(assets) ||
        result.ProjectId != assets.Author()->ProjectId())
    {
        return false;
    }
    const auto fingerprint = asset_tools::PreviewFingerprint(*assets.Author(), *assets.Disk().Snapshot, Request.Roots);
    return fingerprint && *fingerprint == result.Stamp.Fingerprint;
}

void PreviewMonitor::NewSession()
{
    Queue.NewSession();
    Pending.reset();
    Candidate.reset();
    Published.reset();
    Error.clear();
    Wake();
}

pg::Status PreviewMonitor::Close()
{
    Queue.BeginClose();
    Changes.reset();
    Pending.reset();
    Candidate.reset();
    Published.reset();
    return Queue.Drain();
}

void PreviewMonitor::Schedule(const EditorAssetIndex& assets, std::string fingerprint)
{
    Request.Fingerprint = std::move(fingerprint);
    Request.Inputs = std::make_shared<EditorAssetIndex>(assets);
    const auto submitted = Queue.Submit(Request);
    Request.Inputs.reset();
    if (submitted)
    {
        Pending = *submitted;
    }
    else
    {
        Error = std::format("Preview scheduler error {}", submitted.error().Code());
    }
    Next = Clock::now() + std::chrono::seconds(2);
}

std::optional<PreviewResult> PreviewMonitor::Pump(EditorAssetIndex& assets, std::uint64_t revision,
                                                  std::span<const ProductId> roots, bool dirty)
{
    if (Changes && Changes->Poll())
    {
        Wake();
    }
    const bool changed = assets.Epoch() != Epoch || Request.Revision != revision || dirty != Dirty ||
                         !std::ranges::equal(roots, Request.Roots);
    if (changed)
    {
        Epoch = assets.Epoch();
        Request.Revision = revision;
        Request.Roots.assign(roots.begin(), roots.end());
        Dirty = dirty;
        Candidate.reset();
        Pending.reset();
        Wake();
    }
    if (!Pending)
    {
        if (Clock::now() >= Next && Queue.Idle())
        {
            Schedule(assets, {});
        }
        return {};
    }
    auto result = Queue.TakeCurrent();
    if (!result)
    {
        return {};
    }
    const auto expected = *Pending;
    Pending.reset();
    if (result->Stamp != expected || expected.Revision != revision || expected.Target != Request.Tools.Target)
    {
        Wake();
        return {};
    }
    if (!result->Diagnostic.empty())
    {
        Error = std::move(result->Diagnostic);
        if (expected.Fingerprint.empty())
        {
            Candidate.reset();
            if (!assets.Disk().Stale)
            {
                assets.Invalidate();
            }
            Epoch = assets.Epoch();
        }
        Next = Clock::now() + std::chrono::seconds(2);
        return {};
    }
    if (!expected.Fingerprint.empty())
    {
        // 工具运行期间可能有外部写入。交付前必须再取得一次完整的磁盘指纹。
        Candidate = std::move(result);
        Schedule(assets, {});
        return {};
    }
    if (Next == Clock::time_point{} || !result->Scanned || !result->Scanned->Author()->InputsUnchanged())
    {
        Wake();
        return {};
    }
    // 构建按有效语义合并。编辑授权还依赖策略原始字节、路径和物理文件身份。
    const auto& previous = assets.Disk().Snapshot;
    const auto& scanned = result->Scanned->Disk().Snapshot;
    const bool sameMembers = previous && std::ranges::equal(previous->ObservedMembers(), scanned->ObservedMembers());
    if (LastDisk != result->DiskFingerprint || assets.Disk().Stale || !sameMembers ||
        !std::ranges::equal(previous->ObservedFiles(), scanned->ObservedFiles()) || assets.Author() == nullptr ||
        !assets.Author()->InputsUnchanged())
    {
        assets = std::move(*result->Scanned);
        Changes = std::make_shared<Watch>(*assets.Author());
        Epoch = assets.Epoch();
        LastDisk = result->DiskFingerprint;
    }
    if (Candidate)
    {
        const auto& stamp = Candidate->Stamp;
        if (stamp.Session == expected.Session && stamp.Revision == revision && stamp.Target == expected.Target &&
            Candidate->ProjectId == result->ProjectId && stamp.Fingerprint == result->BuildFingerprint)
        {
            // 末轮后台复扫与本次领取之间仍可能发生无通知的外部写入。
            if (!sameMembers || !VerifyPreviewInputs(assets))
            {
                Candidate.reset();
                assets.Invalidate();
                Epoch = assets.Epoch();
                Error = "Preview inputs changed before delivery";
                Wake();
                return {};
            }
            Error.clear();
            PublishedDisk = LastDisk;
            Published = std::exchange(Candidate, {});
            return Published;
        }
        Candidate.reset();
    }
    if (Published && PublishedDisk == LastDisk && Published->ProjectId == result->ProjectId &&
        std::ranges::all_of(roots, [&](ProductId id) { return Published->Products.contains(id); }))
    {
        // 摆放、撤销或改用已有产品只更新本轮修订，原批次只向宿主提交一次。
        Error.clear();
        return {};
    }
    Schedule(assets, std::move(result->BuildFingerprint));
    return {};
}
} // namespace pg::editor
