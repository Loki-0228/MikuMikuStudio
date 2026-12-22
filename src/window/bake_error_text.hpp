#pragma once
#include "mikumikustudio/ui_language.hpp"
#include <string>
#include <string_view>

namespace mikumikustudio::bake {
// The low-level validators also serve non-UI callers. Only translate their
// complete fixed reasons here, never fragments of paths or third-party errors.
inline const wchar_t* DisplayBakeError(unsigned char language, const wchar_t* message, std::wstring& storage) {
    if (!message || !*message) return message;
    struct Reason { const wchar_t* en; const wchar_t* ja; const wchar_t* zh; };
    static constexpr Reason reasons[] = {
        {L"The track has no keys to resample.", L"トラックに再サンプリングするキーがありません。", L"轨道中没有可重新采样的关键帧。"},
        {L"The channel list does not match its field list.", L"チャンネルと項目の一覧が一致しません。", L"通道列表与字段列表不一致。"},
        {L"Every baked track keeps a valid frame-zero key.", L"各トラックに有効な 0 フレームのキーが必要です。", L"每条烘焙轨道都必须保留有效的第 0 帧关键帧。"},
        {L"A baked value or frame is outside the allowed range.", L"焼き込む値またはフレーム番号が範囲外です。", L"烘焙值或帧号超出允许范围。"},
        {L"The native key capacity would be exceeded.", L"ネイティブキーの保存上限を超えます。", L"关键帧数量将超出原生存储容量。"},
        {L"The model has no such morph.", L"モデルに指定されたモーフがありません。", L"模型中没有指定的表情。"},
        {L"The morph track is not a valid key chain.", L"モーフトラックのキーの連結が不正です。", L"表情轨道的关键帧链无效。"},
        {L"The morph track holds a non-finite value.", L"モーフトラックに有限でない値があります。", L"表情轨道包含非有限值。"},
        {L"The morph track is longer than the native pool.", L"モーフトラックのキー数が保存上限を超えています。", L"表情轨道的关键帧数量超出存储容量。"},
        {L"The model has no display track.", L"モデルに表示トラックがありません。", L"模型没有显示轨道。"},
        {L"The display track is not a valid key chain.", L"表示トラックのキーの連結が不正です。", L"显示轨道的关键帧链无效。"},
        {L"The display track is missing its IK state storage.", L"表示トラックに IK 状態の保存領域がありません。", L"显示轨道缺少 IK 状态存储。"},
        {L"The display track is missing its selector storage.", L"表示トラックに外親の選択情報の保存領域がありません。", L"显示轨道缺少外亲选择信息的存储空间。"},
        {L"The display track is longer than the native pool.", L"表示トラックのキー数が保存上限を超えています。", L"显示轨道的关键帧数量超出存储容量。"},
        {L"Invalid camera bake channels or range.", L"カメラの焼き込みチャンネルまたは範囲が無効です。", L"相机烧录通道或范围无效。"},
        {L"Cannot prepare the camera bake boundaries. Original data preserved.", L"カメラの焼き込み範囲の境界を準備できません。元のデータは保持されています。", L"无法准备相机烧录边界，原数据已保留。"},
        {L"Cannot prepare the camera bake result. Original data preserved.", L"カメラの焼き込み結果を準備できません。元のデータは保持されています。", L"无法准备相机烧录结果，原数据已保留。"},

        {L"The layer changed object visibility.", L"レイヤーによってオブジェクトの表示状態が変わりました。", L"该层更改了对象的可见性。"},
        {L"The layer changed the mesh size.", L"レイヤーによってメッシュの要素数が変わりました。", L"该层更改了网格的顶点、三角形或材质数量。"},
        {L"The layer changed UV, edge or source-vertex data.", L"レイヤーによって UV、エッジ、または元の頂点データが変わりました。", L"该层更改了 UV、描边或源顶点数据。"},
        {L"The layer changed the topology or material assignment.", L"レイヤーによってトポロジーまたは材質の割り当てが変わりました。", L"该层更改了网格拓扑或材质分配。"},
        {L"The layer changed a material.", L"レイヤーによって材質が変わりました。", L"该层更改了材质。"},
        {L"The layer output carries no mesh.", L"レイヤーの出力にメッシュがありません。", L"该层的输出不包含网格。"},
        {L"The layer mesh and its vertex bindings disagree.", L"レイヤーのメッシュと頂点のバインド情報が一致しません。", L"该层的网格与顶点绑定信息不一致。"},
        {L"A render vertex has no layer binding.", L"レイヤーにバインドされていない描画頂点があります。", L"部分渲染顶点缺少层绑定信息。"},
        {L"The snapshot carried no morph-deformed geometry.", L"スナップショットにモーフ適用後の形状データがありません。", L"快照缺少应用表情变形后的几何数据。"},
        {L"The layer mesh is not the native skinning result of its own state.", L"レイヤーのメッシュが現在の状態から計算したスキニング結果と一致しません。", L"该层网格与按当前状态计算的原生蒙皮结果不一致。"},
        {L"The layer mesh normals are not the native skinning result of their own state.", L"レイヤーのメッシュ法線が現在の状態から計算したスキニング結果と一致しません。", L"该层网格的法线与按当前状态计算的原生蒙皮结果不一致。"},

        {L"invalid request", L"焼き込みの設定が無効です。", L"烘焙参数无效。"},
        {L"model changed", L"対象のモデルが変わりました。", L"目标模型已更改。"},
        {L"invalid source pose", L"元のポーズが無効です。", L"源姿势无效。"},
        {L"invalid bone", L"対象のボーンが無効です。", L"目标骨骼无效。"},
        {L"invalid bone chain", L"ボーンのキーの連結が不正です。", L"骨骼关键帧链无效。"},
        {L"invalid display frame", L"表示フレームが無効です。", L"显示帧无效。"},
        {L"invalid parent track", L"外親トラックが無効です。", L"外亲轨道无效。"},
        {L"invalid visibility", L"表示状態が無効です。", L"可见性设置无效。"},
        {L"invalid IK flag", L"IK の状態が無効です。", L"IK 开关状态无效。"},
        {L"cannot read authored curves", L"編集したカーブを読み込めません。", L"无法读取已编辑的曲线。"},
        {L"history busy", L"編集履歴は使用中です。", L"编辑历史正忙。"},
        {L"history changed", L"編集履歴が変わりました。", L"编辑历史已更改。"},
        {L"cannot prepare motion", L"モーションを準備できません。", L"无法准备动作数据。"},
        {L"cannot commit motion", L"モーションを書き込めません。", L"无法写入动作数据。"},
        {L"invalid bone motion snapshot", L"ボーンモーションのスナップショットが無効です。", L"骨骼动作快照无效。"},
        {L"missing display keys", L"表示キーがありません。", L"缺少显示关键帧。"},
        {L"invalid bake mode", L"焼き込みモードが無効です。", L"烘焙模式无效。"},
        {L"Invalid motion samples or error tolerance.", L"モーションのサンプルまたは許容誤差が無効です。", L"动作采样数据或允许误差无效。"},
        {L"Invalid sampled bone pose, controls or frame order.", L"サンプリングしたボーンの姿勢、制御点、またはフレーム順が無効です。", L"采样的骨骼姿势、控制点或帧顺序无效。"},
        {L"Invalid motion reduction range or error tolerance.", L"キー削減の範囲または許容誤差が無効です。", L"动作抽帧范围或允许误差无效。"},
        {L"invalid bone name", L"ボーン名が無効です。", L"骨骼名称无效。"},
        {L"unsupported control character in bone name", L"ボーン名に未対応の制御文字が含まれています。", L"骨骼名称含有不支持的控制字符。"},
        {L"invalid bone hierarchy", L"ボーン階層が無効です。", L"骨骼层级无效。"},
        {L"bone transform is outside its singular parent's range", L"親ボーンの変換が特異なため、子ボーンの変換を表現できません。", L"父骨骼的变换矩阵不可逆，无法表示子骨骼的变换。"},
        {L"cannot encode the bone scale matrix accurately", L"ボーンの拡大縮小行列を正確に記録できません。", L"无法准确编码骨骼缩放矩阵。"},
        {L"cannot create FBX staging file", L"FBX の一時ファイルを作成できません。", L"无法创建 FBX 临时文件。"},
        {L"invalid FBX source curve", L"FBX の元カーブが無効です。", L"FBX 源曲线无效。"},
        {L"FBX key value exceeds float range", L"FBX キーの値が単精度浮動小数点数の範囲外です。", L"FBX 关键帧值超出单精度浮点数范围。"},
        {L"FBX tangent exceeds float range", L"FBX の接線の傾きが単精度浮動小数点数の範囲外です。", L"FBX 切线斜率超出单精度浮点数范围。"},
        {L"bone evaluation failed", L"ボーンの姿勢を計算できません。", L"无法计算骨骼姿势。"},
        {L"FBX animation exceeds sampling memory limit", L"FBX アニメーションのサンプリングに必要なメモリが上限を超えています。", L"FBX 动画采样所需内存超出上限。"},
        {L"cannot capture FBX skeleton", L"FBX のスケルトンを取得できません。", L"无法获取 FBX 骨架。"},
        {L"cannot read FBX skeleton", L"FBX のスケルトンを読み込めません。", L"无法读取 FBX 骨架。"},
        {L"FBX destination changed or could not be published", L"FBX の出力先が変更されたか、ファイルを保存できませんでした。", L"FBX 输出位置已更改或文件无法保存。"},
        {L"invalid FBX source bone key", L"FBX 出力元のボーンキーが無効です。", L"FBX 源骨骼关键帧无效。"},
        {L"invalid FBX source bone key chain", L"FBX 出力元のボーンキーの連結が不正です。", L"FBX 源骨骼关键帧链无效。"},
        {L"invalid FBX source bone hierarchy", L"FBX 出力元のボーン階層が無効です。", L"FBX 源骨骼层级无效。"},
        {L"invalid FBX source parent selector", L"FBX 出力元の外親指定が無効です。", L"FBX 源外亲选择信息无效。"},
        {L"invalid FBX source display key chain", L"FBX 出力元の表示キーの連結が不正です。", L"FBX 源显示关键帧链无效。"},
        {L"missing FBX source IK links", L"FBX 出力元の IK リンクがありません。", L"FBX 源数据缺少 IK 链接。"},
        {L"invalid FBX source timing controls", L"FBX 出力元の時間制御点が無効です。", L"FBX 源时间控制点无效。"},
        {L"invalid FBX morph range", L"FBX のモーフ範囲が無効です。", L"FBX 表情范围无效。"},
        {L"missing FBX source morphs", L"FBX 出力元のモーフがありません。", L"FBX 源数据缺少表情。"},
        {L"invalid FBX source bone morph entries", L"FBX 出力元のボーンモーフ項目が無効です。", L"FBX 源骨骼表情条目无效。"},
        {L"invalid FBX source morph group", L"FBX 出力元のグループモーフが無効です。", L"FBX 源组合表情无效。"},
        {L"invalid FBX source morph link", L"FBX 出力元のモーフ参照が無効です。", L"FBX 源表情关联无效。"},
        {L"invalid FBX morph target bone", L"FBX のモーフ対象ボーンが無効です。", L"FBX 表情的目标骨骼无效。"},
        {L"invalid FBX source range", L"FBX の出力元の範囲が無効です。", L"FBX 源范围无效。"},
        {L"invalid FBX source model tables", L"FBX 出力元のモデルのデータテーブルが無効です。", L"FBX 源模型数据表无效。"},
        {L"invalid FBX source parent", L"FBX 出力元の親ボーンが無効です。", L"FBX 源父骨骼无效。"},
        {L"invalid FBX source ancestor", L"FBX 出力元の上位ボーンが無効です。", L"FBX 源祖先骨骼无效。"},
    };

    std::wstring_view reason(message);
    // Channel validation and motion conversion may supply a localized heading
    // and an untranslated cause. A later line may hold the retained file path.
    const auto end = reason.find_first_of(L"\r\n");
    reason = reason.substr(0, end);
    for (const std::wstring_view prefix : {L"烧录值或关键帧容量无效。 ", L"焼き込めない値または容量です。 ",
                                           L"动作烘焙未完成。", L"モーション焼き込みに失敗しました。"}) {
        if (reason.substr(0, prefix.size()) == prefix) { reason.remove_prefix(prefix.size()); break; }
    }
    for (const auto& entry : reasons) {
        if (reason != entry.en && reason != entry.zh) continue;
        const auto* localized = language == kUiJapanese ? entry.ja : language == kUiChinese ? entry.zh : entry.en;
        if (reason == localized) return message;
        if (reason.data() == message && end == std::wstring_view::npos) return localized;
        storage.assign(message, reason.data() - message);
        storage += localized;
        if (end != std::wstring_view::npos) storage += message + end;
        return storage.c_str();
    }
    return message;
}
}
