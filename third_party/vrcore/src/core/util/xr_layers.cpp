#include "core/util/xr_layers.h"
#include "core/util/log.h"
#include <windows.h>
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <sstream>
#include <string>
namespace bvr::xrlayers {
void disable_foreign(bool allowOfxrBridge) {
    SetEnvironmentVariableW(L"DISABLE_XR_APILAYER_reshade_1", L"1");
    SetEnvironmentVariableW(L"DISABLE_XR_APILAYER_NOVENDOR_toolkit", L"1");
    SetEnvironmentVariableW(L"XR_APILAYER_NOVENDOR_toolkit_DISABLE", L"1");
    if (!allowOfxrBridge) {
        SetEnvironmentVariableW(L"DISABLE_XR_APILAYER_OFXR_Bridge", L"1");
        SetEnvironmentVariableW(L"OFXR_BRIDGE_DISABLE", L"1");
    }
    const HKEY roots[2] = {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER};
    for (HKEY root : roots) {
        HKEY hk{};
        if (RegOpenKeyExW(root, L"SOFTWARE\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit", 0, KEY_READ, &hk) != ERROR_SUCCESS)
            continue;
        DWORD idx = 0;
        wchar_t name[512]{};
        DWORD nameLen = 512, type = 0, val = 0, valSz = sizeof(val);
        while (RegEnumValueW(hk, idx++, name, &nameLen, nullptr, &type, reinterpret_cast<LPBYTE>(&val), &valSz) == ERROR_SUCCESS) {
            if (type == REG_DWORD && val == 0) {
                std::wstring lower = name;
                std::transform(lower.begin(), lower.end(), lower.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
                // vrcore: also "virtual desktop" (the install folder has a space; ACBF disabled VD's oculus-compatibility layer)
                const bool isVD = lower.find(L"virtualdesktop") != std::wstring::npos || lower.find(L"virtual desktop") != std::wstring::npos ||
                                  lower.find(L"vdxr") != std::wstring::npos;
                const bool isOfxr = lower.find(L"ofxr") != std::wstring::npos;
                if (!isVD && (!isOfxr || !allowOfxrBridge)) {
                    std::ifstream mf(name);
                    if (mf) {
                        std::ostringstream ss; ss << mf.rdbuf();
                        const std::string txt = ss.str();
                        const auto kpos = txt.find("\"disable_environment\"");
                        if (kpos != std::string::npos) {
                            const auto cpos = txt.find(':', kpos);
                            const auto q1 = txt.find('"', cpos + 1);
                            const auto q2 = (q1 != std::string::npos) ? txt.find('"', q1 + 1) : std::string::npos;
                            if (q1 != std::string::npos && q2 != std::string::npos) {
                                const std::string envName = txt.substr(q1 + 1, q2 - q1 - 1);
                                SetEnvironmentVariableA(envName.c_str(), "1");
                                BVR_LOG("[LAYERSOFF] foreign OpenXR layer %ls disabled via %s=1", name, envName.c_str());
                            }
                        }
                    }
                }
            }
            nameLen = 512; valSz = sizeof(val);
        }
        RegCloseKey(hk);
    }
}
} // namespace bvr::xrlayers
