#include "windows_version.hpp"

#include <windows.h>

namespace rf::gfx::dx12 {
WindowsVersion windowsVersion() noexcept {
    const auto ntdll=GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return {};
    using QueryVersion=LONG (WINAPI*)(OSVERSIONINFOW*);
    const auto queryVersion=reinterpret_cast<QueryVersion>(GetProcAddress(ntdll,"RtlGetVersion"));
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize=sizeof(info);
    if (!queryVersion || queryVersion(&info)!=0) return {};

    WindowsVersion result{info.dwMajorVersion,info.dwBuildNumber,{}};
    DWORD revision=0,bytes=sizeof(revision);
    if (RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",L"UBR",
            RRF_RT_REG_DWORD,nullptr,&revision,&bytes)==ERROR_SUCCESS)
        result.revision=revision;
    return result;
}
}
