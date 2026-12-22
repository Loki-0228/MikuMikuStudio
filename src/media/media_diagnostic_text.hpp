#pragma once

#include "mikumikustudio/ui_language.hpp"
#include <string>
#include <string_view>

namespace mikumikustudio::media_diagnostic {

// The decoder may have failed on another thread before a language switch.
// Resolve the host-owned wording only when the UI displays the error.
inline std::wstring Text(unsigned char language, std::wstring_view diagnostic) {
    struct Message { std::wstring_view zh; const wchar_t* ja; const wchar_t* en; };
    static constexpr Message messages[] = {
        {L"音频解码内存不足或超过字节上限。", L"音声のデコードに必要なメモリが不足しているか、データ量が上限を超えています。", L"Not enough memory to decode the audio, or the byte limit was exceeded."},
        {L"无效或不支持的 WAVE 音频格式。", L"WAVE 音声の形式が無効か、サポートされていません。", L"The WAVE audio format is invalid or unsupported."},
        {L"音频解码内存不足。", L"音声のデコードに必要なメモリが不足しています。", L"Not enough memory to decode the audio."},
        {L"视频解码资源不足。", L"動画のデコードに必要なリソースが不足しています。", L"Not enough resources to decode the video."},
        {L"视频来源无效。", L"動画ソースが無効です。", L"The video source is invalid."},
        {L"视频打开已取消。", L"動画の読み込みをキャンセルしました。", L"Opening the video was cancelled."},
        {L"无法保留视频资源租约。", L"動画リソースの使用権を保持できません。", L"Cannot retain the video resource lease."},
        {L"无法预留视频线程退休槽位。", L"動画のデコードスレッドの終了処理に必要な領域を確保できません。", L"Cannot reserve a slot for video thread cleanup."},
        {L"无法启动视频解码线程。", L"動画のデコードスレッドを開始できません。", L"Cannot start the video decoding thread."},
        {L"视频来源租约无效。", L"動画ソースの使用権が無効です。", L"The video source lease is invalid."},
        {L"无法保留视频来源。", L"動画ソースを保持できません。", L"Cannot retain the video source."},
        {L"视频候选未准备就绪。", L"新しい動画の準備ができていません。", L"The new video is not ready."},
        {L"无法激活视频实例。", L"動画を有効にできません。", L"Cannot activate the video."},
        {L"视频读取已取消。", L"動画の読み取りをキャンセルしました。", L"Reading the video was cancelled."},
        {L"Windows 无法解码该视频。10-bit H.264 等格式需要 FFmpeg；请将 ffmpeg.exe 放入程序的 tools 目录或 PATH", L"Windows でこの動画をデコードできません。10 ビット H.264 などの形式には FFmpeg が必要です。ffmpeg.exe をプログラムの tools フォルダーか PATH の通った場所に配置してください。", L"Windows cannot decode this video. Formats such as 10-bit H.264 require FFmpeg. Place ffmpeg.exe in the application's tools directory or on PATH."},
    };
    struct Operation { std::wstring_view en; const wchar_t* ja; const wchar_t* zh; };
    static constexpr Operation operations[] = {
        {L"COM initialization", L"COM の初期化", L"初始化 COM"},
        {L"Media Foundation initialization", L"Media Foundation の初期化", L"初始化 Media Foundation"},
        {L"Open audio", L"音声ファイルを開く", L"打开音频文件"},
        {L"Select audio", L"音声ストリームの選択", L"选择音频流"},
        {L"Audio media type", L"音声メディア形式の設定", L"设置音频媒体类型"},
        {L"Decode PCM audio", L"PCM 音声のデコード", L"解码 PCM 音频"},
        {L"PCM media type", L"PCM メディア形式の取得", L"读取 PCM 媒体类型"},
        {L"Audio sample rate", L"音声サンプルレートの取得", L"读取音频采样率"},
        {L"Audio channels", L"音声チャンネル数の取得", L"读取音频声道数"},
        {L"Audio bit depth", L"音声ビット深度の取得", L"读取音频位深"},
        {L"Audio must decode to mono or stereo PCM16", L"モノラルまたはステレオの 16 ビット PCM へのデコードが必要です。", L"音频必须解码为单声道或立体声的 16 位 PCM。"},
        {L"Locate decoded audio cache", L"デコード済み音声のキャッシュの検索", L"定位解码音频缓存"},
        {L"Create decoded audio cache", L"デコード済み音声のキャッシュの作成", L"创建解码音频缓存"},
        {L"Open audio cache", L"音声キャッシュを開く", L"打开音频缓存"},
        {L"Write WAV header", L"WAV ヘッダーの書き込み", L"写入 WAV 文件头"},
        {L"Read audio", L"音声データの読み取り", L"读取音频数据"},
        {L"Audio format changed", L"音声形式が変更されました。", L"音频格式发生变化。"},
        {L"PCM buffer", L"PCM バッファーの取得", L"获取 PCM 缓冲区"},
        {L"Lock PCM buffer", L"PCM バッファーのロック", L"锁定 PCM 缓冲区"},
        {L"Write audio cache", L"音声キャッシュの書き込み", L"写入音频缓存"},
        {L"Decoded audio exceeds the configured byte limit", L"デコードした音声のデータ量が設定した上限を超えています。", L"解码后的音频超出了设定的字节上限。"},
        {L"Empty or incomplete audio", L"音声データが空か不完全です。", L"音频数据为空或不完整。"},
        {L"Finalize audio cache", L"音声キャッシュの書き込み完了処理", L"完成音频缓存写入"},
        {L"Video COM initialization", L"動画用 COM の初期化", L"初始化视频 COM 组件"},
        {L"Prepare video process lifetime", L"動画のデコードプロセスの準備", L"准备视频解码进程"},
        {L"Video pipe", L"動画用パイプの作成", L"创建视频管道"},
        {L"Video pipe ownership", L"動画用パイプの所有権の設定", L"设置视频管道所有权"},
        {L"Video process streams", L"動画プロセスの入出力ストリームの設定", L"设置视频进程输入输出流"},
        {L"Video process attributes", L"動画プロセスの属性の設定", L"设置视频进程属性"},
        {L"Video process handles", L"動画プロセスのハンドルの設定", L"设置视频进程句柄"},
        {L"Start FFmpeg video decoder", L"FFmpeg 動画デコーダーの起動", L"启动 FFmpeg 视频解码器"},
        {L"Incomplete FFmpeg video frame", L"FFmpeg が返した動画フレームが不完全です。", L"FFmpeg 返回的视频帧不完整。"},
        {L"FFmpeg video decode timeout", L"FFmpeg による動画のデコードがタイムアウトしました。", L"FFmpeg 视频解码超时。"},
        {L"Read FFmpeg video frame", L"FFmpeg 動画フレームの読み取り", L"读取 FFmpeg 视频帧"},
        {L"RGB32 media type", L"RGB32 メディア形式の取得", L"读取 RGB32 媒体类型"},
        {L"Video pixel format", L"動画のピクセル形式の取得", L"读取视频像素格式"},
        {L"Video must decode to RGB32", L"動画を RGB32 にデコードする必要があります。", L"视频必须解码为 RGB32。"},
        {L"Video dimensions", L"動画サイズの取得", L"读取视频尺寸"},
        {L"Invalid video dimensions", L"動画のサイズが無効です。", L"视频尺寸无效。"},
        {L"Video stride", L"動画の行間隔の取得", L"读取视频行跨度"},
        {L"Video frame buffer", L"動画フレームバッファーの取得", L"获取视频帧缓冲区"},
        {L"Lock video frame", L"動画フレームのロック", L"锁定视频帧"},
        {L"Truncated video frame or invalid stride", L"動画フレームが不完全か、行間隔が無効です。", L"视频帧被截断或行跨度无效。"},
        {L"Video reader attributes", L"動画リーダーの属性の設定", L"设置视频读取器属性"},
        {L"Open video", L"動画ファイルを開く", L"打开视频文件"},
        {L"Select video", L"動画ストリームの選択", L"选择视频流"},
        {L"Native video format", L"元の動画形式の取得", L"读取原始视频格式"},
        {L"Native video dimensions", L"元の動画サイズの取得", L"读取原始视频尺寸"},
        {L"Video has no finite duration", L"動画の長さを特定できません。", L"无法确定视频时长。"},
        {L"Video media type", L"動画メディア形式の設定", L"设置视频媒体类型"},
        {L"Decode RGB32 video", L"RGB32 動画のデコード", L"解码 RGB32 视频"},
        {L"Open basic video reader", L"基本動画リーダーの起動", L"打开基础视频读取器"},
        {L"Seek video", L"動画の再生位置の移動", L"定位视频播放位置"},
        {L"Read video frame", L"動画フレームの読み取り", L"读取视频帧"},
        {L"Video decoder returned no frames", L"動画デコーダーがフレームを返しませんでした。", L"视频解码器未返回任何帧。"},
        {L"Video has no frames", L"動画にフレームがありません。", L"视频中没有任何帧。"},
        {L"FFmpeg could not decode the first video frame", L"FFmpeg で動画の最初のフレームをデコードできませんでした。", L"FFmpeg 无法解码视频首帧。"},
    };

    constexpr std::wstring_view audioTip = L"\nWindows 无法解码该文件。请检查文件及系统媒体组件。";
    const bool audio = diagnostic.size() >= audioTip.size() &&
        diagnostic.substr(diagnostic.size() - audioTip.size()) == audioTip;
    if (audio) diagnostic.remove_suffix(audioTip.size());

    // Describe() attaches a fixed-width HRESULT. Keep its original spelling.
    std::wstring_view code;
    constexpr auto codeSize = std::wstring_view(L" (0x00000000)").size();
    if (diagnostic.size() >= codeSize && diagnostic.back() == L')') {
        const auto candidate = diagnostic.substr(diagnostic.size() - codeSize);
        if (candidate.substr(0, 4) == L" (0x" &&
            candidate.substr(4, 8).find_first_not_of(L"0123456789abcdefABCDEF") == std::wstring_view::npos) {
            code = candidate;
            diagnostic.remove_suffix(code.size());
        }
    }
    std::wstring result(diagnostic);
    for (const auto& message : messages) {
        if (diagnostic != message.zh) continue;
        if (language != kUiChinese) result = language == kUiJapanese ? message.ja : message.en;
        break;
    }
    for (const auto& operation : operations) {
        if (diagnostic != operation.en) continue;
        if (language == kUiJapanese) result = operation.ja;
        if (language == kUiChinese) result = operation.zh;
        break;
    }
    result += code;
    if (audio) {
        if (language == kUiJapanese) result += L"\nWindows でこのファイルをデコードできません。ファイルとシステムのメディアコンポーネントを確認してください。";
        else if (language == kUiChinese) result += audioTip;
        else result += L"\nWindows cannot decode this file. Check the file and the system media components.";
    }
    return result;
}
}
