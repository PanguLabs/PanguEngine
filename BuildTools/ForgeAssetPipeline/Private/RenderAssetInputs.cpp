#include "RenderAssetInputs.h"
#include "PathEncoding.h"
#include "RenderAssetUri.h"
#include <PortableAssetPath.h>
#include <expected>
#include <filesystem>
#include <ios>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#include <stb_image.h>

#define STB_IMAGE_RESIZE_IMPLEMENTATION
#define STB_IMAGE_RESIZE_STATIC
#include <stb_image_resize.h>

#include <IFileSystem.h>

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <ILog.h> // IWYU pragma: keep
#include <IMemory.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
// stb 分配钩子复用解码器使用的 CRT 分配域，避开 Forge 的内存宏。
// NOLINTBEGIN(cppcoreguidelines-macro-usage)
#define STBIW_MALLOC(size) (std::malloc)(size)
#define STBIW_REALLOC(pointer, size) (std::realloc)(pointer, size)
#define STBIW_FREE(pointer) (std::free)(pointer)
// NOLINTEND(cppcoreguidelines-macro-usage)
#include <stb_image_write.h>

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using Paths = std::vector<fs::path>;
using Json = nlohmann::ordered_json;
using plugin::PathToUtf8;

std::expected<fs::path, std::string> ResolveInput(const fs::path& root, const fs::path& path)
{
    std::error_code error;
    auto physical = fs::canonical(path, error);
    const auto relative = physical.lexically_relative(root);
    if (error || relative.empty() || *relative.begin() == ".." || !fs::is_regular_file(physical, error))
    {
        return std::unexpected("Missing file or path outside Assets: " + PathToUtf8(path));
    }
    return physical;
}

bool ValidBufferViews(const cgltf_data& data)
{
    return std::ranges::all_of(std::span(data.buffer_views, data.buffer_views_count),
                               [](const cgltf_buffer_view& view)
                               {
                                   return view.buffer != nullptr && view.offset <= view.buffer->size &&
                                          view.size <= view.buffer->size - view.offset;
                               });
}

bool ValidDenseAccessor(const cgltf_accessor& accessor)
{
    const auto* view = accessor.buffer_view;
    const auto width = cgltf_calc_size(accessor.type, accessor.component_type);
    const auto alignment = cgltf_component_size(accessor.component_type);
    return view != nullptr && accessor.is_sparse == 0 && width != 0 && accessor.stride >= width &&
           accessor.count != 0 && accessor.offset <= view->size && width <= view->size - accessor.offset &&
           accessor.count - 1 <= (view->size - accessor.offset - width) / accessor.stride &&
           (view->offset + accessor.offset) % alignment == 0 && accessor.stride % alignment == 0;
}

struct ScenePrimitive
{
    const cgltf_accessor* Indices;
    const cgltf_accessor* Positions;
    const cgltf_accessor* Texcoords;
};

std::optional<ScenePrimitive> ReadTriangles(const cgltf_primitive& primitive)
{
    const auto* indices = primitive.indices;
    if ((indices == nullptr) || !ValidDenseAccessor(*indices) || indices->type != cgltf_type_scalar ||
        indices->count % 3 != 0 || indices->stride != cgltf_component_size(indices->component_type))
    {
        return std::nullopt;
    }
    const cgltf_accessor* positions = nullptr;
    const cgltf_accessor* uv = nullptr;
    for (const auto& attribute : std::span(primitive.attributes, primitive.attributes_count))
    {
        // Forge 的语义表包含 TEXCOORD_0 到 TEXCOORD_9，未知语义会与 UV0 重叠。
        constexpr int kTexcoordCount = 10;
        if (!ValidDenseAccessor(*attribute.data) || attribute.type == cgltf_attribute_type_invalid ||
            (attribute.type == cgltf_attribute_type_texcoord &&
             (attribute.index < 0 || attribute.index >= kTexcoordCount)))
        {
            return std::nullopt;
        }
        if (attribute.type == cgltf_attribute_type_position && attribute.index == 0)
        {
            positions = attribute.data;
        }
        if (attribute.type == cgltf_attribute_type_texcoord && attribute.index == 0)
        {
            uv = attribute.data;
        }
    }
    if ((positions == nullptr) || positions->type != cgltf_type_vec3 ||
        positions->component_type != cgltf_component_type_r_32f || (uv == nullptr) || uv->type != cgltf_type_vec2 ||
        positions->count != uv->count)
    {
        return std::nullopt;
    }
    for (const auto& attribute : std::span(primitive.attributes, primitive.attributes_count))
    {
        if (attribute.data->count != positions->count)
        {
            return std::nullopt;
        }
    }
    for (const auto* accessor : {positions, uv})
    {
        for (std::size_t vertex = 0; vertex < accessor->count; ++vertex)
        {
            std::array<float, 3> values{};
            if (cgltf_accessor_read_float(accessor, vertex, values.data(), values.size()) == 0 ||
                !std::ranges::all_of(values,
                                     [accessor, uv](float value)
                                     {
                                         // Forge floatToHalf 截断尾数，指数超过 15 才写入无穷。
                                         constexpr float kHalfOverflow = 65536.0F;
                                         return std::isfinite(value) &&
                                                (accessor != uv || std::abs(value) < kHalfOverflow);
                                     }))
            {
                return std::nullopt;
            }
        }
    }
    for (std::size_t index = 0; index < indices->count; ++index)
    {
        if (cgltf_accessor_read_index(indices, index) >= positions->count)
        {
            return std::nullopt;
        }
    }
    return ScenePrimitive{.Indices = indices, .Positions = positions, .Texcoords = uv};
}

std::expected<Paths, std::string> LoadBuffers(const fs::path& physicalRoot, const fs::path& logicalRoot,
                                              const fs::path& mesh, const cgltf_data& data,
                                              std::optional<std::span<const fs::path>> declaredBuffers)
{
    Paths paths;
    for (auto& buffer : std::span(data.buffers, data.buffers_count))
    {
        if (!DecodeBufferUri(buffer.uri))
        {
            return std::unexpected("Invalid buffer URI");
        }
        const std::string_view uri(buffer.uri);
        if (uri.starts_with("data:"))
        {
            const auto separator = uri.find(',');
            const cgltf_options options{};
            if (separator == std::string_view::npos || separator + 1 >= uri.size() ||
                !uri.substr(0, separator).ends_with(";base64") ||
                cgltf_load_buffer_base64(&options, buffer.size, &uri.at(separator + 1), &buffer.data) !=
                    cgltf_result_success)
            {
                return std::unexpected("Invalid embedded buffer");
            }
            continue;
        }
        if (uri.empty() || uri.find_first_of(":;\r\n") != std::string_view::npos)
        {
            return std::unexpected("Invalid external buffer URI");
        }
        const std::u8string encoded(uri.begin(), uri.end());
        const fs::path relative(encoded);
        if (relative.has_root_path())
        {
            return std::unexpected("Expected a relative buffer URI");
        }
        const auto logical = mesh.parent_path() / relative;
        auto dependency = logical.lexically_normal();
        if (!plugin::IsCMakeFileListPath(relative) || !plugin::IsCMakeFileListPath(dependency))
        {
            return std::unexpected("External buffer " + PathToUtf8(logical, true) +
                                   " cannot be represented in CMake file lists: semicolons, line breaks or unequal "
                                   "square bracket counts in path components");
        }
        static_assert(asset::kForgeHostBufferPathBytes == FS_MAX_PATH);
        if (!asset::IsForgeHostBufferPath(logical))
        {
            return std::unexpected("External buffer exceeds Forge FS_MAX_PATH");
        }
        if (declaredBuffers && !std::ranges::contains(*declaredBuffers, dependency.lexically_relative(logicalRoot)))
        {
            return std::unexpected("External buffer is not declared in the task: " + PathToUtf8(dependency));
        }
        auto physical = ResolveInput(physicalRoot, logical);
        if (!physical)
        {
            return std::unexpected(physical.error());
        }
        std::error_code error;
        if (fs::file_size(*physical, error) < buffer.size || error ||
            buffer.size > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()))
        {
            return std::unexpected("Invalid buffer length: " + PathToUtf8(*physical));
        }
        // cgltf_free 通过解析器自己的分配器释放已加载的 buffer。
        buffer.data = cgltf_default_alloc(nullptr, buffer.size);
        std::ifstream input(*physical, std::ios::binary);
        if ((buffer.data == nullptr) ||
            !input.read(static_cast<char*>(buffer.data), static_cast<std::streamsize>(buffer.size)))
        {
            return std::unexpected("Cannot read buffer: " + PathToUtf8(*physical));
        }
        paths.push_back(std::move(dependency));
    }
    return paths;
}
} // namespace

std::expected<void, std::string> StageRenderTexture(const fs::path& source, const fs::path& destination,
                                                    std::uint32_t maxSize)
{
    std::ifstream input(source, std::ios::binary);
    input.seekg(0, std::ios::end);
    const auto size = static_cast<std::streamoff>(input.tellg());
    const auto failure = [&] { return std::unexpected("Failed to decode texture: " + PathToUtf8(source)); };
    if (size <= 0 || size > std::numeric_limits<int>::max())
    {
        return failure();
    }
    std::vector<char> bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    if (!input.read(bytes.data(), size))
    {
        return failure();
    }
    int width{};
    int height{};
    int channels{};
    // stb_image 以 unsigned char 读取文件字节。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const auto* png = reinterpret_cast<const stbi_uc*>(bytes.data());
    const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(png, static_cast<int>(bytes.size()), &width, &height, &channels, STBI_rgb_alpha),
        stbi_image_free);
    if (!pixels)
    {
        return failure();
    }
    // Forge 读取这份已解码验证的快照，避免转换期间再次打开原始文件。
    std::ofstream output(destination, std::ios::binary);
    const auto [wantedWidth, wantedHeight] =
        RenderTextureExtent(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), maxSize);
    if (std::cmp_equal(wantedWidth, width) && std::cmp_equal(wantedHeight, height))
    {
        output.write(bytes.data(), size);
    }
    else
    {
        constexpr int kChannels = STBI_rgb_alpha;
        const auto resizedWidth = static_cast<int>(wantedWidth);
        const auto resizedHeight = static_cast<int>(wantedHeight);
        std::vector<stbi_uc> resized(static_cast<std::size_t>(wantedWidth) * wantedHeight * kChannels);
        const auto write = [](void* stream, void* data, int length)
        { static_cast<std::ofstream*>(stream)->write(static_cast<const char*>(data), length); };
        if (stbir_resize_uint8_srgb(pixels.get(), width, height, 0, resized.data(), resizedWidth, resizedHeight, 0,
                                    kChannels, kChannels - 1, 0) == 0 ||
            stbi_write_png_to_func(write, &output, resizedWidth, resizedHeight, kChannels, resized.data(), 0) == 0)
        {
            return std::unexpected("Cannot resize texture for Forge: " + PathToUtf8(source));
        }
    }
    output.close();
    if (!output)
    {
        return std::unexpected("Cannot stage texture for Forge: " + PathToUtf8(source));
    }
    return {};
}

namespace
{
// 导入只消费索引、位置和 UV。写成连续的 float 访问器，让 Forge 自行完成 half2 打包和 GeometryTF 序列化。
bool StageMesh(const fs::path& directory, std::span<const ScenePrimitive> primitives)
{
    std::ofstream binary(directory / "mesh-data.bin", std::ios::binary);
    Json accessors = Json::array();
    Json views = Json::array();
    Json draws = Json::array();
    std::uint64_t offset{};
    const auto addAccessor = [&](int component, const char* type, std::size_t count, std::size_t elementSize)
    {
        const auto index = accessors.size();
        const auto bytes = std::uint64_t{count} * elementSize;
        views.push_back({{"buffer", 0}, {"byteOffset", offset}, {"byteLength", bytes}});
        accessors.push_back({{"bufferView", index}, {"componentType", component}, {"count", count}, {"type", type}});
        offset += bytes;
        return index;
    };
    const auto writeFloats = [&](const cgltf_accessor& accessor, std::size_t components)
    {
        for (std::size_t vertex = 0; vertex < accessor.count; ++vertex)
        {
            std::array<float, 3> values{};
            if (cgltf_accessor_read_float(&accessor, vertex, values.data(), components) == 0)
            {
                return false;
            }
            const auto bytes = std::bit_cast<std::array<char, sizeof(values)>>(values);
            binary.write(bytes.data(), static_cast<std::streamsize>(components * sizeof(float)));
        }
        return binary.good();
    };
    for (const auto& primitive : primitives)
    {
        const auto indices = addAccessor(5125, "SCALAR", primitive.Indices->count, sizeof(std::uint32_t));
        for (std::size_t i = 0; i < primitive.Indices->count; ++i)
        {
            const auto index = static_cast<std::uint32_t>(cgltf_accessor_read_index(primitive.Indices, i));
            const auto bytes = std::bit_cast<std::array<char, sizeof(index)>>(index);
            binary.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        const auto positions = addAccessor(5126, "VEC3", primitive.Positions->count, sizeof(float) * 3);
        const auto texcoords = addAccessor(5126, "VEC2", primitive.Texcoords->count, sizeof(float) * 2);
        if (!writeFloats(*primitive.Positions, 3) || !writeFloats(*primitive.Texcoords, 2))
        {
            return false;
        }
        draws.push_back({{"attributes", {{"POSITION", positions}, {"TEXCOORD_0", texcoords}}}, {"indices", indices}});
    }
    binary.close();
    if (!binary)
    {
        return false;
    }
    const Json document = {
        {"asset", {{"version", "2.0"}, {"generator", "PanguRenderAssetTool"}}},
        {"buffers", Json::array({{{"uri", "mesh-data.bin"}, {"byteLength", offset}}})},
        {"bufferViews", std::move(views)},
        {"accessors", std::move(accessors)},
        {"meshes", Json::array({{{"primitives", std::move(draws)}}})},
    };
    std::ofstream gltf(directory / "mesh.gltf", std::ios::binary);
    gltf << document;
    gltf.close();
    return gltf.good();
}
} // namespace

std::expected<Paths, std::string> ReadRenderAssetInputs(const fs::path& root, const fs::path& key,
                                                        const fs::path& stagingDirectory,
                                                        std::optional<std::span<const fs::path>> declaredBuffers)
{
    std::error_code error;
    const auto physicalRoot = fs::canonical(root, error);
    if (error || key.has_root_path())
    {
        return std::unexpected("Invalid Assets root or mesh key");
    }
    const auto source = root / key;
    auto physical = ResolveInput(physicalRoot, source);
    if (!physical)
    {
        return std::unexpected(physical.error());
    }
    std::ifstream input(*physical, std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(input), {}};
    cgltf_data* parsed = nullptr;
    const cgltf_options options{.type = cgltf_file_type_gltf};
    if (cgltf_parse(&options, bytes.data(), bytes.size(), &parsed) != cgltf_result_success)
    {
        return std::unexpected("Cannot parse glTF: " + PathToUtf8(key));
    }
    const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, cgltf_free);
    if (!ValidBufferViews(*data) || cgltf_validate(data.get()) != cgltf_result_success)
    {
        return std::unexpected("Invalid mesh or accessor bounds: " + PathToUtf8(key));
    }
    auto paths = LoadBuffers(physicalRoot, root, source, *data, declaredBuffers);
    if (!paths)
    {
        return paths;
    }
    std::vector<ScenePrimitive> primitives;
    std::uint64_t indexCount{};
    std::uint64_t vertexCount{};
    // GeometryTF 用 32 位记录块长度和总计数，绘制范围数量占 22 位。
    constexpr std::uint64_t kBlockSize = std::numeric_limits<std::uint32_t>::max();
    constexpr std::size_t kDrawCount = (1U << 22U) - 1U;
    for (const auto& mesh : std::span(data->meshes, data->meshes_count))
    {
        if (mesh.primitives_count == 0)
        {
            return std::unexpected("Mesh has no primitives: " + PathToUtf8(key));
        }
        for (const auto& primitive : std::span(mesh.primitives, mesh.primitives_count))
        {
            switch (primitive.type)
            {
            case cgltf_primitive_type_points:
            case cgltf_primitive_type_lines:
            case cgltf_primitive_type_line_loop:
            case cgltf_primitive_type_line_strip:
            case cgltf_primitive_type_triangle_strip:
            case cgltf_primitive_type_triangle_fan:
                continue;
            case cgltf_primitive_type_triangles:
                break;
            default:
                return std::unexpected("Invalid primitive mode: " + PathToUtf8(key));
            }
            const auto valid = ReadTriangles(primitive);
            if (!valid)
            {
                return std::unexpected("Expected indexed triangles with finite positions and UVs: " + PathToUtf8(key));
            }
            indexCount += valid->Indices->count;
            vertexCount += valid->Positions->count;
            // 使用较宽的索引和源 UV 估算暂存数据，为 GeometryTF 块头留出空间。
            const auto expandedBytes = (indexCount * sizeof(std::uint32_t)) + (vertexCount * sizeof(float) * 5U);
            if (primitives.size() == kDrawCount || expandedBytes > kBlockSize - 4096U)
            {
                return std::unexpected("Geometry exceeds the Forge container range: " + PathToUtf8(key));
            }
            primitives.push_back(*valid);
        }
    }
    if (primitives.empty())
    {
        return std::unexpected("No convertible triangles: " + PathToUtf8(key));
    }
    if (!stagingDirectory.empty() && !StageMesh(stagingDirectory, primitives))
    {
        return std::unexpected("Cannot stage mesh for Forge: " + PathToUtf8(key));
    }
    return paths;
}
} // namespace pg::build
