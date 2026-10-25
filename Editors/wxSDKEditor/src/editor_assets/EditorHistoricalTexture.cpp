#include "editor_assets/EditorHistoricalTexture.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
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

namespace
{
// Normalized ID of a root-relative file without its 4-character extension.
bool IdOfFile(const std::filesystem::path& relative, std::string& id)
{
    std::string source;
    try { source = relative.generic_string(); }
    catch (...) { return false; }
    if (source.size() <= 4) return false;
    source.resize(source.size() - 4);
    return NormalizeEditorTextureReference(source, id);
}

constexpr std::size_t MaximumSequenceBytes = 64u * 1024u;
constexpr std::size_t MaximumSequenceFrames = 4096;
}

EditorTextureSequence ParseEditorTextureSequence(std::string_view text)
{
    EditorTextureSequence sequence;
    std::size_t position = 0;
    const auto terminator = [](char c) { return c == '\r' || c == '\n'; };
    // IReader::r_string.
    const auto line = [&]()
    {
        std::string value;
        while (position < text.size())
        {
            if (terminator(text[position]))
            {
                ++position;
                if (position < text.size() && terminator(text[position])) ++position;
                return value;
            }
            value.push_back(text[position++]);
        }
        return value;
    };
    const auto lower = [](std::string value)
    {
        for (char& c : value) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return value;
    };
    std::string rate = line();
    if (lower(rate) == "cycled")
    {
        sequence.cycled = true;
        rate = line();
    }
    sequence.framesPerSecond = static_cast<unsigned>((std::max)(0, std::atoi(rate.c_str())));
    while (position < text.size() && sequence.frames.size() < MaximumSequenceFrames)
    {
        std::string frame = line();
        // _Trim: leading and trailing blanks.
        const auto blank = [](char c) { return c == ' ' || c == '\t'; };
        while (!frame.empty() && blank(frame.back())) frame.pop_back();
        std::size_t first = 0;
        while (first < frame.size() && blank(frame[first])) ++first;
        frame.erase(0, first);
        if (!frame.empty()) sequence.frames.push_back(std::move(frame));
    }
    return sequence;
}

std::string DescribeEditorTextureSequenceFrame(const EditorTextureSequenceFrame& frame)
{
    if (!frame.present) return {};
    std::string text = "frame " + std::to_string(frame.frameIndex + 1) + " of " +
        std::to_string(frame.frames) + " (" + frame.frame + "), " +
        std::to_string(frame.framesPerSecond) + " fps";
    if (frame.cycled) text += ", cycled";
    if (frame.skipped) text += ", " + std::to_string(frame.skipped) + " earlier frame(s) without a .dds";
    return text;
}

void EditorHistoricalTextureCatalog::Clear()
{
    root_.clear();
    entries_.clear();
    sequences_.clear();
    videos_.clear();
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
    std::vector<std::filesystem::path> listing, sequenceFiles, videoFiles;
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
        if (extension == L".dds") listing.push_back(entry.path().lexically_relative(canonical));
        else if (extension == L".seq") sequenceFiles.push_back(entry.path());
        else if (extension == L".avi") videoFiles.push_back(entry.path().lexically_relative(canonical));
    }
    BuildFromListing(canonical, listing);
    for (const auto& file : sequenceFiles)
    {
        EditorTextureSequence sequence;
        const auto size = std::filesystem::file_size(file, error);
        std::string text;
        if (error || size > MaximumSequenceBytes)
            sequence.reason = "Texture sequence file is unreadable or larger than 64 KiB.";
        else
        {
            text.resize(static_cast<std::size_t>(size));
            std::ifstream stream(file, std::ios::binary);
            if (!stream.read(text.data(), static_cast<std::streamsize>(text.size())))
                sequence.reason = "Texture sequence file could not be read.";
            else sequence = ParseEditorTextureSequence(text);
        }
        AddSequence(file.lexically_relative(canonical), std::move(sequence));
    }
    for (const auto& file : videoFiles) AddVideo(file);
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
        std::string id;
        if (!IdOfFile(relative, id)) { ++statistics_.skippedOther; continue; }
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

void EditorHistoricalTextureCatalog::AddSequence(const std::filesystem::path& relativeSeqPath,
    EditorTextureSequence sequence)
{
    std::string id;
    if (!IdOfFile(relativeSeqPath, id)) { ++statistics_.skippedOther; return; }
    sequence.relativePath = relativeSeqPath;
    const auto inserted = sequences_.emplace(id, std::move(sequence));
    if (!inserted.second)
    {
        inserted.first->second.ambiguous = true;
        ++statistics_.collisions;
    }
    statistics_.sequences = sequences_.size();
}

void EditorHistoricalTextureCatalog::AddVideo(const std::filesystem::path& relativeAviPath)
{
    std::string id;
    if (!IdOfFile(relativeAviPath, id)) { ++statistics_.skippedOther; return; }
    videos_.emplace(id, relativeAviPath);
    statistics_.videos = videos_.size();
}

const EditorTextureSequence* EditorHistoricalTextureCatalog::FindSequence(std::string_view id) const
{
    const auto found = sequences_.find(std::string(id));
    return found == sequences_.end() ? nullptr : &found->second;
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
    if (videos_.count(result.id))
    {
        result.status = EditorTextureResolutionStatus::Unsupported;
        result.reason = "The engine plays " + result.id + ".avi here; video textures are not previewed.";
        return result;
    }
    if (const auto sequence = sequences_.find(result.id); sequence != sequences_.end())
    {
        const EditorTextureSequence& seq = sequence->second;
        if (seq.ambiguous)
        {
            result.status = EditorTextureResolutionStatus::Ambiguous;
            result.reason = "Several texture sequence files differ only by letter case.";
            return result;
        }
        if (!seq.reason.empty())
        {
            result.status = EditorTextureResolutionStatus::Missing;
            result.reason = seq.reason;
            return result;
        }
        // CRender::texture_load: the name up to its first '.', plus ".dds".
        for (std::size_t index = 0; index < seq.frames.size(); ++index)
        {
            const std::string& frame = seq.frames[index];
            std::string frameId;
            if (!NormalizeEditorTextureReference(frame.substr(0, frame.find('.')), frameId)) continue;
            const auto found = entries_.find(frameId);
            if (found == entries_.end() || found->second.size() != 1) continue;
            result.status = EditorTextureResolutionStatus::Resolved;
            result.relativePath = found->second.front();
            result.sequence.present = true;
            result.sequence.sequencePath = seq.relativePath;
            result.sequence.frame = frame;
            result.sequence.frameIndex = index;
            result.sequence.frames = seq.frames.size();
            result.sequence.skipped = index;
            result.sequence.framesPerSecond = seq.framesPerSecond;
            result.sequence.cycled = seq.cycled;
            return result;
        }
        result.status = EditorTextureResolutionStatus::Missing;
        result.reason = "Texture sequence " + result.id + ".seq lists " +
            std::to_string(seq.frames.size()) + " frame(s); none has a .dds.";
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
    case EditorTextureResolutionStatus::Unsupported: return "Unsupported";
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

namespace
{
std::string_view Trim(std::string_view text)
{
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!text.empty() && space(text.front())) text.remove_prefix(1);
    while (!text.empty() && space(text.back())) text.remove_suffix(1);
    return text;
}

// Text between "<name>[" and the next ']' (empty when absent).
std::string Bracketed(std::string_view text, std::string_view name)
{
    const std::size_t start = text.find(std::string(name) + "[");
    if (start == std::string_view::npos) return {};
    const std::size_t first = start + name.size() + 1;
    const std::size_t end = text.find(']', first);
    return end == std::string_view::npos ? std::string() : std::string(text.substr(first, end - first));
}

float LeadingFloat(std::string_view text)
{
    const std::string value(Trim(text));
    char* end = nullptr;
    const float parsed = std::strtof(value.c_str(), &end);
    return end == value.c_str() ? 0.0f : parsed;
}
}

bool EditorTextureDescriptions::Load(const std::filesystem::path& file, std::string* reason,
    std::size_t maximumBytes)
{
    Clear();
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    if (error) return Fail("textures.ltx is absent or unreadable", reason);
    if (size > maximumBytes) return Fail("textures.ltx exceeds the size limit", reason);
    std::ifstream stream(file, std::ios::binary);
    std::string text(static_cast<std::size_t>(size), '\0');
    if (!stream || !stream.read(text.data(), static_cast<std::streamsize>(text.size())))
        return Fail("textures.ltx could not be read", reason);
    Parse(text);
    return true;
}

void EditorTextureDescriptions::Parse(std::string_view text)
{
    Clear();
    std::string section;
    while (!text.empty())
    {
        const std::size_t newline = text.find('\n');
        std::string_view line = text.substr(0, newline);
        text = newline == std::string_view::npos ? std::string_view() : text.substr(newline + 1);
        const std::size_t comment = line.find(';');
        if (comment != std::string_view::npos) line = line.substr(0, comment);
        line = Trim(line);
        if (line.empty()) continue;
        if (line.front() == '[')
        {
            const std::size_t close = line.find(']');
            section.assign(line.substr(1, close == std::string_view::npos ? std::string_view::npos : close - 1));
            std::transform(section.begin(), section.end(), section.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            continue;
        }
        const std::size_t equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        std::string id;
        if (!NormalizeEditorTextureReference(Trim(line.substr(0, equals)), id)) continue;
        const std::string_view value = Trim(line.substr(equals + 1));
        if (section == "association")
        {
            // sscanf("%[^,],%f") in CResourceManager::OnDeviceCreate.
            EditorTextureAssociation association;
            const std::size_t comma = value.find(',');
            association.detail = std::string(Trim(value.substr(0, comma)));
            if (comma != std::string_view::npos) association.scale = LeadingFloat(value.substr(comma + 1));
            association.usage = Bracketed(value, "usage");
            associations_[id] = std::move(association);
        }
        else if (section == "specification")
        {
            EditorTextureSpecification specification;
            specification.bumpMode = Bracketed(value, "bump_mode");
            specification.material = LeadingFloat(Bracketed(value, "material"));
            specifications_[id] = std::move(specification);
        }
    }
    loaded_ = true;
}

void EditorTextureDescriptions::Clear()
{
    associations_.clear();
    specifications_.clear();
    loaded_ = false;
}

const EditorTextureAssociation* EditorTextureDescriptions::FindAssociation(std::string_view textureId) const
{
    const auto found = associations_.find(std::string(textureId));
    return found == associations_.end() ? nullptr : &found->second;
}

const EditorTextureSpecification* EditorTextureDescriptions::FindSpecification(std::string_view textureId) const
{
    const auto found = specifications_.find(std::string(textureId));
    return found == specifications_.end() ? nullptr : &found->second;
}
