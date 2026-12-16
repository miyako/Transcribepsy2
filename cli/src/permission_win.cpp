#include "permission.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace tp2 {

#ifdef _WIN32
namespace {

// Reads the CapabilityAccessManager consent value ("Allow" / "Deny").
std::wstring consent(HKEY root, const wchar_t * subkey) {
    wchar_t value[32] = {0};
    DWORD size = sizeof(value);
    if (RegGetValueW(root, subkey, L"Value", RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS) return {};
    return value;
}

}  // namespace

std::string microphone_authorization() {
    const wchar_t * store = L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\microphone";
    const wchar_t * nonpackaged =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\microphone\\NonPackaged";
    const std::wstring machine = consent(HKEY_LOCAL_MACHINE, store);
    if (machine == L"Deny") return "restricted";  // device-wide policy
    const std::wstring user = consent(HKEY_CURRENT_USER, store);
    const std::wstring desktop = consent(HKEY_CURRENT_USER, nonpackaged);
    if (user == L"Deny" || desktop == L"Deny") return "denied";
    if (user == L"Allow" && (desktop == L"Allow" || desktop.empty())) return "authorized";
    return "unknown";
}
#else
std::string microphone_authorization() { return "unknown"; }
#endif

bool microphone_request_supported() { return false; }
std::string request_microphone_access() { return microphone_authorization(); }

}  // namespace tp2
