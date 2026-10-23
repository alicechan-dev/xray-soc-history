#include "editor_assets/EditorHistoricalTexture.h"

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <system_error>

namespace
{
bool Fail(const char* message, std::string* reason)
{
    if (reason) *reason = message;
    return false;
}

bool IsInside(const std::filesystem::path& root, const std::filesystem::path& candidate)
{
    auto r = root.begin();
    auto c = candidate.begin();
    for (; r != root.end(); ++r, ++c)
    {
        if (c == candidate.end()) return false;
        // Windows paths compare case-insensitively.
        std::wstring left = r->wstring(), right = c->wstring();
        std::transform(left.begin(), left.end(), left.begin(), ::towlower);
        std::transform(right.begin(), right.end(), right.begin(), ::towlower);
        if (left != right) return false;
    }
    return true;
}

bool IsLink(const std::filesystem::directory_entry& entry)
{
    std::error_code error;
    const auto status = entry.symlink_status(error);
    if (error) return true;
    if (std::filesystem::is_symlink(status)) return true;
#if defined(_MSC_VER)
    if (status.type() == std::filesystem::file_type::junction) return true;
#endif
    return false;
}
}

bool NormalizeEditorTextureReference(std::string_view reference, std::string& id,
    std::string* reason)
{
    id.clear();
    if (reference.empty()) return Fail("Texture reference is empty.", reason);
    if (reference.size() > 240) return Fail("Texture reference is too long.", reason);
    std::string value;
    value.reserve(reference.size());
    for (char ch : reference)
    {
        const unsigned char code = static_cast<unsigned char>(ch);
        if (code < 0x20 || code == 0x7f)
            return Fail("Texture reference contains a control character.", reason);
        if (ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' ||
            ch == '>' || ch == '|')
            return Fail("Texture reference contains a drive, stream or wildcard character.", reason);
        if (ch == '/') ch = '\\';
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        value.push_back(ch);
    }
    if (value.front() == '\\')
        return Fail("Texture reference is absolute or UNC.", reason);
    std::size_t begin = 0;
    while (begin <= value.size())
    {
        const std::size_t end = value.find('\\', begin);
        const std::string_view component = std::string_view(value).substr(begin,
            end == std::string::npos ? std::string::npos : end - begin);
        if (component.empty())
            return Fail("Texture reference has an empty path component.", reason);
        if (component == "." || component == "..")
            return Fail("Texture reference contains a traversal component.", reason);
        if (component.back() == '.' || component.back() == ' ')
            return Fail("Texture reference component ends with a dot or space.", reason);
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    id = std::move(value);
    return true;
}

void EditorHistoricalTextureCatalog::Clear()
{
    root_.clear();
    entries_.clear();
    statistics_ = {};
    built_ = false;
    ++generation_;
}

bool EditorHistoricalTextureCatalog::Build(const std::filesystem::path& root,
    std::string* reason, const EditorTextureCatalogLimits& limits)
{
    Clear();
    std::error_code error;
    const auto canonical = std::filesystem::canonical(root, error);
    if (error || !std::filesystem::is_directory(canonical, error))
        return Fail("Texture root is not a readable directory.", reason);
    std::filesystem::recursive_directory_iterator it(canonical,
        std::filesystem::directory_options::skip_permission_denied, error), end;
    if (error) return Fail("Texture root cannot be listed.", reason);
    std::size_t files = 0;
    std::vector<std::filesystem::path> listing;
    EditorTextureCatalogStatistics skipped;
    for (; it != end; it.increment(error))
    {
        if (error) return Fail("Texture root listing failed.", reason);
        const std::filesystem::directory_entry& entry = *it;
        if (IsLink(entry))
        {
            ++skipped.skippedLinks;
            it.disable_recursion_pending();
            continue;
        }
        if (it.depth() > limits.maximumDepth)
        {
            it.disable_recursion_pending();
            ++skipped.skippedOther;
            continue;
        }
        if (!entry.is_regular_file(error)) continue;
        if (++files > limits.maximumFiles)
            return Fail("Texture root exceeds the file-count limit.", reason);
        std::wstring extension = entry.path().extension().wstring();
        std::transform(extension.begin(), extension.end(), extension.begin(), ::towlower);
        if (extension != L".dds") continue;
        listing.push_back(entry.path().lexically_relative(canonical));
    }
    BuildFromListing(canonical, listing);
    statistics_.skippedLinks += skipped.skippedLinks;
    statistics_.skippedOther += skipped.skippedOther;
    if (reason) reason->clear();
    return true;
}

void EditorHistoricalTextureCatalog::BuildFromListing(const std::filesystem::path& root,
    const std::vector<std::filesystem::path>& relativeDdsPaths)
{
    Clear();
    for (const auto& relative : relativeDdsPaths)
    {
        std::string idSource;
        try { idSource = relative.generic_string(); }
        catch (...) { ++statistics_.skippedOther; continue; }
        if (idSource.size() <= 4) { ++statistics_.skippedOther; continue; }
        idSource.resize(idSource.size() - 4);
        std::string id;
        if (!NormalizeEditorTextureReference(idSource, id))
        { ++statistics_.skippedOther; continue; }
        auto& paths = entries_[id];
        paths.push_back(relative);
        if (paths.size() == 2) ++statistics_.collisions;
    }
    for (auto& entry : entries_)
        std::sort(entry.second.begin(), entry.second.end());
    root_ = root;
    statistics_.textures = entries_.size();
    built_ = true;
}

EditorTextureResolution EditorHistoricalTextureCatalog::Resolve(
    std::string_view reference) const
{
    EditorTextureResolution result;
    if (!built_)
    {
        result.reason = "Texture root is not configured or indexed.";
        return result;
    }
    if (!NormalizeEditorTextureReference(reference, result.id, &result.reason))
    {
        result.status = EditorTextureResolutionStatus::InvalidReference;
        return result;
    }
    const auto found = entries_.find(result.id);
    if (found == entries_.end())
    {
        result.status = EditorTextureResolutionStatus::Missing;
        result.reason = "No .dds file matches the texture reference.";
        return result;
    }
    if (found->second.size() != 1)
    {
        result.status = EditorTextureResolutionStatus::Ambiguous;
        result.reason = "Several files differ only by letter case.";
        return result;
    }
    result.status = EditorTextureResolutionStatus::Resolved;
    result.relativePath = found->second.front();
    return result;
}

EditorTextureLoadStatus LoadEditorHistoricalTexture(const std::filesystem::path& root,
    const std::filesystem::path& relativePath, EditorDdsTexture& texture,
    std::string* reason, const EditorDdsLimits& limits)
{
    std::error_code error;
    const auto canonicalRoot = std::filesystem::canonical(root, error);
    if (error) { if (reason) *reason = "Texture root is unavailable."; return EditorTextureLoadStatus::Unavailable; }
    if (relativePath.empty() || relativePath.is_absolute() || relativePath.has_root_name())
    { if (reason) *reason = "Texture path is not relative."; return EditorTextureLoadStatus::InvalidReference; }
    const auto file = std::filesystem::canonical(canonicalRoot / relativePath, error);
    if (error) { if (reason) *reason = "Texture file is absent."; return EditorTextureLoadStatus::Missing; }
    if (!IsInside(canonicalRoot, file))
    { if (reason) *reason = "Texture path resolves outside the texture root."; return EditorTextureLoadStatus::InvalidReference; }
    if (!std::filesystem::is_regular_file(file, error))
    { if (reason) *reason = "Texture path is not a regular file."; return EditorTextureLoadStatus::Missing; }
    const auto bytes = std::filesystem::file_size(file, error);
    if (error || bytes > limits.maximumFileBytes)
    { if (reason) *reason = "Texture file exceeds the size limit."; return EditorTextureLoadStatus::Malformed; }
    std::vector<std::uint8_t> data(static_cast<std::size_t>(bytes));
    std::ifstream stream(file, std::ios::binary);
    if (!stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())))
    { if (reason) *reason = "Texture file could not be read."; return EditorTextureLoadStatus::Malformed; }
    switch (DecodeEditorDdsTexture(data.data(), data.size(), texture, reason, limits))
    {
    case EditorTextureDecodeStatus::Decoded: return EditorTextureLoadStatus::Loaded;
    case EditorTextureDecodeStatus::UnsupportedFormat: return EditorTextureLoadStatus::UnsupportedFormat;
    case EditorTextureDecodeStatus::Malformed: return EditorTextureLoadStatus::Malformed;
    }
    return EditorTextureLoadStatus::Malformed;
}

const char* ToString(EditorTextureResolutionStatus value)
{
    switch (value)
    {
    case EditorTextureResolutionStatus::Resolved: return "Resolved";
    case EditorTextureResolutionStatus::Missing: return "Missing";
    case EditorTextureResolutionStatus::Ambiguous: return "Ambiguous";
    case EditorTextureResolutionStatus::InvalidReference: return "InvalidReference";
    case EditorTextureResolutionStatus::NoCatalog: return "NoCatalog";
    }
    return "Unknown";
}

const char* ToString(EditorTextureLoadStatus value)
{
    switch (value)
    {
    case EditorTextureLoadStatus::Loaded: return "Loaded";
    case EditorTextureLoadStatus::Missing: return "Missing";
    case EditorTextureLoadStatus::Ambiguous: return "Ambiguous";
    case EditorTextureLoadStatus::InvalidReference: return "InvalidReference";
    case EditorTextureLoadStatus::UnsupportedFormat: return "UnsupportedFormat";
    case EditorTextureLoadStatus::Malformed: return "Malformed";
    case EditorTextureLoadStatus::Unavailable: return "Unavailable";
    }
    return "Unknown";
}
