#pragma once

#include "common.hpp"
#include "mikumikustudio/ui_language.hpp"

namespace mikumikustudio::plugins {
// Translate only host diagnostics at the UI boundary. The loader, discovery
// cache and diagnostic logs retain their original, language-independent text.
inline std::wstring StartupDiagnosticText(unsigned char language, std::string_view reason) {
    const bool japanese = language == kUiJapanese;
    const bool chinese = language == kUiChinese;
    const auto literal = [](std::string_view text) {
        try { return Wide(text); }
        catch (const std::invalid_argument&) {
            // Third-party exception text is not guaranteed to be UTF-8.
            const int n = MultiByteToWideChar(CP_ACP, 0, text.data(), int(text.size()), nullptr, 0);
            std::wstring result(n, L'\0');
            if (n) MultiByteToWideChar(CP_ACP, 0, text.data(), int(text.size()), result.data(), n);
            return result;
        }
    };
    if (!japanese && !chinese) return literal(reason);

    std::wstring context;
    constexpr std::string_view inspection = "DLL inspection failed: ";
    if (reason.substr(0, inspection.size()) == inspection) {
        context = japanese ? L"DLL の検査に失敗しました：" : L"DLL 检查失败：";
        reason.remove_prefix(inspection.size());
    }
    struct Entry { std::string_view key; const wchar_t* ja; const wchar_t* zh; };
    static constexpr Entry messages[] = {
        {"duplicate plugin identity; select one installed copy", L"同じ ID のプラグインが複数あります。インストール先を 1 つだけ残してください。", L"检测到多个同 ID 的插件，请只保留一个安装副本。"},
        {"start callback failed", L"プラグインの開始処理に失敗しました。", L"插件启动回调失败。"},
        {"legacy plugin startup threw an unknown exception", L"旧プラグインの起動中に不明な例外が発生しました。", L"旧插件启动时发生未知异常。"},
        {"legacy MMDPlugin version does not match the selected profile factory and destroy exports", L"旧 MMDPlugin のバージョンと、選択した設定の生成・破棄関数が一致しません。", L"旧版 MMDPlugin 的版本与所选配置的创建和销毁函数不匹配。"},
        {"legacy MMDPlugin factory refused the host", L"旧 MMDPlugin がインスタンスの生成を拒否しました。", L"旧版 MMDPlugin 拒绝创建插件实例。"},
        {"unsupported legacy plugin version; expected ABI 1 through 4", L"未対応の旧プラグインです。ABI 1～4 に対応しています。", L"不支持此旧插件版本，需要 ABI 1 至 4。"},
        {"legacy MMDPlugin invalid object array", L"旧 MMDPlugin が無効なオブジェクト配列を返しました。", L"旧版 MMDPlugin 返回了无效的对象数组。"},
        {"legacy MMDPlugin DLL is already active in another package", L"この DLL は別のプラグインパッケージで既に使用されています。", L"另一个插件包已在使用这个 DLL。"},
        {"legacy scene unavailable during factory", L"プラグインの生成時にシーンを取得できません。", L"创建插件时无法访问场景。"},
        {"legacy factory scene writeback rejected", L"プラグイン生成時のシーン変更が拒否されました。", L"创建插件时，场景更改被拒绝。"},
        {"host closed during plugin load", L"プラグインの読み込み中にホストが終了しました。", L"加载插件时宿主已关闭。"},
        {"host closed during plugin creation", L"プラグインの生成中にホストが終了しました。", L"创建插件时宿主已关闭。"},
        {"cannot attach Facade native services", L"MMDFacade のネイティブサービスに接続できません。", L"无法连接 MMDFacade 原生服务。"},
        {"legacy MMDPlugin main-window observer failed", L"メインウィンドウの監視を開始できません。", L"无法开始监听主窗口。"},
        {"legacy MMDPlugin window observer hook failed", L"ウィンドウ監視フックを設定できません。", L"无法安装窗口监听钩子。"},
        {"legacy MMDPlugin message filter hook failed", L"メッセージフィルターフックを設定できません。", L"无法安装消息筛选钩子。"},
        {"legacy MMDPlugin message retrieval hook failed", L"メッセージ取得フックを設定できません。", L"无法安装消息获取钩子。"},
        {"legacy MMDPlugin mouse hook failed", L"マウスフックを設定できません。", L"无法安装鼠标钩子。"},
        {"legacy MMDPlugin keyboard hook failed", L"キーボードフックを設定できません。", L"无法安装键盘钩子。"},
        {"adapted legacy module source is ambiguous", L"旧モジュールの読み込み元を特定できません。", L"无法确定旧模块的来源。"},
        {"legacy module has multiple source paths", L"旧モジュールに複数の読み込み元があります。", L"旧模块存在多个来源路径。"},
        {"cannot bind legacy module lookup", L"旧モジュールの検索処理を設定できません。", L"无法绑定旧模块的查找函数。"},
        {"cannot register legacy Effect hook ownership", L"旧 Effect フックの所有者を登録できません。", L"无法登记旧版 Effect 钩子的所有者。"},
        {"cannot bind legacy Effect scene callback boundary", L"旧 Effect のシーンコールバックを設定できません。", L"无法绑定旧版 Effect 的场景回调。"},
        {"plugin root is a reparse point or unreadable", L"プラグインのルートフォルダーが再解析ポイントか、読み取れません。", L"插件根目录是重解析点或无法读取。"},
        {"discovery directory limit", L"検索対象のフォルダー数が上限を超えました。", L"扫描的插件目录数量已达上限。"},
        {"discovery DLL limit", L"検索対象の DLL 数が上限を超えました。", L"扫描的 DLL 数量已达上限。"},
        {"cannot inspect plugin file", L"プラグインファイルを検査できません。", L"无法检查插件文件。"},
        {"cannot identify ordinary plugin file", L"通常のプラグインファイルを確認できません。", L"无法确认插件是否为普通文件。"},
        {"unrecognized cached legacy profile", L"キャッシュの旧プラグイン設定を認識できません。", L"无法识别缓存中的旧插件配置。"},
        {"invalid package path", L"プラグインパッケージのパスが無効です。", L"插件包路径无效。"},
        {"absolute package path", L"パッケージ内のファイルには相対パスを指定してください。", L"插件包内的文件须使用相对路径。"},
        {"non-canonical package path", L"パッケージ内のパスが正規化されていません。", L"插件包内的路径不规范。"},
        {"entry is not a file", L"プラグインのエントリがファイルではありません。", L"插件入口路径没有指向文件。"},
        {"component installation path must be absolute", L"コンポーネントのインストール先には絶対パスを指定してください。", L"组件安装位置必须使用绝对路径。"},
        {"invalid component root", L"コンポーネントのルートフォルダーが無効です。", L"组件根目录无效。"},
        {"component discovery limit", L"コンポーネントの検索上限を超えました。", L"组件扫描超出限制。"},
        {"unsupported manifest schema", L"このプラグイン定義の形式には対応していません。", L"不支持此插件清单格式。"},
        {"empty name", L"プラグイン名が空です。", L"插件名称不能为空。"},
        {"startup requests require a native plugin", L"起動設定を指定できるのはネイティブプラグインだけです。", L"只有原生插件可以声明启动请求。"},
        {"expected x64", L"x64 版のプラグインが必要です。", L"需要 x64 版本的插件。"},
        {"expected restart reloadPolicy", L"reloadPolicy に restart を指定してください。", L"请将 reloadPolicy 设为 restart。"},
        {"legacy MME requires two distinct DLLs", L"旧 MME には異なる 2 つの DLL が必要です。", L"旧版 MME 需要两个不同的 DLL 文件。"},
        {"legacy MMDPlugin requires x64 and restart", L"旧 MMDPlugin では x64 と restart を指定してください。", L"旧版 MMDPlugin 需要 x64 架构，重载策略须为 restart。"},
        {"optIn must be a boolean", L"optIn には真偽値を指定してください。", L"optIn 必须为布尔值。"},
        {"unsupported legacy MMDPlugin profile", L"この旧 MMDPlugin 設定には対応していません。", L"不支持此旧版 MMDPlugin 配置。"},
        {"entry must be a DLL", L"エントリには DLL を指定してください。", L"插件入口必须为 DLL 文件。"},
        {"legacy MMDPlugin requires a lowercase SHA-256", L"旧 MMDPlugin の SHA-256 は小文字で指定してください。", L"旧版 MMDPlugin 的 SHA-256 校验值必须使用小写字母。"},
        {"unsupported plugin kind", L"未対応のプラグイン形式です。", L"不支持此插件类型。"},
        {"unsupported plugin ABI", L"このプラグインの ABI バージョンには対応していません。", L"不支持此插件的 ABI 版本。"},
        {"invalid capability", L"機能の識別子が無効です。", L"插件能力标识无效。"},
        {"empty capabilities", L"プラグインの機能が指定されていません。", L"插件能力列表不能为空。"},
        {"invalid/duplicate required service", L"必要なサービスの指定が無効か重複しています。", L"所需服务的声明无效或重复。"},
        {"invalid/duplicate dependency", L"依存プラグインの指定が無効か重複しています。", L"插件依赖声明无效或重复。"},
        {"invalid/duplicate native dependency", L"依存 DLL の指定が無効か重複しています。", L"原生 DLL 依赖声明无效或重复。"},
        {"cannot read embedded native metadata", L"埋め込みプラグイン情報を読み取れません。", L"无法读取内嵌的原生插件信息。"},
        {"cannot locate embedded native metadata", L"埋め込みプラグイン情報が見つかりません。", L"找不到内嵌的原生插件信息。"},
        {"invalid embedded native metadata size", L"埋め込みプラグイン情報のサイズが無効です。", L"内嵌的原生插件信息大小无效。"},
        {"embedded metadata requires native kind", L"埋め込み情報の kind には native を指定してください。", L"内嵌插件信息的 kind 必须为 native。"},
        {"automatic native dependency limit", L"自動検出した依存 DLL の数が上限を超えました。", L"自动发现的原生依赖数量超出限制。"},
        {"non-canonical native import name", L"インポートする DLL 名が不正です。", L"导入的 DLL 名称不规范。"},
        {"JSON exceeds size limit", L"JSON のサイズが上限を超えました。", L"JSON 大小超出限制。"},
        {"expected JSON object", L"JSON オブジェクトが必要です。", L"需要 JSON 对象。"},
        {"expected string", L"文字列が必要です。", L"需要字符串。"},
        {"expected unsigned integer", L"符号なし整数が必要です。", L"需要无符号整数。"},
        {"integer overflow", L"整数が範囲を超えました。", L"整数超出范围。"},
        {"expected array", L"配列が必要です。", L"需要数组。"},
        {"file size limit", L"ファイルサイズが上限を超えました。", L"文件大小超出限制。"},
        {"short read", L"ファイルを最後まで読み取れません。", L"未能完整读取文件。"},
        {"invalid UTF-8", L"UTF-8 の文字列が無効です。", L"UTF-8 文本无效。"},
        {"invalid UTF-16", L"UTF-16 の文字列が無効です。", L"UTF-16 文本无效。"},
        {"truncated PE", L"DLL のデータが途中で切れています。", L"DLL 文件数据不完整。"},
        {"invalid PE RVA", L"DLL 内の相対アドレスが無効です。", L"DLL 内的相对地址无效。"},
        {"non-ASCII DLL import", L"依存 DLL の名前に ASCII 以外の文字が含まれています。", L"依赖 DLL 的名称含有非 ASCII 字符。"},
        {"invalid DLL import name", L"インポートする DLL 名が無効です。", L"导入的 DLL 名称无效。"},
        {"export name overflow", L"エクスポート名の範囲が不正です。", L"导出名称超出范围。"},
        {"invalid DOS header", L"DLL の DOS ヘッダーが無効です。", L"DLL 的 DOS 文件头无效。"},
        {"expected valid x64 DLL", L"有効な x64 DLL が必要です。", L"需要有效的 x64 DLL 文件。"},
        {"legacy plugin missing direct export version", L"旧プラグインに version 関数の直接エクスポートがありません。", L"旧插件未直接导出 version 函数。"},
        {"legacy plugin has no matching direct create/destroy exports", L"旧プラグインに対応する create / destroy 関数の直接エクスポートがありません。", L"旧插件未直接导出配对的 create 和 destroy 函数。"},
        {"legacy MME entry SHA-256 mismatch", L"検出後に MME の DLL が変更されました。再起動してください。", L"扫描后 MME 文件已变化，请重启以重新检测。"},
        {"unsupported legacy MMDPlugin ABI", L"未対応の旧 MMDPlugin ABI です。", L"不支持此旧版 MMDPlugin ABI。"},
        {"unsupported ABI 4 artifact: expected window_observer_v4", L"ABI 4 には window_observer_v4 が必要です。", L"ABI 4 需要使用 window_observer_v4 配置。"},
        {"invalid import directory", L"DLL のインポートディレクトリが無効です。", L"DLL 导入目录无效。"},
        {"import overflow", L"DLL のインポートが範囲を超えました。", L"DLL 导入信息超出范围。"},
        {"invalid import terminator", L"DLL のインポート終端が無効です。", L"DLL 导入表结束标记无效。"},
        {"delay import must use RVAs", L"遅延インポートには相対アドレスが必要です。", L"延迟导入必须使用相对地址。"},
        {"unterminated import table", L"DLL のインポートテーブルが途中で切れています。", L"DLL 导入表缺少结束标记。"},
        {"cannot identify loaded module", L"読み込んだモジュールを特定できません。", L"无法识别已加载的模块。"},
        {"system DLL mapping is outside the Windows directory", L"システム DLL が Windows フォルダーの外にあります。", L"系统 DLL 不在 Windows 目录中。"},
        {"system DLL mapping is outside Windows servicing directories", L"システム DLL が Windows 管理ディレクトリの外にあります。", L"系统 DLL 不在 Windows 维护目录中。"},
        {"invalid system activation-context assembly", L"システムのアクティブ化コンテキストが無効です。", L"系统激活上下文中的程序集无效。"},
        {"cannot query Windows version", L"Windows のバージョンを取得できません。", L"无法获取 Windows 版本。"},
        {"SHA-256 provider", L"SHA-256 プロバイダーを開けません。", L"无法打开 SHA-256 提供程序。"},
        {"SHA-256 object size", L"SHA-256 の作業領域サイズを取得できません。", L"无法获取 SHA-256 所需的缓冲区大小。"},
        {"SHA-256 create", L"SHA-256 の計算を開始できません。", L"无法开始计算 SHA-256。"},
        {"SHA-256 update", L"SHA-256 の計算に失敗しました。", L"计算 SHA-256 失败。"},
        {"SHA-256 finish", L"SHA-256 の計算を完了できません。", L"无法完成 SHA-256 计算。"},
        {"hash open failed", L"検証するファイルを開けません。", L"无法打开待校验的文件。"},
        {"hash read failed", L"検証するファイルを読み取れません。", L"无法读取待校验的文件。"},
        {"cannot locate system directory", L"システムフォルダーが見つかりません。", L"找不到系统目录。"},
        {"legacy MME is loaded only during graphics startup", L"旧 MME はグラフィックス初期化時のみ読み込めます。", L"旧版 MME 只能在图形系统初始化时加载。"},
        {"legacy MMDPlugin provider mismatch", L"旧 MMDPlugin の互換コンポーネントが一致しません。", L"旧版 MMDPlugin 兼容组件不匹配。"},
        {"minimum Windows version is not met", L"この Windows のバージョンはプラグインの動作要件を満たしていません。", L"当前 Windows 版本低于插件的最低要求。"},
        {"duplicate native DLL basename", L"同じファイル名の依存 DLL が複数あります。", L"有多个同名的依赖 DLL。"},
        {"entry basename collision", L"エントリ DLL と依存 DLL のファイル名が重複しています。", L"入口 DLL 与依赖 DLL 同名。"},
        {"invalid legacy MMDPlugin dependency", L"旧 MMDPlugin の依存 DLL が無効です。", L"旧版 MMDPlugin 的依赖项无效。"},
        {"invalid legacy MMDPlugin provider or dependency", L"旧 MMDPlugin の互換コンポーネントまたは依存 DLL が無効です。", L"旧版 MMDPlugin 的兼容组件或依赖项无效。"},
        {"invalid legacy MMDPlugin facade", L"旧 MMDPlugin 用の MMDFacade が無効です。", L"旧版 MMDPlugin 的 MMDFacade 组件无效。"},
        {"legacy MMDPlugin entry SHA-256 mismatch", L"旧 MMDPlugin の DLL が定義された SHA-256 と一致しません。", L"旧版 MMDPlugin 入口 DLL 的 SHA-256 与清单不符。"},
        {"native DLL dependency cycle", L"依存 DLL が循環参照しています。", L"原生 DLL 之间存在循环依赖。"},
        {"MMDPlugin.dll is not the MMS compatibility provider; install the matching host component", L"MMDPlugin.dll が MMS 用ではありません。対応する互換コンポーネントをインストールしてください。", L"MMDPlugin.dll 不是 MMS 的兼容组件，请安装与宿主匹配的版本。"},
        {"MMDFacade.dll must match this MMS build", L"この MMS に対応する MMDFacade.dll が必要です。", L"需要与当前 MMS 版本匹配的 MMDFacade.dll。"},
        {"API-set import needs safe system search on this Windows installation", L"API セットの読み込みには Windows の安全な DLL 検索機能が必要です。", L"导入 API 集需要 Windows 支持安全 DLL 搜索。"},
        {"loaded module path differs from preflight", L"読み込んだモジュールのパスが事前確認時と異なります。", L"已加载模块的路径与预检查时不一致。"},
        {"DLL changed while loading", L"読み込み中に DLL が変更されました。", L"加载期间 DLL 文件发生了变化。"},
        {"cannot create legacy cache directory", L"旧プラグインのキャッシュフォルダーを作成できません。", L"无法创建旧插件缓存目录。"},
        {"legacy cache requires ordinary directories", L"旧プラグインのキャッシュには通常のフォルダーが必要です。", L"旧插件缓存必须使用普通目录。"},
        {"invalid legacy image file or size", L"旧プラグインのファイルまたはサイズが無効です。", L"旧插件文件或文件大小无效。"},
        {"incomplete legacy image read", L"旧プラグインのファイルを最後まで読み取れません。", L"未能完整读取旧插件文件。"},
        {"legacy cache SHA-256 unavailable", L"旧プラグインのキャッシュに SHA-256 を使用できません。", L"旧插件缓存无法使用 SHA-256。"},
        {"legacy cache hash failed", L"旧プラグインのキャッシュのハッシュを計算できません。", L"无法计算旧插件缓存的哈希值。"},
        {"cannot publish legacy cache image", L"旧プラグインのキャッシュファイルを保存できません。", L"无法保存旧插件缓存文件。"},
        {"legacy cache image content differs", L"旧プラグインのキャッシュ内容が一致しません。", L"旧插件缓存内容不一致。"},
        {"legacy preferences identity unavailable", L"旧プラグインの設定元を特定できません。", L"无法确定旧插件配置的来源。"},
        {"invalid legacy preferences lock", L"旧プラグインの設定ロックが無効です。", L"旧插件配置锁无效。"},
        {"invalid legacy preferences file", L"旧プラグインの設定ファイルが無効です。", L"旧插件配置文件无效。"},
        {"legacy preferences cache is a reparse point", L"旧プラグインの設定キャッシュが再解析ポイントです。", L"旧插件配置缓存是重解析点。"},
        {"legacy settings file exceeds limit", L"旧プラグインの設定ファイルがサイズ上限を超えました。", L"旧插件配置文件大小超出限制。"},
        {"cannot stage legacy preferences", L"旧プラグインの一時設定ファイルを作成できません。", L"无法创建旧插件临时配置文件。"},
        {"cannot publish legacy preferences", L"旧プラグインの設定を保存できません。", L"无法保存旧插件配置。"},
        {"cannot identify loaded legacy module", L"読み込んだ旧モジュールを特定できません。", L"无法识别已加载的旧模块。"},
        {"cannot retain legacy hook module", L"旧フックモジュールを保持できません。", L"无法保留旧版钩子模块。"},
        {"system directory unavailable", L"システムフォルダーを利用できません。", L"系统目录不可用。"},
        {"Windows directory unavailable", L"Windows フォルダーを利用できません。", L"Windows 目录不可用。"},
        {"expected legacy MMDPlugin package", L"旧 MMDPlugin パッケージが必要です。", L"需要旧版 MMDPlugin 插件包。"},
        {"loaded MMDFacade differs from this installation", L"読み込まれた MMDFacade がこのインストールのものと異なります。", L"已加载的 MMDFacade 与当前安装版本不一致。"},
        {"installation directory unavailable", L"インストール先を取得できません。", L"无法获取安装目录。"},
        {"enable only one legacy MME package per process", L"旧 MME パッケージは 1 つだけ有効にしてください。", L"请只启用一个旧版 MME 插件包。"},
        {"legacy package minimum Windows version is not met", L"この Windows のバージョンは旧プラグインの動作要件を満たしていません。", L"当前 Windows 版本低于旧插件的最低要求。"},
        {"legacy modules already loaded; remove the old startup proxy before using a package", L"旧モジュールが既に読み込まれています。旧起動プロキシを外してからパッケージを使用してください。", L"旧模块已经加载，请先移除旧的启动代理再使用插件包。"},
        {"MMDFacade does not include the built-in MME bridge", L"この MMDFacade には MME ブリッジが組み込まれていません。", L"此 MMDFacade 未包含内置 MME 桥接组件。"},
        {"built-in MME bridge initialization failed", L"内蔵 MME ブリッジの初期化に失敗しました。", L"内置 MME 桥接组件初始化失败。"},
        {"legacy MME startup failed", L"旧 MME の起動に失敗しました。", L"旧版 MME 启动失败。"},
    };
    for (const auto& entry : messages)
        if (reason == entry.key) return context + (japanese ? entry.ja : entry.zh);

    // Each prefix ends at the start of a variable argument. Never translate
    // within plugin IDs, filenames, paths or third-party exception details.
    static constexpr Entry prefixes[] = {
        {"invalid plugin ID: ", L"プラグイン ID が無効です：", L"插件 ID 无效："},
        {"invalid version: ", L"バージョン番号が無効です：", L"版本号无效："},
        {"missing path or reparse point: ", L"パスが見つからないか、再解析ポイントです：", L"路径不存在或为重解析点："},
        {"missing file or reparse point: ", L"ファイルが見つからないか、再解析ポイントです：", L"文件不存在或为重解析点："},
        {"legacy MME does not use native ABI field: ", L"旧 MME ではこのネイティブ ABI フィールドを使用できません：", L"旧版 MME 不使用此原生 ABI 字段："},
        {"unsupported legacy MMDPlugin field: ", L"未対応の旧 MMDPlugin フィールド：", L"不支持的旧版 MMDPlugin 字段："},
        {"directory read failed: ", L"フォルダーを読み取れません：", L"无法读取目录："},
        {"invalid JSON at byte ", L"JSON が不正です。バイト位置：", L"JSON 格式无效，字节位置为 "},
        {"missing field: ", L"必須フィールドがありません：", L"缺少必填字段："},
        {"legacy MMDPlugin missing direct export ", L"旧 MMDPlugin に次の直接エクスポートがありません：", L"旧版 MMDPlugin 未直接导出以下函数："},
        {"legacy MME missing direct export ", L"MME に次の直接エクスポートがありません：", L"MME 未直接导出以下回调函数："},
        {"cannot map system DLL binding: ", L"システム DLL をマップできません：", L"无法映射系统 DLL："},
        {"cannot identify system DLL mapping: ", L"システム DLL のマッピングを確認できません：", L"无法确认系统 DLL 映射："},
        {"cannot open Windows directory: ", L"Windows フォルダーを開けません。エラーコード：", L"无法打开 Windows 目录，错误码为 "},
        {"cannot identify Windows directory for ", L"Windows フォルダーを確認できません：", L"无法确定 Windows 目录："},
        {"cannot inspect system activation-context binding: ", L"システムのアクティブ化コンテキストを確認できません：", L"无法检查系统激活上下文绑定："},
        {"cannot resolve system activation-context binding: ", L"システムのアクティブ化コンテキストを解決できません：", L"无法解析系统激活上下文绑定："},
        {"non-system activation-context DLL redirection: ", L"システム以外の DLL にリダイレクトされています：", L"激活上下文重定向到了非系统 DLL："},
        {"cannot hold plugin binary for verification: ", L"検証するプラグインファイルを開けません：", L"无法打开插件文件进行校验："},
        {"undeclared non-system dependency: ", L"未定義の外部依存 DLL：", L"未声明的非系统依赖项："},
        {"system DLL basename differs from Windows binding: ", L"システム DLL 名が Windows の指定と一致しません：", L"系统 DLL 名称与 Windows 绑定不一致："},
        {"loaded DLL basename/content conflict: ", L"同名で内容の異なる DLL が既に読み込まれています：", L"已加载同名但内容不同的 DLL："},
        {"DLL basename already loaded from another path: ", L"別の場所から同名の DLL が既に読み込まれています：", L"已从其他路径加载同名 DLL："},
        {"LoadLibraryEx failed ", L"DLL の読み込みに失敗しました。Win32 エラー ", L"加载 DLL 失败，Win32 错误码为 "},
        {"legacy file access error ", L"旧プラグインのファイルにアクセスできません。エラーコード：", L"无法访问旧插件文件，错误码为 "},
        {"cannot stage legacy cache image (Win32 ", L"旧プラグインの一時キャッシュを作成できません (Win32 ", L"无法创建旧插件临时缓存文件 (Win32 "},
        {"cannot lock legacy preferences initialization, error ", L"旧プラグインの設定を初期化するためのロックを取得できません。エラーコード：", L"无法锁定旧插件配置以进行初始化，错误码为 "},
        {"unattributed old MMEffect.ini: copy the chosen preferences into ", L"旧 MMEffect.ini の保存元を特定できません。使用する設定を次の場所にコピーしてください：", L"无法确定旧 MMEffect.ini 的来源，请将要使用的配置复制到："},
        {"legacy system dependency load failed: ", L"旧プラグインのシステム依存 DLL を読み込めません：", L"无法加载旧插件所需的系统依赖项："},
        {"MMDFacade cannot bind this executable's host exports, error ", L"MMDFacade がホストのエクスポート関数に接続できません。エラーコード：", L"MMDFacade 无法绑定宿主导出函数，错误码为 "},
        {"legacy hook initialization failed, error ", L"旧フックの初期化に失敗しました。エラーコード：", L"旧版钩子初始化失败，错误码为 "},
        {"cannot intercept D3DX file compiler: ", L"D3DX ファイルコンパイラーの接続に失敗しました：", L"无法连接 D3DX 文件编译器："},
    };
    for (const auto& entry : prefixes)
        if (reason.substr(0, entry.key.size()) == entry.key)
            return context + (japanese ? entry.ja : entry.zh) + literal(reason.substr(entry.key.size()));

    // LegacyImagePatch uses "Code: detail"; MME also prefixes that text
    // with the same code. Keep a single code and the localized explanation.
    static constexpr Entry images[] = {
        {"legacy MMDPlugin import rewrite: ", L"旧 MMDPlugin のインポート処理に失敗しました：", L"无法处理旧版 MMDPlugin 的导入表："},
        {"MMHack: ", L"MMHack の読み込みに失敗しました：", L"MMHack 加载失败："},
        {"MMEffect: ", L"MMEffect の読み込みに失敗しました：", L"MMEffect 加载失败："},
    };
    for (const auto& image : images) {
        if (reason.substr(0, image.key.size()) != image.key) continue;
        context += japanese ? image.ja : image.zh;
        const auto detail = reason.substr(image.key.size());
        const auto sep = detail.find_first_of(": ");
        const auto code = detail.substr(0, sep);
        std::string_view extra;
        if (sep != std::string_view::npos) {
            extra = detail.substr(sep);
            while (!extra.empty() && (extra.front() == ':' || extra.front() == ' ')) extra.remove_prefix(1);
            if (extra.substr(0, code.size()) == code) {
                extra.remove_prefix(code.size());
                while (!extra.empty() && (extra.front() == ':' || extra.front() == ' ')) extra.remove_prefix(1);
            }
        }
        static constexpr Entry failures[] = {
            {"EmptyInput", L"DLL が空です。", L"DLL 文件为空。"},
            {"Truncated", L"DLL のデータが途中で切れています。", L"DLL 文件不完整。"},
            {"BadDosHeader", L"DOS ヘッダーが無効です。", L"DOS 文件头无效。"},
            {"BadPeSignature", L"PE 署名が無効です。", L"PE 文件签名无效。"},
            {"UnsupportedOptionalHeader", L"この PE ヘッダー形式には対応していません。", L"不支持此 PE 文件头格式。"},
            {"NotAmd64", L"x64 版の DLL が必要です。", L"需要 x64 版本的 DLL。"},
            {"NotADll", L"有効な DLL ファイルが必要です。", L"需要有效的 DLL 文件。"},
            {"InvalidSectionTable", L"DLL のセクションテーブルが無効です。", L"DLL 节表无效。"},
            {"SectionOverlap", L"DLL のセクションが重複しています。", L"DLL 中存在重叠的节。"},
            {"AmbiguousRvaMapping", L"DLL の相対アドレスを特定できません。", L"无法确定 DLL 内的相对地址。"},
            {"UnsupportedBoundImports", L"バインド済みインポートには対応していません。", L"不支持预绑定的导入表。"},
            {"UnsupportedDelayImports", L"この形式の遅延インポートには対応していません。", L"不支持此延迟导入格式。"},
            {"InvalidImportDirectory", L"DLL のインポートディレクトリが無効です。", L"DLL 导入目录无效。"},
            {"ImportTableUnterminated", L"インポートテーブルの終端がありません。", L"导入表缺少结束标记。"},
            {"InvalidImportDescriptor", L"DLL のインポート記述子が無効です。", L"DLL 导入描述符无效。"},
            {"RvaOutOfRange", L"DLL の相対アドレスが範囲外です。", L"DLL 内的相对地址超出范围。"},
            {"UnterminatedImportName", L"インポート名の終端がありません。", L"导入名称缺少结束标记。"},
            {"ImportNameSlotTooSmall", L"インポート名を格納する領域が足りません。", L"导入名称的存储空间不足。"},
            {"NoMatchingImport", L"必要なインポートが見つかりません。", L"找不到所需的导入项。"},
            {"Overflow", L"DLL のデータが処理可能な範囲を超えています。", L"DLL 数据超出可处理的范围。"},
            {"AllocationFailed", L"DLL の処理に必要なメモリを確保できません。", L"无法分配处理 DLL 所需的内存。"},
        };
        for (const auto& failure : failures)
            if (code == failure.key) {
                auto out = context + (japanese ? failure.ja : failure.zh) + L" (" + literal(code) + L")";
                if (code == "NoMatchingImport" && !extra.empty()) {
                    size_t pos = 0;
                    while (pos < extra.size()) {
                        size_t next = extra.find("; ", pos);
                        auto part = next == std::string_view::npos ? extra.substr(pos) : extra.substr(pos, next - pos);
                        if (part.substr(0, 8) == "missing=")
                            out += (japanese ? L"\n不足しているインポート：" : L"\n缺少导入项：") + literal(part.substr(8));
                        else if (part.substr(0, 9) == "expected=")
                            out += (japanese ? L"\n必要なインポート：" : L"\n需要导入项：") + literal(part.substr(9));
                        else if (part.substr(0, 6) == "found=")
                            out += (japanese ? L"\n検出されたインポート：" : L"\n实际导入项：") + literal(part.substr(6));
                        else if (part == "no import directory")
                            out += japanese ? L"\n詳細：インポートディレクトリがありません。" : L"\n详情：DLL 不包含导入表目录。";
                        else if (!part.empty())
                            out += L"\n" + literal(part);
                        if (next == std::string_view::npos) break;
                        pos = next + 2;
                    }
                }
                return out;
            }
        return context + literal(detail);
    }
    constexpr std::string_view open = "cannot open ";
    if (reason.substr(0, open.size()) == open) {
        const auto path = reason.substr(open.size());
        if ((path.size() >= 3 && path[1] == ':') || path.substr(0, 2) == "\\\\")
            return context + (japanese ? L"ファイルを開けません：" : L"无法打开文件：") + literal(path);
    }
    for (const auto name : {std::string_view("MMDFacade.dll"), std::string_view("MMDPlugin.dll")}) {
        if (reason.substr(0, name.size()) != name) continue;
        const auto suffix = reason.substr(name.size());
        if (suffix == " compatibility component is missing")
            return context + (japanese ? L"互換コンポーネントが見つかりません：" : L"缺少兼容组件：") + literal(name);
        if (suffix == " has ambiguous locations in PLUGINS")
            return context + (japanese ? L"PLUGINS 内に同名のファイルが複数あります：" : L"PLUGINS 中有多个同名文件：") + literal(name);
    }
    constexpr std::string_view dependency = "legacy dependency ";
    constexpr std::string_view loaded = " already loaded from ";
    constexpr std::string_view expected = "; expected ";
    if (reason.substr(0, dependency.size()) == dependency) {
        const auto path = reason.find(loaded, dependency.size());
        const auto target = reason.rfind(expected);
        if (path != reason.npos && target != reason.npos && target > path + loaded.size())
            return context + literal(reason.substr(dependency.size(), path - dependency.size())) +
                (japanese ? L" は既に別の場所から読み込まれています：" : L" 已从其他路径加载：") +
                literal(reason.substr(path + loaded.size(), target - path - loaded.size())) +
                (japanese ? L"\n本来の場所：" : L"\n预期路径：") + literal(reason.substr(target + expected.size()));
    }
    return context + literal(reason);
}
}
