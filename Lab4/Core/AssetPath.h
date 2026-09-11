#pragma once

#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>
#include <iterator>
#include <initializer_list>

namespace asset
{
    inline std::filesystem::path Utf8Path(const std::string& utf8)
    {
        return std::filesystem::u8path(utf8);
    }

    inline std::string ToUtf8(const std::filesystem::path& path)
    {
#if defined(__cpp_lib_char8_t)
        const auto u8 = path.u8string();
        return std::string(reinterpret_cast<const char*>(u8.c_str()), u8.size());
#else
        return path.u8string();
#endif
    }

    inline std::filesystem::path ExecutableDirectory()
    {
        wchar_t buffer[32768]{};
        const DWORD n = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
        if (!n || n >= std::size(buffer))
            return {};
        return std::filesystem::path(buffer).parent_path();
    }

    inline std::vector<std::filesystem::path> SearchRoots()
    {
        std::vector<std::filesystem::path> roots;

        wchar_t envBuffer[32768]{};
        const DWORD envLen = GetEnvironmentVariableW(L"CG_ASSET_ROOT", envBuffer, static_cast<DWORD>(std::size(envBuffer)));
        if (envLen > 0 && envLen < std::size(envBuffer))
            roots.emplace_back(envBuffer);

        roots.emplace_back(std::filesystem::current_path());

        const auto exe = ExecutableDirectory();
        if (!exe.empty())
        {
            roots.emplace_back(exe);
            roots.emplace_back(exe / L"assets");
            roots.emplace_back(exe / L".." / L".." / L"Lab4");
            roots.emplace_back(exe / L".." / L".." / L"Lab4" / L"Models");
            roots.emplace_back(exe / L".." / L".." / L"Lab4" / L"ExternalAssets" / L"Sponza");
            roots.emplace_back(exe / L".." / L".." / L"ExternalAssets" / L"Sponza");
        }

        return roots;
    }

    inline std::string Resolve(const std::string& name)
    {
        namespace fs = std::filesystem;
        const fs::path requested = Utf8Path(name);

        std::error_code ec;
        if (requested.is_absolute() && fs::exists(requested, ec))
            return ToUtf8(fs::weakly_canonical(requested, ec));

        if (fs::exists(requested, ec))
            return ToUtf8(fs::weakly_canonical(requested, ec));

        for (const fs::path& root : SearchRoots())
        {
            for (const fs::path& candidate : {
                    root / requested,
                    root / L"Models" / requested,
                    root / L"Assets" / requested,
                    root / L"Shaders" / requested })
            {
                if (fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec))
                    return ToUtf8(fs::weakly_canonical(candidate, ec));
            }
        }

        return name;
    }

    inline std::string ResolveAny(std::initializer_list<std::string> names)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        for (const std::string& name : names)
        {
            const std::string resolved = Resolve(name);
            const fs::path p = Utf8Path(resolved);
            if (fs::exists(p, ec) && fs::is_regular_file(p, ec)) return resolved;
        }
        return names.size() ? *names.begin() : std::string{};
    }

    inline std::wstring Utf8ToWide(const std::string& text)
    {
        if (text.empty()) return {};
        const int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
        if (count <= 0) return std::wstring(text.begin(), text.end());
        std::wstring out(static_cast<size_t>(count), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), count);
        return out;
    }
}

inline std::string ResolveAsset(const std::string& name) { return asset::Resolve(name); }
inline std::string ResolveAssetAny(std::initializer_list<std::string> names) { return asset::ResolveAny(names); }
inline std::wstring ToWide(const std::string& text) { return asset::Utf8ToWide(text); }
