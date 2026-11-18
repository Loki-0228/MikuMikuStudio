#pragma once

#include <cstddef>
#include <string>
#include <vector>
#include <array>
#include <cstdint>
#include <memory>
#include <utility>

namespace mikumikustudio::mdl { struct ModelRecord; struct MorphRecord; struct BoneRecord; struct DisplayGroup; }
namespace mikumikustudio::text_encoding {
// PMM has fixed byte fields and no declared code page.
bool Decode(const char* bytes, unsigned int codePage, std::wstring& result);
bool EncodeExact(const wchar_t* text, unsigned int codePage, std::string& result);
// Previous PMX fixed-byte mirror: CP932 with its current-CRT-locale
// fallback, then byte truncation with space for NUL, even inside a DBCS pair.
// This is not a reversible display encoding and does not change the locale.
void EncodePmxMirror(char* destination, std::size_t capacity, const wchar_t* text);
// Current fixed PMX identity; full Unicode captions stay in model metadata.
void EncodePmxName(char* destination, std::size_t capacity, const wchar_t* text);
// Only accept a legacy token at the same index when both table sizes agree.
bool MatchesOldPmxName(const char* saved, const wchar_t* text, std::size_t capacity);
std::array<unsigned int, 6> PathDecodingOrder();
bool EncodePath(char* destination, std::size_t capacity, const wchar_t* path);
// Use marked UTF-8 if an unmarked PMM path would select a different file.
bool EncodeProjectPath(char* destination, std::size_t capacity, const wchar_t* path);
bool IsLegacyPathEncoding(const char* encoded, const wchar_t* path);
bool EncodeDisplay(char* destination, std::size_t capacity, const wchar_t* text);
std::wstring Display(const char* text);
std::wstring LegacyFilename(const char* text, const wchar_t* resolvedPath);
bool HasUtf8Bom(const char* text);
std::wstring ModelName(const mdl::ModelRecord& model, bool english);
using MaterialNames = std::vector<std::array<std::wstring,2>>;
void SetMaterialNames(const mdl::ModelRecord&,MaterialNames);
void ForgetMaterialNames(const mdl::ModelRecord&);
std::wstring MaterialName(const mdl::ModelRecord&,std::size_t index,bool english);
// Prefer model metadata in the selected language; use the source filename only
// when neither name field contains a name.
std::wstring ModelLabel(const mdl::ModelRecord& model, bool english);
std::wstring MorphName(const mdl::MorphRecord& morph, bool english);
std::wstring BoneName(const mdl::BoneRecord& bone, bool english);
// Preserve PMX group names outside the fixed legacy display-group layout.
void SetDisplayGroupName(const mdl::ModelRecord& model, const mdl::DisplayGroup& group,
                         const wchar_t* native, const wchar_t* english);
void ForgetDisplayGroupNames(const mdl::ModelRecord& model);
// Exact internal sidecar state, including absence and the legacy-name cache.
// These helpers do not change the fixed native model or public plugin ABI.
struct DisplayGroupTextState {
    bool present = false;
    std::array<std::wstring, 2> names;
    std::array<std::string, 2> legacy;
};
bool CaptureDisplayGroupText(const mdl::ModelRecord&, const mdl::DisplayGroup&, DisplayGroupTextState&);
bool MatchesDisplayGroupText(const mdl::ModelRecord&, const mdl::DisplayGroup&, const DisplayGroupTextState&) noexcept;
class PreparedDisplayGroupTextBatch {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    PreparedDisplayGroupTextBatch() noexcept;
    ~PreparedDisplayGroupTextBatch();
    PreparedDisplayGroupTextBatch(PreparedDisplayGroupTextBatch&&) noexcept;
    PreparedDisplayGroupTextBatch& operator=(PreparedDisplayGroupTextBatch&&) noexcept;
    PreparedDisplayGroupTextBatch(const PreparedDisplayGroupTextBatch&) = delete;
    PreparedDisplayGroupTextBatch& operator=(const PreparedDisplayGroupTextBatch&) = delete;
    // UI-thread preparation may allocate. Invalid, duplicate and foreign-owned
    // targets return false without changing any sidecar or an existing batch.
    bool Prepare(const mdl::ModelRecord&, const std::vector<std::pair<const mdl::DisplayGroup*, DisplayGroupTextState>>&);
    bool IsCurrent() const noexcept;
    // Requires IsCurrent at the final publication boundary. Exchanges prepared
    // map nodes without allocation; old nodes are released with this object.
    void Publish() noexcept;
    std::uint64_t RetainedBytes() const noexcept;
};
std::wstring DisplayGroupName(const mdl::DisplayGroup& group, bool english);
// Display-only dictionary translation. Raw name accessors above remain suitable
// for file formats, motion matching, and plugin identities.
std::wstring BoneLabel(const mdl::BoneRecord& bone, bool english);
std::wstring MorphLabel(const mdl::MorphRecord& morph, bool english);
std::wstring DisplayGroupLabel(const mdl::DisplayGroup& group, bool english);
std::wstring MaterialTextLabel(const std::wstring& native, const std::wstring& alternate, bool english);
std::wstring MaterialLabel(const mdl::ModelRecord& model, std::size_t index, bool english);
// Message boxes whose text comes from the byte-exact Shift-JIS literals of the
// original image (the JP branches) or from plain ASCII (the EN branches).
// MessageBoxA would decode those bytes with the *system* code page and garble
// every Japanese line on a non-Japanese Windows, so decode as CP932 and call
// MessageBoxW.  owner is an HWND (kept as void* so this header stays
// Windows-free); the return value matches MessageBoxW.
int MessageBoxJp(void* owner, const char* body, const char* caption,
                 unsigned int flags);
}
