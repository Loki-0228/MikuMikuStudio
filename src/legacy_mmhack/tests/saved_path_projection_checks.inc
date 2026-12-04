#include <fstream>
#include <iterator>
#include <thread>

namespace saved_path_checks {
namespace path = mme_re::mmhack::saved_path_projection;
namespace fs = std::filesystem;
inline std::string Read(const fs::path& file) {
  std::ifstream input(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), {}};
}
inline void Write(const fs::path& file, const std::string& bytes) {
  std::ofstream output(file, std::ios::binary | std::ios::trunc);
  output.write(bytes.data(), std::streamsize(bytes.size())); output.close();
  require(bool(output));
}
struct Folder {
  fs::path root;
  std::vector<fs::path> files, directories;
  Folder() {
    wchar_t temporary[32768]{};
    const auto count = GetTempPathW(DWORD(std::size(temporary)), temporary);
    require(count && count < std::size(temporary));
    for (unsigned attempt = 0; attempt < 64; ++attempt) {
      root = fs::path(temporary) / (L"MMS Saved Path Canonical Folder " + std::to_wstring(GetCurrentProcessId()) +
          L" " + std::to_wstring(GetTickCount64()) + L" " + std::to_wstring(attempt));
      if (CreateDirectoryW(root.c_str(), nullptr)) return;
      require(GetLastError() == ERROR_ALREADY_EXISTS);
    }
    require(false);
  }
  fs::path File(const wchar_t* name) { auto file = root / name; files.push_back(file); return file; }
  ~Folder() {
    for (const auto& file : files) DeleteFileW(file.c_str());
    for (auto it = directories.rbegin(); it != directories.rend(); ++it) RemoveDirectoryW(it->c_str());
    RemoveDirectoryW(root.c_str());
  }
};
inline std::string WideBytes(const std::wstring& text, bool little) {
  std::string bytes(text.size() * 2, '\0');
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto value = unsigned(text[i]);
    bytes[2 * i + (little ? 0 : 1)] = char(value & 0xff);
    bytes[2 * i + (little ? 1 : 0)] = char(value >> 8);
  }
  return bytes;
}
inline path::Paths TextPaths() {
  path::Paths paths;
  paths.objects = {{L"C:\\SHORT~1\\model.pmx", L"C:\\Canonical_\u65e5\u672c\U0001f642\\model.pmx"},
                   {L"C:\\same\\neighbor.x", L"C:\\same\\neighbor.x"}};
  paths.parents = {{L"C:\\SHORT~1", L"C:\\Canonical_\u65e5\u672c\U0001f642"}};
  return paths;
}
inline BOOL WINAPI RejectNotification(const wchar_t*, std::uint64_t, std::uint64_t) noexcept { return FALSE; }
enum class FailureNames { Unchanged, OriginalAtBackup, WrongBackupIdentity, UnexpectedTarget };
struct FileFault {
  DWORD error = ERROR_UNABLE_TO_REMOVE_REPLACED;
  FailureNames names = FailureNames::Unchanged;
  bool failCopy = false, partialCopy = false, sawBackup = false, copyExclusive = false;
  unsigned copies = 0;
  path::FileStamp original;
  const std::string* originalBytes = nullptr;
  wchar_t target[32768]{}, temporary[32768]{}, backup[32768]{}, held[32768]{};
};
inline FileFault& Fault() { static FileFault value; return value; }
inline BOOL WriteNative(const wchar_t* file, const char* bytes, DWORD size, DWORD creation,
                        const FILETIME* time = nullptr) {
  path::Handle handle{CreateFileW(file, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
      nullptr, creation, FILE_ATTRIBUTE_NORMAL, nullptr)};
  if (handle.value == INVALID_HANDLE_VALUE) return FALSE;
  DWORD written = 0;
  if (!WriteFile(handle.value, bytes, size, &written, nullptr) || written != size) return FALSE;
  return !time || SetFileTime(handle.value, nullptr, nullptr, time);
}
inline BOOL WINAPI FailedReplace(LPCWSTR target, LPCWSTR replacement, LPCWSTR backup,
                                 DWORD, LPVOID, LPVOID) {
  auto& fault = Fault();
  if (!backup) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
  fault.sawBackup = true;
  wcscpy_s(fault.target, target); wcscpy_s(fault.temporary, replacement); wcscpy_s(fault.backup, backup);
  if (fault.names == FailureNames::WrongBackupIdentity) {
    wcscpy_s(fault.held, backup); wcscat_s(fault.held, L".held");
    if (!MoveFileW(target, fault.held) || !WriteNative(backup, fault.originalBytes->data(),
        DWORD(fault.originalBytes->size()), TRUNCATE_EXISTING, &fault.original.info.ftLastWriteTime)) return FALSE;
  } else if (fault.names != FailureNames::Unchanged) {
    if (!MoveFileExW(target, backup, MOVEFILE_REPLACE_EXISTING)) return FALSE;
    if (fault.names == FailureNames::UnexpectedTarget &&
        !WriteNative(target, "unexpected target", 17, CREATE_NEW)) return FALSE;
  }
  SetLastError(fault.error);
  return FALSE;
}
inline BOOL WINAPI FailedCopy(LPCWSTR source, LPCWSTR target, BOOL exclusive) {
  auto& fault = Fault(); ++fault.copies; fault.copyExclusive = exclusive != FALSE;
  if (fault.failCopy) {
    if (fault.partialCopy && !WriteNative(target, "partial recovery", 16, CREATE_NEW)) return FALSE;
    SetLastError(ERROR_DISK_FULL); return FALSE;
  }
  return CopyFileW(source, target, exclusive);
}
enum class CaptureAction { Write, Missing, Throw, Allocation, Reenter, SinkReenter, SinkThrow, Stale, Future, Directory };
struct CaptureFixture {
  NativeHost native;
  ModelMap records;
  Folder folder;
  fs::path pmm = folder.File(L"capture.pmm"), emm = folder.File(L"capture.emm");
  std::string raw, output = "previous complete capture";
  CaptureAction action = CaptureAction::Write;
  HRESULT writerResult = S_OK, sinkResult = S_OK, nestedResult = S_OK;
  unsigned writers = 0, sinks = 0;
  CaptureFixture() {
    native.models = native.accessories = 1;
    native.EnablePoint(); native.point_expected_identity_reads = 0;
    native.state.set_native_host(true);
    for (unsigned slot : {0u, 2u}) {
      const auto alias = slot ? native.accessory_ids[0] : native.model_ids[0];
      auto& record = records[alias]; record.id = alias;
      record.kind = slot ? ModelKind::accessory : ModelKind::pmd;
      record.order = slot ? -1 : 7;
      record.source = native.storage[slot].data() + native.base_offset[slot];
      record.retained_resource = &native.resources[slot];
      record.source_path = native.paths[slot];
      require(mikumikustudio::legacy_path_encoding::Encode(record.source_path.c_str(), 256, record.filename));
    }
    native.state.active_models = &records; native.state.assignments_ready = true;
    native.state.pending_saved_pmms.push_back({L"queued-original.pmm"});
    raw = "[Object]\nPmd1=" + path::Encode(native.paths[0], false, false) +
        "\nAcs1=" + path::Encode(native.paths[2], false, false) + "\n[Effect]\nPmd1.show=false\n";
  }
  static HRESULT WINAPI Writer(void* context, const wchar_t* project) {
    auto& f = *static_cast<CaptureFixture*>(context); ++f.writers;
    require(path::Equal(project, f.pmm.native()));
    if (f.writerResult != S_OK) return f.writerResult;
    if (f.action == CaptureAction::Throw) throw std::runtime_error("capture writer exception");
    if (f.action == CaptureAction::Allocation) throw std::bad_alloc();
    if (f.action == CaptureAction::Missing) return S_OK;
    if (f.action == CaptureAction::Reenter) f.nestedResult = f.Run();
    if (f.action == CaptureAction::Stale) f.native.state.assignments_ready = false;
    if (f.action == CaptureAction::Future) {
      f.native.paths[0] = L"C:\\future\\native-model-0.pmx";
      auto& record = f.records.at(f.native.model_ids[0]);
      record.source_path = f.native.paths[0];
      record.filename = path::Encode(record.source_path, false, false);
    }
    if (f.action == CaptureAction::Directory)
      return CreateDirectoryW(f.emm.c_str(), nullptr) ? S_OK : path::FileError();
    return WriteNative(f.emm.c_str(), f.raw.data(), DWORD(f.raw.size()), CREATE_NEW) ? S_OK : path::FileError();
  }
  static HRESULT WINAPI Sink(void* context, const void* data, std::uint64_t size) {
    auto& f = *static_cast<CaptureFixture*>(context); ++f.sinks;
    require(data && size && size <= path::MaxBytes);
    if (FAILED(f.sinkResult)) return f.sinkResult;
    if (f.action == CaptureAction::SinkThrow) throw std::runtime_error("capture sink exception");
    if (f.action == CaptureAction::SinkReenter) f.nestedResult = f.Run();
    f.output.assign(static_cast<const char*>(data), std::size_t(size));
    return S_OK;
  }
  HRESULT Run() { return capture_assignments(native.host, native.state, pmm.c_str(), Writer, this, Sink, this); }
  void Unchanged() {
    require(native.state.active_models == &records && native.state.pending_saved_pmms.size() == 1 &&
        native.state.pending_saved_pmms.front().path == L"queued-original.pmm" &&
        native.state.saved_pmm_result() == S_OK && native.state.object_backings.empty());
  }
};
inline void CaptureChecks(const fs::path& canonicalRoot = {}, const fs::path& projectedRoot = {}) {
  for (bool empty : {false, true}) {
    CaptureFixture f;
    if (empty) {
      f.native.models = f.native.accessories = 0;
      f.records.clear();
      f.raw = "[Object]\n[Effect]\nDefault=none\n";
    }
    HRESULT workerResult = S_OK;
    std::thread worker([&] { workerResult = f.Run(); });
    worker.join();
    require(workerResult == RPC_E_WRONG_THREAD && !f.writers && !f.sinks && !fs::exists(f.emm));
    require(f.native.state.native_owner_thread() == GetCurrentThreadId());
    require(f.Run() == S_OK && f.writers == 1 && f.sinks == 1 && f.output == f.raw);
    f.Unchanged();
  }
  {
    CaptureFixture f;
    if (!canonicalRoot.empty()) {
      path::Paths scope;
      for (unsigned slot : {0u, 2u}) {
        const auto filename = slot ? L"capture-accessory.x" : L"capture-model.pmx";
        f.native.paths[slot] = (canonicalRoot / filename).native();
        auto& record = f.records.at(slot ? f.native.accessory_ids[0] : f.native.model_ids[0]);
        record.source_path = f.native.paths[slot];
        const auto projected = (projectedRoot / filename).native();
        require(mikumikustudio::legacy_path_encoding::Encode(projected.c_str(), 256, record.filename));
        path::Add(scope, projected, record.source_path);
      }
      f.raw = "[Object]\nPmd1=" + path::Encode((projectedRoot / L"capture-model.pmx").native(), false, false) +
          "\nAcs1=" + path::Encode((projectedRoot / L"capture-accessory.x").native(), false, false) +
          "\n[Effect]\nPmd1=" + path::Encode((projectedRoot / L"effects" / L"pass.fx").native(), false, false) + "\n";
      const auto expected = path::Rewrite(f.raw, scope);
      require(expected != f.raw && f.Run() == S_OK && f.writers == 1 && f.sinks == 1 && f.output == expected);
      require(Read(f.emm) == f.raw); f.Unchanged();
      return;
    }
    require(f.Run() == S_OK && f.writers == 1 && f.sinks == 1 && f.output == f.raw && Read(f.emm) == f.raw);
    f.Unchanged();
  }
  for (int encoding = 0; encoding != 4; ++encoding) {
    CaptureFixture f;
    f.native.paths[0] = L"C:\\canonical\\native-\u65e5\U0001f642.pmx";
    auto& record = f.records.at(f.native.model_ids[0]); record.source_path = f.native.paths[0];
    require(mikumikustudio::legacy_path_encoding::Encode(record.source_path.c_str(), 256, record.filename));
    const auto wide = L"\ufeff[Object]\nPmd1=" + f.native.paths[0] + L"\nAcs1=" + f.native.paths[2] + L"\n";
    if (encoding < 2) f.raw = std::string(encoding ? "\xef\xbb\xbf" : "") + "[Object]\nPmd1=" +
        path::Encode(f.native.paths[0], encoding != 0, false) + "\nAcs1=" +
        path::Encode(f.native.paths[2], encoding != 0, false) + "\n";
    else f.raw = WideBytes(wide, encoding == 2);
    require(f.Run() == S_OK && f.output == f.raw && f.sinks == 1 && Read(f.emm) == f.raw); f.Unchanged();
  }
  for (CaptureAction action : {CaptureAction::Missing, CaptureAction::Throw, CaptureAction::Allocation,
                              CaptureAction::Stale, CaptureAction::Directory}) {
    CaptureFixture f; f.action = action;
    const auto result = f.Run();
    require(FAILED(result) && f.writers == 1 && !f.sinks && f.output == "previous complete capture");
    if (action == CaptureAction::Allocation) require(result == E_OUTOFMEMORY);
    if (action == CaptureAction::Stale) require(result == E_PENDING && Read(f.emm) == f.raw);
    if (action == CaptureAction::Directory) require(RemoveDirectoryW(f.emm.c_str()) != FALSE);
    f.Unchanged();
  }
  for (CaptureAction action : {CaptureAction::Reenter, CaptureAction::SinkReenter}) {
    CaptureFixture f; f.action = action;
    require(f.Run() == S_OK && f.nestedResult == E_PENDING && f.writers == 1 && f.sinks == 1); f.Unchanged();
  }
  {
    CaptureFixture f; f.writerResult = E_ACCESSDENIED;
    require(f.Run() == E_ACCESSDENIED && f.writers == 1 && !f.sinks && !fs::exists(f.emm)); f.Unchanged();
  }
  {
    CaptureFixture f; f.writerResult = S_FALSE;
    require(f.Run() == S_FALSE && f.writers == 1 && !f.sinks && !fs::exists(f.emm)); f.Unchanged();
  }
  {
    CaptureFixture f; f.sinkResult = E_ABORT;
    require(f.Run() == E_ABORT && f.writers == 1 && f.sinks == 1 &&
        f.output == "previous complete capture" && Read(f.emm) == f.raw); f.Unchanged();
  }
  {
    CaptureFixture f; f.action = CaptureAction::SinkThrow;
    require(f.Run() == E_FAIL && f.sinks == 1 && f.output == "previous complete capture" && Read(f.emm) == f.raw);
    f.Unchanged();
  }
  {
    CaptureFixture f; Write(f.emm, "owned prior file"); const auto before = path::Stamp(f.emm);
    require(f.Run() == HRESULT_FROM_WIN32(ERROR_FILE_EXISTS) && !f.writers && !f.sinks &&
        Read(f.emm) == "owned prior file" && path::Same(before, path::Stamp(f.emm))); f.Unchanged();
  }
  for (const auto& invalid : {std::string{}, std::string("["), std::string("[Object]\nPmd1=C:\\unknown\\model.pmx\n"),
                             std::string(path::MaxBytes + 1, 'x')}) {
    CaptureFixture f; f.raw = invalid;
    require(FAILED(f.Run()) && f.writers == 1 && !f.sinks && Read(f.emm) == f.raw); f.Unchanged();
  }
  {
    CaptureFixture f; f.action = CaptureAction::Future;
    f.raw = "[Object]\nPmd1=C:\\future\\native-model-0.pmx\n";
    require(f.Run() == E_INVALIDARG && f.writers == 1 && !f.sinks && Read(f.emm) == f.raw);
    require(can_capture_assignments(f.native.host, f.native.state)); f.Unchanged();
  }
  {
    CaptureFixture f; f.native.state.assignments_ready = false;
    require(f.Run() == E_PENDING && !f.writers && !f.sinks); f.Unchanged();
    f.native.state.assignments_ready = true; f.native.host.native_scene_host = false;
    require(f.Run() == E_NOINTERFACE && !f.writers && !f.sinks); f.Unchanged();
  }
  {
    CaptureFixture f; f.native.path_result = MMS_E_MEMORY;
    require(f.Run() == E_OUTOFMEMORY && !f.writers && !f.sinks); f.Unchanged();
    require(!can_capture_assignments(f.native.host, f.native.state));
  }
  {
    CaptureFixture f;
    for (const auto* invalid : {L"relative.pmm", L"C:\\temporary.emm", L"C:\\temporary.pmm11"})
      require(capture_assignments(f.native.host, f.native.state, invalid, CaptureFixture::Writer, &f,
          CaptureFixture::Sink, &f) == E_INVALIDARG && !f.writers && !f.sinks);
    require(capture_assignments(f.native.host, f.native.state, nullptr, CaptureFixture::Writer, &f,
        CaptureFixture::Sink, &f) == E_INVALIDARG);
    require(capture_assignments(f.native.host, f.native.state, f.pmm.c_str(), nullptr, &f,
        CaptureFixture::Sink, &f) == E_INVALIDARG); f.Unchanged();
  }
  {
    CaptureFixture f; bool success = false; unsigned failures = 0;
    f.output.reserve(f.raw.size());
    for (int after = 0; after < 256; ++after) {
      DeleteFileW(f.emm.c_str()); f.writers = f.sinks = 0;
      allocation_failure_after = after; const auto result = f.Run(); allocation_failure_after = -1;
      if (result == S_OK) { success = true; require(f.sinks == 1 && f.output == f.raw); break; }
      require(result == E_OUTOFMEMORY && !f.sinks && f.output == "previous complete capture");
      if (fs::exists(f.emm)) require(Read(f.emm) == f.raw);
      ++failures; f.Unchanged();
    }
    require(success && failures > 4); f.Unchanged();
  }
}
}

void SavedPathProjectionChecks() {
  using namespace saved_path_checks;
  CaptureChecks();
  const auto paths = TextPaths();
  const auto object = path::Encode(paths.objects[0].canonical, false, false);
  const auto fx = path::Encode(paths.parents[0].canonical + L"\\effects\\pass.fx", false, false);
  const std::string original = "[Object]\r\nPmd1 = \"C:\\SHORT~1\\model.pmx\"\r\n"
      "Pmd2=C:\\SHORT~1\\model.pmx\r\nAcs3=C:\\same\\neighbor.x\r\n"
      "; independent comment\r\n[Effect]\r\nPmd1=C:\\SHORT~1\\effects\\pass.fx\r\n"
      "Pmd1.show=false\r\nDefault=hide\r\nOwner=Pmd1\r\n"
      "[Effect@Reflection]\r\nPmd2[0]=C:\\SHORT~1\\effects\\pass.fx\r\nPmd2[0].show=false\r\n"
      "Pmd2[1]=none\r\nPmd2[2]=C:\\SHORT~10\\unrelated.fx\r\n"
      "[Unknown]\r\nPmd1=C:\\SHORT~1\\metadata.fx";
  const std::string expected = "[Object]\r\nPmd1 = \"" + object + "\"\r\nPmd2=" + object +
      "\r\nAcs3=C:\\same\\neighbor.x\r\n; independent comment\r\n[Effect]\r\nPmd1=" + fx +
      "\r\nPmd1.show=false\r\nDefault=hide\r\nOwner=Pmd1\r\n[Effect@Reflection]\r\nPmd2[0]=" + fx +
      "\r\nPmd2[0].show=false\r\nPmd2[1]=none\r\nPmd2[2]=C:\\SHORT~10\\unrelated.fx\r\n"
      "[Unknown]\r\nPmd1=C:\\SHORT~1\\metadata.fx";
  require(path::Rewrite(original, paths) == expected && path::Rewrite(expected, paths) == expected);
  const std::string tagged = "[Object]\nPmd1=\xef\xbb\xbf" "C:\\SHORT~1\\model.pmx\n[Effect]\nPmd1=none";
  require(path::Rewrite(tagged, paths) == "[Object]\nPmd1=" + path::Encode(paths.objects[0].canonical, true, true) +
      "\n[Effect]\nPmd1=none");
  const std::string outerUtf8 = "\xef\xbb\xbf[Object]\nPmd1=C:\\SHORT~1\\model.pmx\n";
  require(path::Rewrite(outerUtf8, paths) == "\xef\xbb\xbf[Object]\nPmd1=" +
      path::Encode(paths.objects[0].canonical, true, false) + "\n");
  const std::wstring wide = L"\ufeff[Object]\nPmd1=C:\\SHORT~1\\model.pmx\n[Effect]\n"
      L"Pmd1=C:\\SHORT~1\\\u6750\u8cea.fx\nPmd1.show=false";
  const std::wstring wideExpected = L"\ufeff[Object]\nPmd1=" + paths.objects[0].canonical +
      L"\n[Effect]\nPmd1=" + paths.parents[0].canonical + L"\\\u6750\u8cea.fx\nPmd1.show=false";
  for (bool little : {false, true}) require(path::Rewrite(WideBytes(wide, little), paths) == WideBytes(wideExpected, little));
  const auto reject = [&](const std::string& input, const path::Paths& scope) {
    std::string published = "previous complete text";
    bool rejected = false;
    try { published = path::Rewrite(input, scope); } catch (const path::Error&) { rejected = true; }
    require(rejected && published == "previous complete text");
  };
  reject(original + "\n[Object]\nPmd1=C:\\SHORT~1\\model.pmx\n", paths);
  reject(original + "\n[Effect]\nPmd1=none\n", paths);
  reject("[Object]\nPmd1=C:\\SHORT~1\\model.pmx\nPmd1=C:\\SHORT~1\\model.pmx\n", paths);
  reject("[Object]\nPmd1=model.pmx\n", paths);
  reject("[Object]\nPmd1=C:\\other\\model.pmx\n", paths);
  reject("[Object]\nPmd1=\xef\xbb\xbf\xff\xfe\n", paths);
  reject(original + "\n[Unknown] ; ambiguous\nPmd1=metadata\n", paths);
  auto ambiguous = paths;
  ambiguous.objects.push_back({paths.objects[0].projected, L"C:\\another\\model.pmx"});
  reject(original, ambiguous);
  ambiguous = paths;
  ambiguous.parents.push_back({L"C:\\SHORT~1\\effects", L"C:\\different"});
  reject(original, ambiguous);
  auto brokenWide = wide; brokenWide.push_back(wchar_t(0xd800));
  reject(WideBytes(brokenWide, true), paths);

  Folder folder;
  const auto emm = folder.File(L"atomic.emm");
  path::ConsumedSave consumed{emm, paths, {}};
  require(path::Complete(consumed) == S_FALSE && !fs::exists(emm));
  Write(emm, original);
  require(path::Complete(consumed) == S_OK && Read(emm) == expected);
  consumed.before = path::Stamp(emm);
  require(path::Complete(consumed) == S_FALSE && Read(emm) == expected);
  const auto invalid = "[Object]\nPmd1=C:\\unknown\\model.pmx\n";
  Write(emm, invalid);
  bool denied = false;
  try { path::Complete(consumed); } catch (const path::Error&) { denied = true; }
  require(denied && Read(emm) == invalid);
  bool reachedSuccess = false;
  unsigned failedAllocations = 0;
  for (int after = 0; after < 128; ++after) {
    Write(emm, original);
    consumed.before = {};
    bool oom = false;
    allocation_failure_after = after;
    try { reachedSuccess = path::Complete(consumed) == S_OK; }
    catch (const std::bad_alloc&) { oom = true; }
    catch (...) { allocation_failure_after = -1; throw; }
    allocation_failure_after = -1;
    if (reachedSuccess) { require(Read(emm) == expected); break; }
    require(oom && Read(emm) == original); ++failedAllocations;
  }
  require(reachedSuccess && failedAllocations > 4);
  unsigned undoBackups = 0;
  for (const auto& entry : fs::directory_iterator(folder.root)) {
    if (entry.path().filename().native().rfind(L".mms-path-", 0) != 0) continue;
    require(entry.path().extension() == L".bak" && Read(entry.path()) == original);
    ++undoBackups;
  }
  require(undoBackups >= 2);
  const auto failure = [&](DWORD error, FailureNames names, bool copyFailure = false, bool partialCopy = false) {
    Write(emm, original); consumed.before = {};
    auto& fault = Fault();
    fault.error = error; fault.names = names; fault.failCopy = copyFailure; fault.partialCopy = partialCopy;
    fault.sawBackup = fault.copyExclusive = false; fault.copies = 0;
    fault.target[0] = fault.temporary[0] = fault.backup[0] = fault.held[0] = L'\0';
    fault.original = path::Stamp(emm); fault.originalBytes = &original;
    HRESULT failed = S_OK;
    try { path::Complete(consumed, {FailedReplace, FailedCopy}); }
    catch (const path::Error& result) { failed = result.result; }
    require(failed == HRESULT_FROM_WIN32(error) && fault.sawBackup);
    // These are actual file-naming transitions, rather than a FALSE-only
    // mock: every failure retains the new canonical candidate and backup.
    require(fs::exists(fault.temporary) && fs::exists(fault.backup) && Read(fault.temporary) == expected);
    if (names == FailureNames::Unchanged) {
      require(fault.copies == 0 && path::Same(path::Stamp(emm), fault.original) &&
          Read(emm) == original && Read(fault.backup).empty());
    } else if (names == FailureNames::WrongBackupIdentity) {
      const auto wrong = path::Stamp(fault.backup);
      require(fault.copies == 0 && !fs::exists(emm) && Read(fault.held) == original && Read(fault.backup) == original &&
          !path::Same(wrong, fault.original) && wrong.info.nFileSizeLow == fault.original.info.nFileSizeLow &&
          wrong.info.ftLastWriteTime.dwLowDateTime == fault.original.info.ftLastWriteTime.dwLowDateTime &&
          wrong.info.ftLastWriteTime.dwHighDateTime == fault.original.info.ftLastWriteTime.dwHighDateTime);
    } else {
      require(path::Same(path::Stamp(fault.backup), fault.original) && Read(fault.backup) == original);
      if (names == FailureNames::UnexpectedTarget) {
        require(fault.copies == 0 && Read(emm) == "unexpected target");
      } else {
        require(fault.copies == 1 && fault.copyExclusive);
        if (partialCopy) require(Read(emm) == "partial recovery");
        else if (copyFailure) require(!fs::exists(emm));
        else require(Read(emm) == original);
      }
    }
  };
  failure(ERROR_UNABLE_TO_REMOVE_REPLACED, FailureNames::Unchanged);
  failure(ERROR_UNABLE_TO_MOVE_REPLACEMENT, FailureNames::Unchanged);
  failure(ERROR_UNABLE_TO_MOVE_REPLACEMENT_2, FailureNames::OriginalAtBackup);
  failure(ERROR_UNABLE_TO_MOVE_REPLACEMENT_2, FailureNames::OriginalAtBackup, true);
  failure(ERROR_UNABLE_TO_MOVE_REPLACEMENT_2, FailureNames::OriginalAtBackup, true, true);
  failure(ERROR_UNABLE_TO_MOVE_REPLACEMENT_2, FailureNames::WrongBackupIdentity);
  failure(ERROR_UNABLE_TO_MOVE_REPLACEMENT_2, FailureNames::UnexpectedTarget);
  failure(ERROR_ACCESS_DENIED, FailureNames::Unchanged);
  std::cout << "Saved path recovery fixtures retained: " << folder.root.u8string() << '\n';

  State ordinary;
  ordinary.set_native_host(true);
  ModelMap canonicalModels;
  ModelRecord canonical; canonical.source_path = L"C:\\same\\model.pmx"; canonical.filename = "C:\\same\\model.pmx";
  canonicalModels.emplace(1, canonical); ordinary.active_models = &canonicalModels;
  ordinary.assignments_ready = true;
  ordinary.pending_saved_pmms.push_back({(folder.root / L"plain.pmm").native()});
  allocation_failure_after = 0;
  const auto* ordinaryResult = ordinary.take_saved_pmm();
  allocation_failure_after = -1;
  require(ordinaryResult && ordinary.complete_saved_pmms() == S_OK && ordinary.assignments_ready);
  require(!fs::exists(folder.root / L"plain.emm"));
  ordinary.pending_saved_pmms.push_back({(folder.root / L"stale.pmm").native(), RejectNotification, 1, 2});
  require(!ordinary.take_saved_pmm() && ordinary.complete_saved_pmms() == S_OK);

  std::vector<wchar_t> shortened(32768);
  const auto count = GetShortPathNameW(folder.root.c_str(), shortened.data(), DWORD(shortened.size()));
  if (!count || count >= shortened.size() || path::Equal(folder.root.native(), {shortened.data(), count})) {
    std::cout << "Saved path projection: pure encoding/atomic/OOM, synchronous capture and ordinary no-op checks passed; "
        "OS 8.3 capture/notification lifecycle unavailable on this temporary volume\n";
    return;
  }
  const auto actual = folder.File(L"source.pmx"), target = folder.File(L"notification.emm11");
  Write(actual, "owned source identity");
  const auto projected = fs::path(std::wstring(shortened.data(), count)) / actual.filename();
  CaptureChecks(folder.root, fs::path(std::wstring(shortened.data(), count)));
  ModelMap models;
  ModelRecord model; model.source_path = actual.native();
  require(mikumikustudio::legacy_path_encoding::Encode(projected.c_str(), 256, model.filename));
  models.emplace(1, model); models.emplace(2, model);
  State state; state.set_native_host(true); state.active_models = &models; state.assignments_ready = true;
  const auto notification = (folder.root / L"~mms-save.pmm").native();
  const auto queue = [&] { state.pending_saved_pmms.push_back({notification, nullptr, 0, 0, target.native()}); };
  const auto emmValue = path::Encode(projected.native(), false, false);
  const auto input = "[Object]\nPmd1=" + emmValue + "\nPmd2=" + emmValue + "\n[Effect]\nPmd1.show=false\n";
  const auto output = "[Object]\nPmd1=" + path::Encode(actual.native(), false, false) +
      "\nPmd2=" + path::Encode(actual.native(), false, false) + "\n[Effect]\nPmd1.show=false\n";
  queue(); require(state.take_saved_pmm());
  models.clear(); // The consumed request must own the complete before mapping.
  Write(target, input);
  require(state.complete_saved_pmms() == S_OK && Read(target) == output);
  models.emplace(1, model); models.emplace(2, model);
  queue(); require(state.take_saved_pmm());
  require(state.complete_saved_pmms() == S_OK && Read(target) == output);
  queue(); require(state.take_saved_pmm()); Write(target, invalid);
  require(FAILED(state.complete_saved_pmms()) && !state.assignments_ready && Read(target) == invalid);
  const auto sticky = state.saved_pmm_result();
  require(state.complete_saved_pmms() == sticky);
  queue(); require(state.take_saved_pmm());
  require(state.complete_saved_pmms() == sticky && Read(target) == invalid);
  queue(); require(state.take_saved_pmm()); Write(target, input);
  require(state.complete_saved_pmms() == S_OK && Read(target) == output);
  queue(); require(state.take_saved_pmm()); state.cancel_saved_pmms(); Write(target, input);
  require(FAILED(state.complete_saved_pmms()) && Read(target) == input);
  state.cancel_saved_pmms(S_OK); require(state.complete_saved_pmms() == S_OK);
  queue(); allocation_failure_after = 0;
  const auto* result = state.take_saved_pmm(); allocation_failure_after = -1;
  require(!result && state.saved_pmm_result() == E_OUTOFMEMORY && !state.assignments_ready);
  state.cancel_saved_pmms(S_OK);
  state.pending_saved_pmms.push_back({notification});
  require(!state.take_saved_pmm() && FAILED(state.saved_pmm_result()));
  state.cancel_saved_pmms(S_OK);
  std::cout << "Saved path projection: immutable notifications, actual sidecar targets, sticky failures and OS 8.3 lifecycle passed\n";
}
