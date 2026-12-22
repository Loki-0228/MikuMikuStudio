namespace error_message_translation {
struct ButtonText {
    int id;
    const wchar_t* text[3];
};
constexpr ButtonText buttons[] = {
    {IDOK, {L"OK", L"OK", L"确定"}},
    {IDCANCEL, {L"キャンセル", L"Cancel", L"取消"}},
    {IDYES, {L"はい(&Y)", L"Yes", L"是(&Y)"}},
    {IDNO, {L"いいえ(&N)", L"No", L"否(&N)"}},
    {IDABORT, {L"中止(&A)", L"Abort", L"中止(&A)"}},
    {IDRETRY, {L"再試行(&R)", L"Retry", L"重试(&R)"}},
    {IDIGNORE, {L"無視(&I)", L"Ignore", L"忽略(&I)"}},
    {IDTRYAGAIN, {L"再実行(&T)", L"Try Again", L"重试(&T)"}},
    {IDCONTINUE, {L"続行(&C)", L"Continue", L"继续(&C)"}},
};

struct Observation {
    HWND owner;
    unsigned char language;
    const wchar_t* body;
    const wchar_t* title;
    std::vector<int> buttonIds;
    int response;
    bool native = false;
    bool seen = false;
    ULONGLONG started = GetTickCount64();
    std::vector<std::wstring> nativeButtons;
};
thread_local Observation* pending = nullptr;
thread_local unsigned sequence = 0;

HWND RequestedButton(HWND dialog, const Observation& state, int id) {
    if (const HWND button = GetDlgItem(dialog, id)) return button;
    // A single MB_OK button can internally use IDCANCEL to support Escape.
    // Keep every other requested button set and the public IDOK result strict.
    if (id == IDOK && state.buttonIds.size() == 1 && state.buttonIds.front() == IDOK)
        return GetDlgItem(dialog, IDCANCEL);
    return nullptr;
}

void DumpWindows(const Observation& state) {
    std::fprintf(stderr,
        "error-dialog timeout case=%u language=%u native=%d response=%d owner=%p root=%p thread=%lu seen=%d\nexpected title=%s\nexpected body=%s\n",
        sequence, unsigned(state.language), int(state.native), state.response,
        static_cast<void*>(state.owner), static_cast<void*>(GetAncestor(state.owner, GA_ROOT)),
        GetCurrentThreadId(), int(state.seen), DiagnosticUtf8(state.title).c_str(),
        DiagnosticUtf8(state.body).c_str());
    EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()), [](HWND window, LPARAM) -> BOOL {
        DWORD process = 0;
        const DWORD thread = GetWindowThreadProcessId(window, &process);
        if (process != GetCurrentProcessId()) return TRUE;
        wchar_t name[64]{};
        GetClassNameW(window, name, _countof(name));
        std::fprintf(stderr,
            "window=%p owner=%p thread=%lu class=%s title=%s visible=%d enabled=%d\n",
            static_cast<void*>(window), static_cast<void*>(GetWindow(window, GW_OWNER)), thread,
            DiagnosticUtf8(name).c_str(), DiagnosticUtf8(Text(window)).c_str(),
            int(IsWindowVisible(window)), int(IsWindowEnabled(window)));
        EnumChildWindows(window, [](HWND child, LPARAM) -> BOOL {
            wchar_t type[64]{};
            GetClassNameW(child, type, _countof(type));
            std::fprintf(stderr, "  control=%p id=%d class=%s text=%s\n",
                static_cast<void*>(child), GetDlgCtrlID(child), DiagnosticUtf8(type).c_str(),
                DiagnosticUtf8(Text(child)).c_str());
            return TRUE;
        }, 0);
        return TRUE;
    }, 0);
}

void CALLBACK Observe(HWND, UINT, UINT_PTR, DWORD) {
    auto& state = *pending;
    if (GetTickCount64() - state.started >= 5000) DumpWindows(state);
    Check(GetTickCount64() - state.started < 5000,
          "error dialog appears and closes within five seconds");
    if (state.seen) return;
    HWND dialog = nullptr;
    // Inactive desktops need not activate dialogs. Inspect initialized controls
    // from the actual modal loop, without synthesizing an activation event.
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM result) -> BOOL {
        wchar_t name[32]{};
        GetClassNameW(window, name, _countof(name));
        if (std::wstring(name) == L"#32770" &&
            GetWindow(window, GW_OWNER) == GetAncestor(pending->owner, GA_ROOT) &&
            RequestedButton(window, *pending, pending->response)) {
            *reinterpret_cast<HWND*>(result) = window;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&dialog));
    if (!dialog) return;
    const auto title = Text(dialog);
    const auto body = Text(GetDlgItem(dialog, 0xffff));
    if (title != state.title || body != state.body) {
        std::fprintf(stderr, "error dialog language=%u title=%s body=%s\n",
            unsigned(state.language), DiagnosticUtf8(title).c_str(), DiagnosticUtf8(body).c_str());
    }
    Check(title == state.title && body == state.body,
          "error title and body follow live language and preserve unknown Unicode text");
    for (int id : state.buttonIds) {
        const HWND button = RequestedButton(dialog, state, id);
        Check(button != nullptr, "error dialog preserves the requested button set");
        const auto text = Text(button);
        if (state.native) {
            state.nativeButtons.push_back(text);
            continue;
        }
        const wchar_t* expected = nullptr;
        for (const auto& item : buttons)
            if (item.id == id) expected = item.text[state.language];
        if (!expected || text != expected)
            std::fprintf(stderr, "error button language=%u id=%d actual=%s\n",
                unsigned(state.language), id, DiagnosticUtf8(text).c_str());
        Check(expected && text == expected, "standard error button follows app language");
    }
    state.seen = true;
    const HWND responseButton = RequestedButton(dialog, state, state.response);
    Check(PostMessageW(dialog, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(responseButton), BN_CLICKED),
        reinterpret_cast<LPARAM>(responseButton)) != FALSE,
        "close only the private test dialog using its requested response");
}

template<class Show>
void InspectDialog(Observation& state, Show show) {
    Check(!pending, "error dialog checks do not nest");
    ++sequence;
    std::printf("error-dialog case=%u language=%u native=%d response=%d owner=%p title=%s\n",
        sequence, unsigned(state.language), int(state.native), state.response,
        static_cast<void*>(state.owner), DiagnosticUtf8(state.title).c_str());
    pending = &state;
    const UINT_PTR timer = SetTimer(nullptr, 0, 10, Observe);
    Check(timer != 0, "install private modal observer");
    bool responseMatches = true;
    if constexpr (std::is_void_v<std::invoke_result_t<Show>>)
        show();
    else
        responseMatches = show() == state.response;
    KillTimer(nullptr, timer);
    pending = nullptr;
    Check(state.seen && responseMatches,
          "localized message preserves native response values");
}

void CheckModelLoadErrors(HWND owner, unsigned char language) {
    static constexpr const wchar_t* titles[] = {L"ファイル読込", L"open file", L"打开文件"};
    static constexpr const wchar_t* messages[][3] = {
        {L"このファイルは有効な PMD または PMX モデルではありません。",
         L"This file is not for Ploygon Movie Maker !!", L"此文件不是有效的 PMD 或 PMX 模型。"},
#if MMD_ORIGINAL_PROFILE
        {L"PMX 2.0 のファイルのみ読み込めます。", L"PMX files version is different from 2.0.", L"仅支持 PMX 2.0 格式。"},
        {L"UTF-16 でエンコードされた PMX のみ読み込めます。", L"Only UTF-16 encoded PMX files are supported.",
         L"仅支持 UTF-16 编码的 PMX 文件。"},
#else
        {L"対応する PMX バージョンは 2.0 と 2.1 です。", L"Supported PMX versions: 2.0 and 2.1.",
         L"支持的 PMX 版本为 2.0 和 2.1。"},
        {L"PMX の文字コードが無効です。UTF-16 または UTF-8 が必要です。",
         L"Invalid PMX text encoding. Expected UTF-16 or UTF-8.", L"PMX 文本编码无效。请使用 UTF-16 或 UTF-8。"},
#endif
    };
    wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{}, previous[32768]{};
    const auto cwdLength = GetCurrentDirectoryW(_countof(previous), previous);
    const auto tempLength = GetTempPathW(_countof(directory), directory);
    Check(cwdLength && cwdLength < _countof(previous) && tempLength && tempLength < _countof(directory) &&
          GetTempFileNameW(directory, L"mms", 0, path) != 0, "own a temporary model header");
    auto renderer = std::make_unique<D3DRenderer>();
    for (unsigned issue = 0; issue < _countof(messages); ++issue) {
        unsigned char header[] = {'P', 'M', 'X', ' ', 0, 0, 0, 0x40, 8, 0, 0, 1, 1, 1, 1, 1, 1};
        if (issue == 0) header[0] = '?';       // neither PMD nor PMX
        if (issue == 1) header[6] = 0x40;      // PMX 3.0
        if (issue == 2) header[9] = 0xff;      // unknown text encoding
        HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD written = 0;
        Check(file != INVALID_HANDLE_VALUE && WriteFile(file, header, sizeof(header), &written, nullptr) &&
              written == sizeof(header) && CloseHandle(file), "write a rejected model header");
        auto model = std::make_unique<mdl::ModelRecord>();
        auto* raw = reinterpret_cast<unsigned char*>(model.get());
        ModelInitDefaults(raw);
        PathResolutionWorkspace paths{};
        Observation state{owner, language, messages[issue][language], titles[language], {IDOK}, IDOK};
        InspectDialog(state, [&] {
            Check(!ModelLoadPMD(raw, owner, path, renderer.get(), 1, 0, language, nullptr, paths),
                  "malformed model still fails after its localized error");
        });
        ModelDispose(raw);
        Check(SetCurrentDirectoryW(previous) != FALSE, "restore test directory after model loading");
    }
    Check(DeleteFileW(path) != FALSE, "release temporary rejected model");
}

DWORD WINAPI Worker(void* parameter) {
    Check(SetThreadDesktop(static_cast<HDESK>(parameter)) != FALSE,
          "use inactive error translation desktop");
    BOOL input = TRUE;
    Check(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_IO,
              &input, sizeof(input), nullptr) && !input,
          "error translation cannot use the user's input desktop");
    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    const HWND owner = CreateWindowExW(0, L"STATIC", L"private error translation owner",
        WS_OVERLAPPED, 0, 0, 100, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(owner != nullptr, "create inactive error owner");
    const HWND child = CreateWindowExW(0, L"BUTTON", L"child owner", WS_CHILD,
        0, 0, 30, 20, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(child != nullptr, "create child control error owner");
    app->state.hwnd = owner;
    auto* previousApp = g_Block;
    g_Block = app.get();

    Observation before{owner, 0, L"Native diagnostic", L"Native dialog",
        {IDABORT, IDRETRY, IDIGNORE}, IDIGNORE, true};
    InspectDialog(before, [&] {
        return MessageBoxW(owner, before.body, before.title, MB_ABORTRETRYIGNORE);
    });

    const wchar_t* titles[] = {L"DirectShow 初期化", L"DirectShowInit", L"DirectShow 初始化"};
    const wchar_t* bodies[] = {L"COM（DirectShow）の初期化に失敗しました。",
        L"Failed CoInitialize!", L"COM（DirectShow）初始化失败。"};
    struct Case { UINT flags; std::vector<int> ids; };
    const Case cases[] = {
        {MB_OK, {IDOK}},
        {MB_OKCANCEL, {IDOK, IDCANCEL}},
        {MB_YESNO, {IDYES, IDNO}},
        {MB_ABORTRETRYIGNORE, {IDABORT, IDRETRY, IDIGNORE}},
        {MB_CANCELTRYCONTINUE, {IDCANCEL, IDTRYAGAIN, IDCONTINUE}},
    };
    for (unsigned char language : {2, 1, 0, 2}) {
        app->EnglishUI() = language;
        CheckModelLoadErrors(owner, language);
        for (const auto& test : cases) {
            for (int response : test.ids) {
                // Alternate root and child owners, including a child-owned OK
                // error, so normalization is not hidden by one button family.
                const HWND selectedOwner = response % 2 ? child : owner;
                Observation state{selectedOwner, language, bodies[language], titles[language],
                    test.ids, response};
                InspectDialog(state, [&] {
                    return LegacyUiMessageBoxA(selectedOwner, "Failed CoInitialize!",
                        "DirectShowInit", test.flags | MB_ICONERROR);
                });
            }
        }
        struct Unknown { unsigned codePage; const wchar_t* body; const wchar_t* title; };
        const Unknown unknown[] = {
            {CP_UTF8, L"Unknown diagnostic: error / 中文😀 / モデル.pmx", L"文件😀・診断"},
            {932, L"未翻訳のモデル名：初音ミク.pmx", L"独自の診断"},
            {CP_UTF8, L"Custom diagnostic with error and OK inside", L"Unknown error title"},
        };
        for (const auto& test : unknown) {
            std::string body, title;
            Check(text_encoding::EncodeExact(test.body, test.codePage, body) &&
                  text_encoding::EncodeExact(test.title, test.codePage, title),
                  "encode exact legacy diagnostic fixtures");
            Observation state{child, language, test.body, test.title, {IDOK}, IDOK};
            InspectDialog(state, [&] {
                return LegacyUiMessageBoxA(child, body.c_str(), title.c_str(), MB_OK);
            });
        }
        const wchar_t* win32Titles[] = {L"エラー", L"Error", L"错误"};
        const wchar_t* win32Bodies[] = {
            L"测试😀: システムエラー 4294967295\nエラーの詳細を取得できません。",
            L"测试😀: System error 4294967295\nError details are unavailable.",
            L"测试😀: 系统错误 4294967295\n无法获取错误详情。",
        };
        std::string context;
        Check(text_encoding::EncodeExact(L"测试😀", CP_UTF8, context),
              "encode Unicode Win32 diagnostic context");
        Observation win32{owner, language, win32Bodies[language], win32Titles[language],
            {IDOK}, IDOK};
        InspectDialog(win32, [&] {
            ShowWin32ErrorMessage(app.get(), context.c_str(), 0xffffffffu);
        });
    }

    Observation after{owner, 2, before.body, before.title,
        before.buttonIds, IDIGNORE, true};
    InspectDialog(after, [&] {
        return MessageBoxW(owner, after.body, after.title, MB_ABORTRETRYIGNORE);
    });
    Check(before.nativeButtons == after.nativeButtons,
          "direct native message boxes remain outside application translation scope");
    g_Block = previousApp;
    DestroyWindow(owner);
    std::puts("PASS error translation: live JP/EN/Chinese, all standard buttons, child owners, Unicode and native isolation");
    return 0;
}

int Run() {
    wchar_t name[96]{};
    swprintf_s(name, L"MMS-error-translation-%lu-%llu", GetCurrentProcessId(), GetTickCount64());
    const HDESK desktop = CreateDesktopW(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    Check(desktop != nullptr, "create inactive error translation desktop");
    const HANDLE thread = CreateThread(nullptr, 0, Worker, desktop, 0, nullptr);
    Check(thread && WaitForSingleObject(thread, 30000) == WAIT_OBJECT_0,
          "error translation regression finishes within thirty seconds");
    DWORD result = 1;
    Check(GetExitCodeThread(thread, &result) && result == 0,
          "private error translation thread succeeds");
    CloseHandle(thread);
    Check(CloseDesktop(desktop) != FALSE || GetLastError() == ERROR_BUSY,
          "release inactive error translation desktop");
    return 0;
}
}
