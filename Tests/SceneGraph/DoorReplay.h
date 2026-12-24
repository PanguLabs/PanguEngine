#pragma once

#include <Error.h>
#include <Result.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <fstream>
#include <istream>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace pg::editor
{
struct DoorSample
{
    std::size_t Step{};
    double DeltaSeconds{};
    std::size_t Presses{};
    bool Held{};
    double X{};
};

namespace door_replay
{
inline constexpr auto kErrorDomain = ErrorDomainId::Constant<0x70672e646f6f72ULL>();

template <typename Number>
bool ParseNumber(std::string_view field, Number& value)
{
    // 使用固定小数点语义，并兼容旧版 Apple 标准库。
    std::istringstream number{std::string{field}};
    number.imbue(std::locale::classic());
    return (number >> std::noskipws >> value) && number.eof();
}

inline bool ParseCount(std::string_view field, std::size_t& value)
{
    return !field.empty() && field.front() >= '0' && field.front() <= '9' && ParseNumber(field, value);
}

inline bool ParseSample(std::string_view row, DoorSample& sample)
{
    std::array<std::string_view, 4> fields;
    for (auto& field : fields)
    {
        const auto tab = row.find('\t');
        if (tab == std::string_view::npos)
        {
            return false;
        }
        field = row.substr(0, tab);
        row.remove_prefix(tab + 1);
    }
    const auto& [step, delta, presses, held] = fields;
    sample.Held = held == "1";
    return ParseCount(step, sample.Step) && ParseNumber(delta, sample.DeltaSeconds) &&
           std::isfinite(sample.DeltaSeconds) && sample.DeltaSeconds > 0 && ParseCount(presses, sample.Presses) &&
           (sample.Held || held == "0") && ParseNumber(row, sample.X) && std::isfinite(sample.X);
}
[[nodiscard]] inline Result<std::vector<DoorSample>> ReadSamples(std::istream& input)
{
    std::vector<DoorSample> samples;
    std::string line;
    while (std::getline(input, line))
    {
        DoorSample sample;
        auto row = std::string_view{line};
        if (row.ends_with('\r'))
        {
            row.remove_suffix(1);
        }
        if (!ParseSample(row, sample) || sample.Step != samples.size() + 1)
        {
            return std::unexpected(Error{kErrorDomain, 3});
        }
        samples.push_back(sample);
    }
    if (input.bad() || !input.eof() || samples.empty())
    {
        return std::unexpected(Error{kErrorDomain, 3});
    }
    return samples;
}
} // namespace door_replay

[[nodiscard]] inline Result<std::vector<DoorSample>> ReadDoorReplay(std::string_view path)
{
    std::ifstream file{std::string{path}};
    if (!file)
    {
        return std::unexpected(Error{door_replay::kErrorDomain, 2});
    }
    return door_replay::ReadSamples(file);
}
} // namespace pg::editor
