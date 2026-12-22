#pragma once
#include <Windows.h>
#include <filesystem>
#include <string>
#include <set>
#include <cwctype>
#include "pmm_extension.hpp"
#include "pmm_paths.hpp"
#include "ui_language.hpp"
#include "ui_translation.hpp"

namespace mikumikustudio::save_naming {
inline constexpr wchar_t BackupDefault[] = L"[/NAME]_autosave_[/YYYY][/MM][/DD]_[/hh][/mm][/ss]";
inline constexpr wchar_t PreviousBackupDefault[] = L"[/NAME]_autosave_[/YYYY][/MM][/DD]_[/hh][/mm][/ss]_[/fff]";
inline constexpr wchar_t IncrementDefault[] = L"[/NAME]_[/N]";
inline constexpr char BaseKey[] = "org.mikudancestudio.save.naming.base";
inline constexpr char FileKey[] = "org.mikudancestudio.save.naming.file";
inline std::wstring Number(unsigned value, unsigned width) {
    auto result=std::to_wstring(value);
    if(result.size()<width)result.insert(0,width-result.size(),L'0');
    return result;
}
inline bool Expand(const std::wstring& pattern,const std::wstring& name,const SYSTEMTIME& time,
                   const std::wstring& sequence,std::wstring& result,std::wstring& error,
                   unsigned char language = kUiEnglish) {
    result.clear();error.clear();
    for(std::size_t i=0;i<pattern.size();) {
        if(pattern.compare(i,2,L"[/")!=0){result+=pattern[i++];continue;}
        const auto end=pattern.find(L']',i+2);
        const auto token=pattern.substr(i,end==std::wstring::npos?end:end-i+1);
        if(token==L"[/NAME]")result+=name;
        else if(token==L"[/N]")result+=sequence;
        else if(token==L"[/YYYY]")result+=Number(time.wYear,4);
        else if(token==L"[/YY]")result+=Number(time.wYear%100,2);
        else if(token==L"[/MM]")result+=Number(time.wMonth,2);
        else if(token==L"[/DD]")result+=Number(time.wDay,2);
        else if(token==L"[/hh]")result+=Number(time.wHour,2);
        else if(token==L"[/mm]")result+=Number(time.wMinute,2);
        else if(token==L"[/ss]")result+=Number(time.wSecond,2);
        else if(token==L"[/fff]")result+=Number(time.wMilliseconds,3);
        else {
            error = UiText3(language, L"不明なプレースホルダー：", L"Unknown token: ", L"未知占位符：") + token;
            return false;
        }
        i=end+1;
    }
    const auto invalid=[](wchar_t ch){return ch<32 || wcschr(L"<>:\"/\\|?*",ch);};
    if(result.empty() || result.size()>240 || result.back()==L'.' || result.back()==L' '){
        error = UiText3(language,
            L"ファイル名は 1～240 文字で、末尾に空白やピリオドは使えません。",
            L"Use 1–240 characters. The filename cannot end with a space or period.",
            L"文件名须为 1 至 240 个字符，不能以空格或句点结尾。");
        return false;
    }
    for (auto ch : result) if (invalid(ch)) {
        error = UiText3(language, L"ファイル名に使用できない文字があります：", L"Invalid filename character. Avoid ",
            L"文件名不能包含以下字符：");
        error += L"< > : \" / \\ | ? *";
        return false;
    }
    auto base=result.substr(0,result.find(L'.'));
    for(auto& ch:base)ch=towupper(ch);
    if(base==L"CON" || base==L"PRN" || base==L"AUX" || base==L"NUL" ||
       (base.size()==4 && (base.substr(0,3)==L"COM" || base.substr(0,3)==L"LPT") &&
        (base[3]>=L'1' && base[3]<=L'9'))) {
        error = UiText3(language, L"このファイル名はシステムで予約されています。",
            L"This filename is reserved.", L"此文件名由系统保留。");
        return false;
    }
    return true;
}
inline bool Validate(const std::wstring& pattern,std::wstring& error, unsigned char language = kUiEnglish) {
    SYSTEMTIME time{};GetLocalTime(&time);std::wstring expanded;
    if (pattern.size() > 240) {
        error = UiText3(language, L"ファイル名の規則は 240 文字以内で入力してください。",
            L"The naming pattern must be 240 characters or fewer.", L"命名规则不能超过 240 个字符。");
        return false;
    }
    return Expand(pattern,L"Project",time,L"001",expanded,error,language);
}
inline std::wstring ProjectStem(const std::filesystem::path& path,const pmm_extension::Document& document) {
    const auto* file=pmm_extension::Find(document,FileKey);
    const auto* base=pmm_extension::Find(document,BaseKey);
    if(file && base && std::string(file->value.begin(),file->value.end())==path.filename().u8string()) {
        try {
            auto stem=std::filesystem::u8path(std::string(base->value.begin(),base->value.end())).wstring();
            SYSTEMTIME time{};std::wstring result,error;
            if(Expand(L"[/NAME]",stem,time,L"001",result,error))return stem;
        } catch(...) {}
    }
    return path.stem().wstring();
}
inline void Increment(std::wstring& number) {
    for(auto i=number.size();i>0;--i){if(number[i-1]!=L'9'){++number[i-1];return;}number[i-1]=L'0';}
    number.insert(number.begin(),L'1');
}
// A PMM, EMM or plugin sidecar reserves the project name on its own.
inline std::filesystem::path Next(const std::filesystem::path& directory,const std::wstring& pattern,
                                  const std::wstring& name,bool crash=false) {
    SYSTEMTIME time{};GetLocalTime(&time);
    std::set<std::wstring> occupied;
    std::error_code ec;
    for(std::filesystem::directory_iterator it(directory,ec),end;!ec && it!=end;it.increment(ec)) {
        auto filename=it->path().filename().wstring();for(auto& ch:filename)ch=towlower(ch);
        occupied.insert(std::move(filename));
    }
    if(ec && ec!=std::errc::no_such_file_or_directory)return {};
    const bool numbered=pattern.find(L"[/N]")!=std::wstring::npos;
    std::wstring sequence=numbered?L"001":L"000";
    for(bool first=true;;first=false,Increment(sequence)) {
        std::wstring stem,error;
        if(!Expand(pattern,name,time,sequence,stem,error))return {};
        if(crash)stem+=L"_crash";
        if(!numbered && !first)stem+=L"_"+sequence;
        const auto path=directory/(stem+L".pmm");
        if(path.wstring().size()>=250)return {};
        auto key=stem;for(auto& ch:key)ch=towlower(ch);
        const auto projectName = key + L".pmm";
        if (!occupied.count(projectName) && !occupied.count(key + L".emm") &&
            !occupied.count(projectName + pmm_paths::PluginSidecarSuffix)) return path;
    }
}
}
