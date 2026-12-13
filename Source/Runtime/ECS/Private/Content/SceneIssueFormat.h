#pragma once

#include "SceneContentIdentity.h"

#include <SceneContentTypes.h>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace pg::scene::detail
{
[[nodiscard]] inline std::string FormatPlacements(const std::vector<PlacementId>& path)
{
    std::string description{"/"};
    for (const auto id : path)
    {
        description += WriteId(id) + "/";
    }
    return description;
}

[[nodiscard]] inline std::string_view IssueName(ContentIssueReason reason)
{
    constexpr std::array<std::string_view, 23> kNames{
        "InvalidSyntax",         "UnsupportedVersion",
        "InvalidKind",           "InvalidStructure",
        "InvalidIdentity",       "DuplicateIdentity",
        "InvalidValue",          "DuplicateKey",
        "MissingAsset",          "AssetMismatch",
        "PlacementCycle",        "MissingParent",
        "ParentCycle",           "UnknownComponent",
        "UnknownField",          "IncompatibleField",
        "MissingOverrideTarget", "DuplicateOverride",
        "UnresolvedReference",   "ReferenceTypeMismatch",
        "StartupCycle",          "ComponentPreparationFailed",
        "MissingField",
    };
    static_assert(kNames.size() == static_cast<std::size_t>(ContentIssueReason::kMissingField) + 1);
    return kNames.at(static_cast<std::size_t>(reason));
}

[[nodiscard]] inline std::string FormatIssue(const ContentIssue& issue, std::string_view documentPath,
                                             std::string_view sourcePath)
{
    std::string result(IssueName(issue.Reason));
    result += " document=" + WriteId(issue.Document);
    if (!documentPath.empty())
    {
        result += " (" + std::string(documentPath) + ")";
    }
    result += " source=" + WriteId(issue.SourceAsset);
    if (!sourcePath.empty())
    {
        result += " (" + std::string(sourcePath) + ")";
    }
    result += " placements=" + FormatPlacements(issue.Placements);
    result +=
        " node=" + WriteId(issue.Node) + " component=" + WriteId(issue.Component) + " field=" + WriteId(issue.Field);
    if (!issue.Path.empty())
    {
        result += " path=" + issue.Path;
    }
    if (issue.Target)
    {
        if (const auto& top = issue.Target->TopPlacement)
        {
            result += " targetPlacement=" + WriteId(*top);
        }
        result +=
            " targetObject=" + FormatPlacements(issue.Target->Object.Placements) + WriteId(issue.Target->Object.Node);
    }
    for (const auto& edge : issue.DependencyCycle)
    {
        result += "\n  instance=" + FormatPlacements(edge.Instance);
        if (const auto* field = std::get_if<FieldKey>(&edge.Cause))
        {
            result += " object=" + FormatPlacements(field->Object.Placements) + WriteId(field->Object.Node) +
                      " component=" + WriteId(field->Component) + " field=" + WriteId(field->Field);
        }
        else
        {
            result += " anchor";
        }
        result += " target=" + FormatPlacements(edge.Target.Instance) + ":" +
                  FormatPlacements(edge.Target.Object.Placements) + WriteId(edge.Target.Object.Node);
    }
    return result;
}

} // namespace pg::scene::detail
