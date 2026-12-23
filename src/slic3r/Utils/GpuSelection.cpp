#include "GpuSelection.hpp"

#include <boost/algorithm/string/predicate.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/convert.hpp>

#ifdef _WIN32
#include <windows.h>
#include <dxgi.h>
#endif

#include <cstdlib>

namespace Slic3r::GpuSelection {

std::vector<std::string> hardware_gpus()
{
    std::vector<std::string> out;
#ifdef _WIN32
    constexpr UINT microsoft = 0x1414; // the Basic Render Driver: the processor, not a card
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))))
        return out;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && desc.VendorId != microsoft)
            out.emplace_back(boost::nowide::narrow(desc.Description));
        adapter->Release();
    }
    factory->Release();
#endif
    return out;
}

void prefer_high_performance_gpu()
{
#ifdef _WIN32
    const std::vector<std::string> gpus = hardware_gpus();
    for (const std::string& gpu : gpus)
        BOOST_LOG_TRIVIAL(info) << "Graphics card: " << gpu;
    if (gpus.empty())
        return;

    // WebView2: its switches, added to any already given (set before the first web view is created).
    std::wstring arguments = L"--force_high_performance_gpu";
    wchar_t      given[4096]{};
    if (GetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", given, DWORD(std::size(given))) > 0)
        arguments = std::wstring(given) + L" " + arguments;
    SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", arguments.c_str());

    // OpenGL: NvOptimusEnablement and AmdPowerXpressRequestHighPerformance cover NVIDIA and AMD; the Windows graphics
    // setting of the program covers any pair of cards. A choice the person made there stays.
    if (gpus.size() < 2)
        return;
    wchar_t exe[MAX_PATH + 1]{};
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0)
        return;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\DirectX\\UserGpuPreferences", 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    if (RegQueryValueExW(key, exe, nullptr, nullptr, nullptr, nullptr) == ERROR_FILE_NOT_FOUND) {
        const wchar_t value[] = L"GpuPreference=2;";
        RegSetValueExW(key, exe, 0, REG_SZ, reinterpret_cast<const BYTE*>(value), sizeof(value));
        BOOST_LOG_TRIVIAL(info) << "Set the high-performance graphics card for " << boost::nowide::narrow(exe);
    }
    RegCloseKey(key);
#endif
}

bool is_software_renderer(const std::string& renderer)
{
    for (const char* name : {"GDI Generic", "Microsoft Basic Render", "llvmpipe", "softpipe", "SwiftShader", "Software Rasterizer"})
        if (boost::icontains(renderer, name))
            return true;
    return false;
}

} // namespace Slic3r::GpuSelection
