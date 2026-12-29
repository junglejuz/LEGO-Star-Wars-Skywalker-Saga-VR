#include "config.h"

#include "game/game_api.h"

#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <mutex>
#include <set>
#include <vector>

namespace bvr::config {
namespace {

std::mutex g_mu;
std::set<std::wstring> g_known;   // "ini|section|key", lower case
std::set<std::wstring> g_files;   // ini paths read so far, as given

std::wstring lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}
const wchar_t* sec_or(const wchar_t* s) { return s ? s : bvr::game::hooks().ini_section; }

std::wstring path_or(const wchar_t* ini) { return ini ? std::wstring(ini) : launch_ini_path(); }

void remember(const std::wstring& ini, const wchar_t* section, const wchar_t* key) {
    std::lock_guard<std::mutex> l(g_mu);
    g_files.insert(ini);
    g_known.insert(lower(ini) + L"|" + lower(section) + L"|" + lower(key));
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
}

}  // namespace

std::wstring launch_ini_path() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring p = exe;
    const size_t cut = p.find_last_of(L"\\/");
    p = (cut == std::wstring::npos ? std::wstring() : p.substr(0, cut + 1)) + bvr::game::hooks().launch_ini;
    return p;
}

int get_int(const wchar_t* key, int def, const wchar_t* section, const wchar_t* ini) {
    const std::wstring p = path_or(ini);
    remember(p, sec_or(section), key);
    return static_cast<int>(GetPrivateProfileIntW(sec_or(section), key, def, p.c_str()));
}

float get_float(const wchar_t* key, float def, const wchar_t* section, const wchar_t* ini) {
    const std::wstring s = get_string(key, L"", section, ini);
    if (s.empty()) return def;
    wchar_t* end = nullptr;
    const float v = wcstof(s.c_str(), &end);
    return end && end != s.c_str() ? v : def;
}

std::wstring get_string(const wchar_t* key, const wchar_t* def, const wchar_t* section, const wchar_t* ini) {
    const std::wstring p = path_or(ini);
    remember(p, sec_or(section), key);
    wchar_t buf[1024]{};
    GetPrivateProfileStringW(sec_or(section), key, def ? def : L"", buf, 1024, p.c_str());
    return buf;
}

bool set_int(const wchar_t* key, int value, const wchar_t* section, const wchar_t* ini) {
    const std::wstring p = path_or(ini);
    remember(p, sec_or(section), key);
    return WritePrivateProfileStringW(sec_or(section), key, std::to_wstring(value).c_str(), p.c_str()) != 0;
}

void note_known(const wchar_t* key, const wchar_t* section, const wchar_t* ini) { remember(path_or(ini), sec_or(section), key); }

std::string unknown_keys(int max) {
    std::set<std::wstring> files, known;
    {
        std::lock_guard<std::mutex> l(g_mu);
        files = g_files;
        known = g_known;
    }
    std::string out;
    int n = 0, more = 0;
    for (const auto& f : files) {
        std::vector<wchar_t> names(8192);
        const DWORD got = GetPrivateProfileSectionNamesW(names.data(), static_cast<DWORD>(names.size()), f.c_str());
        // sections nobody read from at all are another tool's (or the launcher's own) - only check sections we use
        for (const wchar_t* s = names.data(); got && *s; s += wcslen(s) + 1) {
            const std::wstring prefix = lower(f) + L"|" + lower(s) + L"|";
            bool used = false;
            for (const auto& k : known)
                if (k.compare(0, prefix.size(), prefix) == 0) { used = true; break; }
            if (!used) continue;
            std::vector<wchar_t> body(32768);
            const DWORD bl = GetPrivateProfileSectionW(s, body.data(), static_cast<DWORD>(body.size()), f.c_str());
            for (const wchar_t* e = body.data(); bl && *e; e += wcslen(e) + 1) {
                std::wstring line = e;
                const size_t eq = line.find(L'=');
                std::wstring key = line.substr(0, eq);
                while (!key.empty() && iswspace(key.back())) key.pop_back();
                if (key.empty() || key[0] == L';' || key[0] == L'#') continue;
                if (known.count(prefix + lower(key))) continue;
                if (n < max) {
                    if (!out.empty()) out += ", ";
                    out += narrow(std::wstring(s) + L"." + key);
                    ++n;
                } else {
                    ++more;
                }
            }
        }
    }
    if (more) out += " (+" + std::to_string(more) + " more)";
    return out;
}

}  // namespace bvr::config
