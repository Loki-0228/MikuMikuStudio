#pragma once

#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/ui_language.hpp"
#include <Windows.h>
#include <string>
#include <string_view>

namespace mikumikustudio::mesh_diagnostic {

// Mesh paths come from path::u8string(), without the marker used by PMM labels.
// System and third-party details may still use the local code page.
inline std::wstring Decode(std::string_view bytes) {
    const std::string value(bytes);
    std::wstring wide;
    if (text_encoding::HasUtf8Bom(value.c_str())) return text_encoding::Display(value.c_str());
    if (text_encoding::Decode(value.c_str(), CP_UTF8, wide)) return wide;
    return text_encoding::Display(value.c_str());
}

inline std::wstring Fixed(unsigned char language, std::string_view diagnostic) {
    struct Entry { std::string_view source; const wchar_t* ja; const wchar_t* zh; };
    static constexpr Entry entries[] = {
        {"Invalid playback range", L"再生範囲が無効です。", L"播放范围无效。"},
        {"the accepted maximum frame must not be negative", L"フレーム番号の上限は 0 以上にしてください。", L"帧号上限不能为负数。"},
        {"both frame rates must be finite and positive", L"両方のフレームレートに有限の正数を指定してください。", L"两个帧率都必须是有限正数。"},
        {"the frame rate ratio is not positive", L"フレームレートの比率は正数にしてください。", L"帧率比必须为正数。"},
        {"The mesh cache retime ratio must be a finite positive number", L"メッシュキャッシュの時間倍率に有限の正数を指定してください。", L"网格缓存的时间倍率必须是有限正数。"},
        {"The mesh cache retime plan is empty", L"メッシュキャッシュの時間調整が準備されていません。", L"尚未准备网格缓存的时间调整方案。"},
        {"The mesh cache retime plan was already applied", L"メッシュキャッシュの時間調整は既に適用されています。", L"网格缓存的时间调整方案已应用。"},
        {"The mesh cache changed after this retime was prepared", L"時間調整の準備後にメッシュキャッシュが変更されました。", L"准备时间调整后，网格缓存已发生变化。"},
        {"The mesh cache retime was rejected by the caller", L"呼び出し元がメッシュキャッシュの時間調整を拒否しました。", L"调用方拒绝了网格缓存的时间调整。"},
        {"The mesh cache retime was cancelled", L"メッシュキャッシュの時間調整を中止しました。", L"已取消网格缓存的时间调整。"},
        {"No scene is available, or playback/export is active", L"利用可能なシーンがないか、再生または書き出し中です。", L"没有可用场景，或正在播放或导出。"},
        {"Invalid path, frame range, frame rate, or model selection", L"パス、フレーム範囲、フレームレート、またはモデルの選択が無効です。", L"路径、帧范围、帧率或所选模型无效。"},
        {"An output object is invalid, duplicated, or has been removed", L"出力対象が無効、重複、または削除済みです。", L"输出对象无效、重复或已被移除。"},
        {"No output object is selected", L"出力対象を選択してください。", L"未选择任何输出对象。"},
        {"Vertex-range filters require native project baking; enable Bake into project", L"頂点範囲で絞り込むには、プロジェクトへのベイクを有効にしてください。", L"按顶点范围筛选时，请启用“烘焙到工程”。"},
        {"A layer bake records into the project; enable Bake into project", L"レイヤーのベイクには、プロジェクトへのベイクを有効にしてください。", L"烘焙图层时，请启用“烘焙到工程”。"},
        {"MMV layer baking is no longer supported in MMS; use native mesh baking or ABC export", L"MMS では MMV レイヤーのベイクをサポートしていません。標準のメッシュベイクまたは ABC 書き出しをご利用ください。", L"MMS 已不再支持 MMV 图层烘焙，请使用原生网格烘焙或导出 ABC。"},
        {"Layer baking is unavailable in MMS", L"MMS ではレイヤーをベイクできません。", L"MMS 不支持图层烘焙。"},
        {"The selected MMV layer does not exist in this project", L"選択した MMV レイヤーはこのプロジェクトに存在しません。", L"此工程中不存在所选的 MMV 图层。"},
        {"A layer bake replaces the whole object: material, vertex or bone-vertex filters would lose the unfiltered parts of the removed FX", L"レイヤーのベイクではオブジェクト全体が置き換わります。材質、頂点、ボーンで絞り込むと、対象外の部分で削除した FX の効果が失われます。", L"图层烘焙会替换整个对象。按材质、顶点或骨骼关联顶点筛选会使未选部分丢失已移除的 FX 效果。"},
        {"A layer bake must cover frame 0 to the last frame of the scene: results outside the range would be lost with the removed FX", L"レイヤーは第 0 フレームからシーンの最終フレームまでベイクしてください。FX を削除すると範囲外の結果が失われます。", L"图层烘焙必须覆盖第 0 帧至场景最后一帧，否则删除 FX 后会丢失范围外的效果。"},
        {"A layer bake must cover every scene object: an unbaked object's upper-layer FX may read this object's intermediate state", L"別のオブジェクトの上位レイヤーの FX が処理途中の状態を参照する可能性があります。シーン全体をベイクしてください。", L"未烘焙对象的上层 FX 可能读取此对象的中间状态，请烘焙整个场景。"},
        {"Select complete objects when baking effect geometry; partial caching would change the unbaked geometry", L"エフェクトの形状をベイクするにはオブジェクト全体を選択してください。一部だけをキャッシュすると残りの形状が変わります。", L"烘焙特效几何时请选择完整对象，部分缓存会改变未烘焙的几何形状。"},
        {"Cannot reserve a unique temporary ABC file", L"重複しない名前の一時 ABC ファイルを確保できません。", L"无法为临时 ABC 文件分配唯一名称。"},
        {"The destination ABC file changed after selection. Choose the output path and confirm again.", L"選択後に出力先の ABC ファイルが変更されました。保存先を選び直して確認してください。", L"选定后目标 ABC 文件发生了变化。请重新选择并确认输出路径。"},
        {"The internal mesh bake work directory is unavailable: the application executable directory cannot be located", L"プログラムの場所を取得できないため、メッシュベイク用の作業フォルダーを利用できません。", L"无法确定程序所在位置，因此不能使用网格烘焙工作目录。"},
        {"Cannot open Alembic output file", L"Alembic の出力ファイルを開けません。", L"无法打开 Alembic 输出文件。"},
        {"A valid device viewport is unavailable for geometry sampling", L"形状のサンプリングに使用できるデバイスのビューポートがありません。", L"没有可用于几何采样的有效设备视口。"},
        {"This mesh has no source-vertex mapping for a partial bake", L"元の頂点との対応情報がないため、メッシュの一部をベイクできません。", L"网格缺少源顶点映射，无法进行部分烘焙。"},
        {"Generated vertices cannot be partially baked without a source index; select the complete object", L"生成された頂点に元のインデックスがないため、一部だけをベイクできません。オブジェクト全体を選択してください。", L"生成的顶点缺少源索引，无法进行部分烘焙。请选择完整对象。"},
        {"Accessories do not have bone-weight selections", L"アクセサリにはボーンウェイトによる選択範囲がありません。", L"配件不支持按骨骼权重选择顶点。"},
        {"Source vertex index exceeds model geometry", L"元の頂点インデックスがモデルの範囲外です。", L"源顶点索引超出了模型的几何范围。"},
        {"This mesh has no source-vertex mapping for a project bake", L"元の頂点との対応情報がないため、メッシュをプロジェクトにベイクできません。", L"网格缺少源顶点映射，无法烘焙到工程。"},
        {"Failed to add Alembic mesh", L"Alembic メッシュを追加できません。", L"无法添加 Alembic 网格。"},
        {"Failed to write Alembic sample", L"Alembic サンプルを書き込めません。", L"无法写入 Alembic 采样数据。"},
        {"Geometry sampling did not complete", L"形状のサンプリングが完了しませんでした。", L"几何采样未完成。"},
        {"Mesh capture is inactive", L"メッシュのキャプチャが開始されていません。", L"网格捕获尚未启动。"},
        {"No visible mesh draws were captured; the current rendering path cannot be exported", L"表示可能なメッシュを取得できませんでした。現在の描画方式では書き出せません。", L"未捕获到可见网格，当前渲染路径无法导出。"},
        {"Failed to close Alembic archive", L"Alembic ファイルを閉じられません。", L"无法关闭 Alembic 归档。"},
        {"The temporary ABC file changed while exporting; retry the export", L"書き出し中に一時 ABC ファイルが変更されました。もう一度書き出してください。", L"导出期间临时 ABC 文件发生变化，请重新导出。"},
        {"Cannot publish the destination ABC file; check its permissions and whether it is open, then retry", L"出力先の ABC ファイルを保存できません。アクセス権と他のアプリで開かれていないかを確認し、再試行してください。", L"无法保存目标 ABC 文件。请检查文件权限及占用情况后重试。"},
        {"Cannot read the sampled ABC for mesh baking; the archive changed or is in use", L"サンプリング済みの ABC ファイルが変更されたか、使用中のため、ベイク用に読み込めません。", L"无法读取用于网格烘焙的 ABC 采样文件。文件已被修改或正在使用。"},
        {"The MMV layer removal could not be committed", L"MMV レイヤーの削除を確定できません。", L"无法提交 MMV 图层的移除操作。"},
        {"Unexpected geometry export failure", L"形状の書き出し中に予期しないエラーが発生しました。", L"几何导出时发生意外错误。"},
        {"Cannot lock the editing windows for baking", L"ベイクのために編集ウィンドウをロックできません。", L"无法锁定编辑窗口以进行烘焙。"},
        {"Invalid writer config", L"書き出し設定が無効です。", L"写入器配置无效。"},
        {"Invalid writer mesh descriptor", L"書き出し用のメッシュ記述が無効です。", L"待写入的网格描述无效。"},
        {"Invalid face set arguments", L"フェースセットの引数が無効です。", L"面集参数无效。"},
        {"Invalid mesh bool property arguments", L"メッシュのブール属性の引数が無効です。", L"网格布尔属性参数无效。"},
        {"Invalid mesh id", L"メッシュ ID が無効です。", L"网格 ID 无效。"},
        {"Failed to flush Alembic output stream", L"Alembic の出力ストリームをディスクに書き込めません。", L"无法将 Alembic 输出流写入磁盘。"},
        {"The mesh source path is invalid or too long", L"メッシュのファイルパスが無効か、長すぎます。", L"网格源文件路径无效或过长。"},
        {"Cannot create a temporary mesh import file", L"メッシュ読み込み用の一時ファイルを作成できません。", L"无法创建导入网格所需的临时文件。"},
        {"Cannot open the original FBX file", L"元の FBX ファイルを開けません。", L"无法打开原始 FBX 文件。"},
        {"FBX references an external vertex cache. Export it as Alembic to import the cached mesh.", L"FBX が外部頂点キャッシュを参照しています。キャッシュされたメッシュを読み込むには、Alembic 形式で書き出してください。", L"FBX 引用了外部顶点缓存。请先将其导出为 Alembic，再导入缓存的网格。"},
        {"Invalid FBX animation start time", L"FBX アニメーションの開始時刻が無効です。", L"FBX 动画的开始时间无效。"},
        {"FBX scene contains no polygon meshes", L"FBX シーンにポリゴンメッシュがありません。", L"FBX 场景中没有多边形网格。"},
        {"Too many imported FBX mesh objects", L"読み込む FBX メッシュの数が上限を超えています。", L"导入的 FBX 网格对象数量超出上限。"},
        {"Invalid live FBX binding", L"FBX のリアルタイム再生の関連付けが無効です。", L"FBX 实时播放绑定无效。"},
        {"No accessory for the live FBX binding", L"FBX のリアルタイム再生に対応するアクセサリがありません。", L"找不到 FBX 实时播放绑定的配件。"},
        {"Invalid saved FBX timing", L"保存された FBX の時間設定が無効です。", L"已保存的 FBX 时间设置无效。"},
        {"the resulting time scale is not a finite positive number", L"変更後の時間倍率が有限の正数ではありません。", L"调整后的时间倍率必须是有限正数。"},
        {"the resulting FBX frame range would leave the timeline", L"変更後の FBX フレーム範囲がタイムラインを超えます。", L"调整后的 FBX 帧范围超出了时间轴。"},
        {"the resulting Alembic frame range would leave the timeline", L"変更後の Alembic フレーム範囲がタイムラインを超えます。", L"调整后的 Alembic 帧范围超出了时间轴。"},
        {"the resulting frame range would leave the timeline", L"変更後のフレーム範囲がタイムラインを超えます。", L"调整后的帧范围超出了时间轴。"},
        {"Cannot load plugins/MmsAlembicIO.dll", L"plugins/MmsAlembicIO.dll を読み込めません。", L"无法加载 plugins/MmsAlembicIO.dll。"},
        {"Invalid plugins/MmsAlembicIO.dll (missing MmsGetAlembicIoTable)", L"plugins/MmsAlembicIO.dll に MmsGetAlembicIoTable がありません。", L"plugins/MmsAlembicIO.dll 缺少 MmsGetAlembicIoTable 接口。"},
        {"Incompatible plugins/MmsAlembicIO.dll table version", L"plugins/MmsAlembicIO.dll のインターフェースのバージョンに互換性がありません。", L"plugins/MmsAlembicIO.dll 接口版本不兼容。"},
        {"Expected an Alembic mesh", L"Alembic メッシュを選択してください。", L"请选择 Alembic 网格文件。"},
        {"Alembic import failed", L"Alembic の読み込みに失敗しました。", L"导入 Alembic 失败。"},
        {"Invalid Alembic accessory binding", L"Alembic アクセサリの関連付けが無効です。", L"Alembic 配件绑定无效。"},
        {"The Alembic cache has no geometry for this accessory", L"Alembic キャッシュにこのアクセサリの形状データがありません。", L"Alembic 缓存中没有此配件的几何数据。"},
        {"Invalid import paths", L"読み込み元または保存先のパスが無効です。", L"导入路径无效。"},
        {"Cannot open mesh file", L"メッシュファイルを開けません。", L"无法打开网格文件。"},
        {"Cannot create mesh import cache", L"メッシュ読み込み用のキャッシュを作成できません。", L"无法创建网格导入缓存。"},
        {"Cannot write mesh import cache", L"メッシュ読み込み用のキャッシュに書き込めません。", L"无法写入网格导入缓存。"},
        {"Invalid imported vertex", L"読み込んだ頂点が無効です。", L"导入的顶点无效。"},
        {"Too many imported mesh objects", L"読み込むメッシュの数が上限を超えています。", L"导入的网格对象数量超出上限。"},
        {"Mesh animation exceeds the timeline range", L"メッシュアニメーションがタイムラインの範囲を超えています。", L"网格动画超出了时间轴范围。"},
        {"Alembic archive contains no polygon meshes", L"Alembic ファイルにポリゴンメッシュがありません。", L"Alembic 文件中没有多边形网格。"},
        {"Alembic archive has no visible triangles", L"Alembic ファイルに表示可能な三角形がありません。", L"Alembic 文件中没有可见三角形。"},
        {"Invalid Alembic sample time", L"Alembic のサンプル時刻が無効です。", L"Alembic 采样时间无效。"},
        {"Alembic hierarchy is too deep", L"Alembic の階層が深すぎます。", L"Alembic 的层级过深。"},
        {"Too many Alembic face sets", L"Alembic のフェースセット数が上限を超えています。", L"Alembic 面集数量超出上限。"},
        {"Alembic mesh has no face topology", L"Alembic メッシュに面のトポロジー情報がありません。", L"Alembic 网格缺少面的拓扑信息。"},
        {"Alembic face set refers outside the mesh topology", L"Alembic のフェースセットがメッシュの範囲外を参照しています。", L"Alembic 面集引用超出了网格范围。"},
        {"Invalid Alembic face", L"Alembic の面が無効です。", L"Alembic 面数据无效。"},
        {"Invalid Alembic vertex index", L"Alembic の頂点インデックスが無効です。", L"Alembic 顶点索引无效。"},
        {"Alembic mesh has excess face indices", L"Alembic メッシュに余分な面インデックスがあります。", L"Alembic 网格包含多余的面索引。"},
        {"Unknown Alembic error", L"Alembic で不明なエラーが発生しました。", L"Alembic 发生未知错误。"},
        {"Invalid archive file handle", L"アーカイブのファイルハンドルが無効です。", L"归档文件句柄无效。"},
        {"Cannot wrap archive handle", L"アーカイブのファイルハンドルを変換できません。", L"无法转换归档文件句柄。"},
        {"Cannot open archive stream", L"アーカイブのストリームを開けません。", L"无法打开归档数据流。"},
        {"Invalid archive child index", L"アーカイブ内の子要素のインデックスが無効です。", L"归档中的子项索引无效。"},
        {"open failed", L"ファイルを開けません。", L"打开文件失败。"},
        {"Invalid native bake frame range", L"ネイティブベイクのフレーム範囲が無効です。", L"原生烘焙的帧范围无效。"},
        {"Imported accessory material index is out of range", L"読み込んだアクセサリの材質インデックスが範囲外です。", L"导入配件的材质索引超出范围。"},
        {"Cannot locate the mesh cache root directory: the application executable directory is unavailable", L"プログラムの場所を取得できないため、メッシュキャッシュの保存先が見つかりません。", L"无法确定程序所在目录，因此找不到网格缓存根目录。"},
        {"The accessory already has a mesh cache binding", L"このアクセサリには既にメッシュキャッシュが関連付けられています。", L"此配件已绑定网格缓存。"},
        {"The mesh cache source path is empty", L"メッシュキャッシュの読み込み元が指定されていません。", L"网格缓存源路径为空。"},
        {"The mesh cache install was rejected by the caller", L"呼び出し元がメッシュキャッシュの適用を拒否しました。", L"调用方拒绝了网格缓存的应用请求。"},
        {"The mesh cache install was cancelled", L"メッシュキャッシュの適用を中止しました。", L"已取消应用网格缓存。"},
        {"The project path is required to resolve the mesh cache sidecars", L"メッシュキャッシュの外部ファイルを探すにはプロジェクトのパスが必要です。", L"需要工程路径才能定位网格缓存的附属文件。"},
        {"The mesh cache record does not start with its magic number", L"メッシュキャッシュの識別子が正しくありません。", L"网格缓存记录的文件标识无效。"},
        {"The mesh cache record has an unsupported version", L"このバージョンのメッシュキャッシュには対応していません。", L"不支持此版本的网格缓存记录。"},
        {"The mesh cache record has an invalid entry count", L"メッシュキャッシュの項目数が無効です。", L"网格缓存记录中的条目数无效。"},
        {"The mesh cache record is shorter than its entry count requires", L"メッシュキャッシュの項目データが不完全です。", L"网格缓存记录的条目数据不完整。"},
        {"The mesh cache record has a non-zero reserved byte", L"メッシュキャッシュの予約バイトが 0 ではありません。", L"网格缓存记录的保留字节不为 0。"},
        {"The mesh cache record has an invalid sidecar path length", L"メッシュキャッシュの外部ファイルのパス長が無効です。", L"网格缓存附属文件的路径长度无效。"},
        {"The mesh cache record is shorter than its time scales require", L"メッシュキャッシュの時間倍率のデータが不完全です。", L"网格缓存记录的时间倍率数据不完整。"},
        {"The mesh cache record carries an invalid time scale", L"メッシュキャッシュの時間倍率が無効です。", L"网格缓存记录的时间倍率无效。"},
        {"The mesh cache record is shorter than its cutoff layers require", L"メッシュキャッシュの打ち切りレイヤーのデータが不完全です。", L"网格缓存记录的截止层数据不完整。"},
        {"The mesh cache record carries an invalid cutoff layer", L"メッシュキャッシュの打ち切りレイヤーが無効です。", L"网格缓存记录的截止层无效。"},
        {"The mesh cache record names an out-of-range object slot", L"メッシュキャッシュが範囲外のオブジェクトスロットを参照しています。", L"网格缓存记录引用的对象槽位超出范围。"},
        {"The mesh cache record names the same object slot twice", L"メッシュキャッシュに同じオブジェクトスロットが重複して登録されています。", L"网格缓存记录重复引用了同一对象槽位。"},
        {"The mesh cache record has trailing bytes", L"メッシュキャッシュの末尾に余分なデータがあります。", L"网格缓存记录末尾有多余数据。"},
        {"the sidecar path length is out of range", L"外部ファイルのパス長が範囲外です。", L"附属文件的路径长度超出范围。"},
        {"the sidecar path contains a control byte", L"外部ファイルのパスに制御文字が含まれています。", L"附属文件路径中包含控制字符。"},
        {"the sidecar path does not end in .mdsmesh.abc", L"外部ファイルの拡張子が .mdsmesh.abc ではありません。", L"附属文件路径必须以 .mdsmesh.abc 结尾。"},
        {"the sidecar path is absolute", L"外部ファイルには相対パスを指定してください。", L"附属文件必须使用相对路径。"},
        {"the sidecar path leaves the project directory", L"外部ファイルのパスがプロジェクトのフォルダー外を指しています。", L"附属文件路径超出了工程目录。"},
        {"A project accessory overlay must refer to an accessory slot", L"アクセサリの上書きデータの参照先がアクセサリスロットではありません。", L"工程的配件覆盖数据必须引用配件槽位。"},
        {"Invalid local accessory overlay archive", L"アクセサリのローカル上書きファイルが無効です。", L"配件的本地覆盖文件无效。"},
        {"The project records a mesh cache, but none of its objects is currently in the scene", L"メッシュキャッシュに記録されたオブジェクトがシーンにありません。", L"工程记录了网格缓存，但当前场景中没有与之对应的对象。"},
    };
    for (const auto& entry : entries)
        if (diagnostic == entry.source) return language == kUiJapanese ? entry.ja : entry.zh;
    return Decode(diagnostic);
}

inline std::wstring Text(unsigned char language, const std::string& diagnostic) {
    if (language != kUiJapanese && language != kUiChinese) return Decode(diagnostic);
    // Match complete host templates. Never search or replace words inside the
    // quoted filename, archive child name, or a third-party diagnostic.
    struct Pattern {
        std::string_view prefix, suffix;
        const wchar_t* ja;
        const wchar_t* zh;
        bool hasDetail = false;
    };
    static constexpr Pattern patterns[] = {
        {"negative frame ", " cannot be retimed", L"負のフレームの時間は調整できません。", L"无法调整负帧的时间。"},
        {"The mesh cache cannot be retimed by ", ": ", L"次の倍率でメッシュキャッシュの時間を調整できません。", L"无法按以下倍率调整网格缓存的时间。", true},
        {"Cannot prepare the mesh cache retime: ", "", L"メッシュキャッシュの時間調整を準備できません。", L"无法准备网格缓存的时间调整。", true},
        {"Cannot prepare the mesh cache retime commit: ", "", L"メッシュキャッシュの時間調整を適用する準備ができません。", L"无法准备提交网格缓存的时间调整。", true},
        {"The mesh cache retime was rejected by the caller: ", "", L"呼び出し元がメッシュキャッシュの時間調整を拒否しました。", L"调用方拒绝了网格缓存的时间调整。", true},
        {"Cannot create the temporary ABC file ", "", L"一時 ABC ファイルを作成できません。", L"无法创建临时 ABC 文件。", true},
        {"Cannot identify the temporary ABC file ", "", L"一時 ABC ファイルを識別できません。", L"无法识别临时 ABC 文件。", true},
        {"Cannot inspect the destination ABC file ", "", L"出力先の ABC ファイルを確認できません。", L"无法检查目标 ABC 文件。", true},
        {"Cannot create the internal mesh bake work directory: ", "", L"メッシュベイク用の作業フォルダーを作成できません。", L"无法创建网格烘焙工作目录。", true},
        {"Cannot open the mesh cache archive '", "'", L"メッシュキャッシュファイルを開けません。", L"无法打开网格缓存文件。"},
        {"Cannot read '", "' as an Alembic archive: ", L"Alembic ファイルとして読み込めません。", L"无法将此文件作为 Alembic 归档读取。", true},
        {"The mesh cache archive child '", "' has no samples", L"メッシュキャッシュの子要素にサンプルがありません。", L"网格缓存子项没有采样数据。"},
        {"Cannot create the mesh cache root directory '", "': ", L"メッシュキャッシュのルートフォルダーを作成できません。", L"无法创建网格缓存根目录。", true},
        {"Cannot create the private mesh cache directory '", "': ", L"専用のメッシュキャッシュフォルダーを作成できません。", L"无法创建专用网格缓存目录。", true},
        {"Cannot find a free private mesh cache directory under '", "'", L"指定の場所に新しいメッシュキャッシュフォルダーを確保できません。", L"无法在以下位置分配新的网格缓存目录。"},
        {"Cannot copy '", "' into the mesh cache: ", L"ファイルをメッシュキャッシュにコピーできません。", L"无法将此文件复制到网格缓存。", true},
        {"The mesh cache source '", "' does not exist", L"メッシュキャッシュの読み込み元が見つかりません。", L"网格缓存源文件不存在。"},
        {"The archive '", "' contains no model_<slot>_material_... or accessory_<slot>_material_... mesh", L"ファイルに model_<slot>_material_... または accessory_<slot>_material_... 形式のメッシュがありません。", L"文件中没有名称符合 model_<slot>_material_... 或 accessory_<slot>_material_... 格式的网格。"},
        {"The archive '", "' names no model or accessory that is currently in the scene", L"ファイルに現在のシーンと一致するモデルやアクセサリがありません。", L"文件中没有与当前场景匹配的模型或配件。"},
        {"The project path '", "' has no directory to resolve the mesh cache sidecars against", L"プロジェクトのパスからメッシュキャッシュの外部ファイルの場所を特定できません。", L"无法根据工程路径定位网格缓存的附属文件。"},
        {"The mesh cache sidecar '", "' does not contain the object slot the project records", L"メッシュキャッシュの外部ファイルにプロジェクトが参照するオブジェクトスロットがありません。", L"网格缓存附属文件中没有工程记录的对象槽位。"},
        {"Cannot enumerate the mesh cache archive: ", "", L"メッシュキャッシュの内容を列挙できません。", L"无法枚举网格缓存的内容。", true},
        {"Cannot prepare the mesh cache load: ", "", L"メッシュキャッシュの読み込みを準備できません。", L"无法准备加载网格缓存。", true},
        {"Cannot prepare the mesh cache commit: ", "", L"メッシュキャッシュの保存を準備できません。", L"无法准备提交网格缓存。", true},
        {"The mesh cache install was rejected by the caller: ", "", L"呼び出し元がメッシュキャッシュの適用を拒否しました。", L"调用方拒绝了网格缓存的应用请求。", true},
    };
    const std::string_view input(diagnostic);
    if (input.substr(0, 6) == "frame ") {
        for (const std::string_view separator : {" maps past the accepted maximum ", " maps far past the accepted maximum "}) {
            const auto split = input.find(separator, 6);
            if (split == std::string_view::npos) continue;
            const auto frame = Decode(input.substr(6, split - 6));
            const auto maximum = Decode(input.substr(split + separator.size()));
            return language == kUiJapanese ? L"フレーム " + frame + L" の変換結果が上限 " + maximum + L" を超えます。"
                                           : L"第 " + frame + L" 帧换算后超出帧号上限 " + maximum + L"。";
        }
    }
    for (const auto& pattern : patterns) {
        if (input.substr(0, pattern.prefix.size()) != pattern.prefix) continue;
        const auto rest = input.substr(pattern.prefix.size());
        const auto end = pattern.suffix.empty() ? 0 : rest.rfind(pattern.suffix);
        if (end == std::string_view::npos) continue;
        const auto detail = rest.substr(end + pattern.suffix.size());
        if (!pattern.hasDetail && !detail.empty()) continue;
        std::wstring result = language == kUiJapanese ? pattern.ja : pattern.zh;
        if (end) result += L"\n" + Decode(rest.substr(0, end));
        if (!detail.empty()) result += L"\n" + Fixed(language, detail);
        return result;
    }
    return Fixed(language, input);
}
}
