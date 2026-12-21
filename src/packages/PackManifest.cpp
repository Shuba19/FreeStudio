#include "freestudio/packages/PackManifest.hpp"

#include <algorithm>
#include <array>
#include <cctype>

namespace freestudio::packages {

namespace {

bool isSegmentChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
}

bool endsWith(std::string_view s, std::string_view suffix)
{
    if (suffix.size() > s.size())
        return false;
    return std::equal(suffix.rbegin(), suffix.rend(), s.rbegin(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    });
}

} // namespace

bool isValidPackId(std::string_view id)
{
    if (id.empty() || id.size() > 128)
        return false;
    int segments = 0;
    std::size_t start = 0;
    while (start <= id.size()) {
        const auto dot = id.find('.', start);
        const auto seg = id.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
        if (seg.empty() || !std::all_of(seg.begin(), seg.end(), isSegmentChar))
            return false;
        ++segments;
        if (dot == std::string_view::npos)
            break;
        start = dot + 1;
    }
    return segments >= 2;
}

bool isValidVersion(std::string_view version)
{
    int parts = 0;
    std::size_t i = 0;
    while (i < version.size()) {
        const auto begin = i;
        while (i < version.size() && std::isdigit(static_cast<unsigned char>(version[i])))
            ++i;
        const auto len = i - begin;
        if (len == 0 || (len > 1 && version[begin] == '0'))
            return false;
        ++parts;
        if (i == version.size())
            break;
        if (version[i] != '.')
            return false;
        ++i;
        if (i == version.size())
            return false; // trailing dot
    }
    return parts == 3;
}

bool isSafeEntryPath(std::string_view path)
{
    if (path.empty() || path.front() == '/' || path.find('\\') != std::string_view::npos ||
        path.find(':') != std::string_view::npos)
        return false;
    std::size_t start = 0;
    while (true) {
        const auto slash = path.find('/', start);
        const auto seg = path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
        if (seg.empty() || seg == "." || seg == "..")
            return false;
        if (slash == std::string_view::npos)
            return true;
        start = slash + 1;
    }
}

bool isAllowedFileType(std::string_view path)
{
    static constexpr std::array<std::string_view, 7> kBlocked{".so", ".dll", ".dylib", ".exe", ".sh", ".py", ".appimage"};
    return std::none_of(kBlocked.begin(), kBlocked.end(), [&](std::string_view ext) { return endsWith(path, ext); });
}

std::vector<ValidationError> validate(const PackManifest& m)
{
    std::vector<ValidationError> errors;
    if (!isValidPackId(m.id))
        errors.push_back({"id", "must be reverse-DNS with lowercase letters, digits and dashes"});
    if (m.name.empty())
        errors.push_back({"name", "is required"});
    if (!isValidVersion(m.version))
        errors.push_back({"version", "must be MAJOR.MINOR.PATCH"});
    if (m.license.empty())
        errors.push_back({"license", "an SPDX license identifier is required"});
    for (const auto& f : m.files) {
        if (!isSafeEntryPath(f.path))
            errors.push_back({"files", "unsafe path: " + f.path});
        else if (!isAllowedFileType(f.path))
            errors.push_back({"files", "executable files are not allowed: " + f.path});
        if (f.sha256.rfind("sha256:", 0) != 0)
            errors.push_back({"files", "missing sha256 for: " + f.path});
    }
    for (const auto& p : m.plugins) {
        if (p.format != "lv2" && p.format != "clap" && p.format != "vst3")
            errors.push_back({"requires.plugins", "unknown plugin format: " + p.format});
    }
    return errors;
}

} // namespace freestudio::packages
