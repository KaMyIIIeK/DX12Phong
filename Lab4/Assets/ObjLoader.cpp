#include "ObjLoader.h"
#include "DirectStorageReader.h"
#include "AssetPath.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <tuple>
#include <sstream>
#include <unordered_map>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace DirectX;
namespace fs = std::filesystem;

namespace
{
    std::string Trim(const std::string& s)
    {
        const size_t b = s.find_first_not_of(" \t\r\n");
        const size_t e = s.find_last_not_of(" \t\r\n");
        return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
    }

    std::string ToLowerAscii(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value;
    }

    std::string MapPath(std::istringstream& ss)
    {
        std::string rest;
        std::getline(ss, rest);
        rest = Trim(rest);
        if (rest.empty()) return {};

        // Preserve quoted file names with spaces. Blender/MTL options, when present,
        // are placed before the final texture path.
        const size_t firstQuote = rest.find('\"');
        const size_t lastQuote = rest.rfind('\"');
        if (firstQuote != std::string::npos && lastQuote > firstQuote)
            return rest.substr(firstQuote + 1, lastQuote - firstQuote - 1);

        std::istringstream tokens(rest);
        std::string token, last;
        while (tokens >> token) last = token;
        return last;
    }

    bool Exists(const fs::path& p)
    {
        std::error_code ec;
        return fs::exists(p, ec) && fs::is_regular_file(p, ec);
    }

    std::vector<std::string> PathPartsLower(const fs::path& path)
    {
        std::vector<std::string> parts;
        for (const auto& part : path)
        {
            const std::string value = ToLowerAscii(asset::ToUtf8(part));
            if (!value.empty() && value != "." && value != "..")
                parts.push_back(value);
        }
        return parts;
    }

    int MatchingSuffixScore(const fs::path& requested, const fs::path& candidate)
    {
        const auto a = PathPartsLower(requested);
        const auto b = PathPartsLower(candidate);
        int score = 0;
        size_t ia = a.size();
        size_t ib = b.size();
        while (ia > 0 && ib > 0 && a[ia - 1] == b[ib - 1])
        {
            ++score;
            --ia;
            --ib;
        }
        return score;
    }

    const fs::path* FindBestTextureMatch(const fs::path& root, const fs::path& requested)
    {
        if (root.empty() || requested.empty()) return nullptr;

        // A modern Sponza pack may contain many files called BaseColor.png,
        // Normal.png, etc.  Indexing by basename alone can therefore bind a
        // perfectly valid texture to the wrong material.  Keep every duplicate
        // and choose the file whose trailing directory structure best matches
        // the path written in the MTL.
        using PathList = std::vector<fs::path>;
        using FileIndex = std::unordered_map<std::string, PathList>;
        static std::unordered_map<std::string, FileIndex> indices;

        std::error_code ec;
        fs::path normalizedRoot = fs::weakly_canonical(root, ec);
        if (ec) normalizedRoot = root.lexically_normal();
        const std::string rootKey = ToLowerAscii(asset::ToUtf8(normalizedRoot));

        auto [indexIt, inserted] = indices.try_emplace(rootKey);
        if (inserted)
        {
            FileIndex& index = indexIt->second;
            fs::recursive_directory_iterator it(
                normalizedRoot,
                fs::directory_options::skip_permission_denied,
                ec);
            const fs::recursive_directory_iterator end;

            while (!ec && it != end)
            {
                if (it->is_regular_file(ec))
                {
                    const std::string key = ToLowerAscii(asset::ToUtf8(it->path().filename()));
                    index[key].push_back(it->path());
                }
                it.increment(ec);
                if (ec) ec.clear();
            }
        }

        const std::string fileKey = ToLowerAscii(asset::ToUtf8(requested.filename()));
        auto found = indexIt->second.find(fileKey);
        if (found != indexIt->second.end() && !found->second.empty())
        {
            const fs::path* best = &found->second.front();
            int bestScore = MatchingSuffixScore(requested, *best);
            for (const fs::path& candidate : found->second)
            {
                const int score = MatchingSuffixScore(requested, candidate);
                if (score > bestScore)
                {
                    best = &candidate;
                    bestScore = score;
                }
            }
            return best;
        }

        // If only the extension changed during asset conversion, try the same
        // stem in common WIC/TGA formats.  Again prefer the closest path suffix.
        static const char* kImageExts[] = {
            ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".tif", ".tiff"
        };
        const std::string requestedStem = ToLowerAscii(asset::ToUtf8(requested.stem()));
        const fs::path* best = nullptr;
        int bestScore = -1;
        for (const char* ext : kImageExts)
        {
            const std::string altKey = requestedStem + ext;
            auto alt = indexIt->second.find(altKey);
            if (alt == indexIt->second.end()) continue;
            for (const fs::path& candidate : alt->second)
            {
                const int score = MatchingSuffixScore(requested, candidate);
                if (!best || score > bestScore)
                {
                    best = &candidate;
                    bestScore = score;
                }
            }
        }
        return best;
    }

    std::string ResolveTexturePath(const fs::path& baseDir, const std::string& raw)
    {
        if (raw.empty()) return {};

        // std::filesystem handles '/' on Windows.  Replace a few exporter forms
        // that otherwise make the path look like one filename.
        std::string cleaned = raw;
        std::replace(cleaned.begin(), cleaned.end(), '/', '\\');

        const fs::path p = asset::Utf8Path(cleaned);
        const fs::path fileName = p.filename();

        std::vector<fs::path> candidates;
        if (p.is_absolute()) candidates.push_back(p);
        candidates.push_back(baseDir / p);
        candidates.push_back(baseDir / fileName);
        candidates.push_back(baseDir / L"textures" / p);
        candidates.push_back(baseDir / L"Textures" / p);
        candidates.push_back(baseDir / L"textures" / fileName);
        candidates.push_back(baseDir / L"Textures" / fileName);

        for (const auto& root : asset::SearchRoots())
        {
            candidates.push_back(root / p);
            candidates.push_back(root / fileName);
            candidates.push_back(root / L"textures" / p);
            candidates.push_back(root / L"Textures" / p);
            candidates.push_back(root / L"textures" / fileName);
            candidates.push_back(root / L"Textures" / fileName);
        }

        for (const fs::path& candidate : candidates)
            if (Exists(candidate)) return asset::ToUtf8(candidate);

        // Do not collapse to "first file with this basename": modern asset packs
        // often reuse names such as BaseColor.png in many material directories.
        if (const fs::path* found = FindBestTextureMatch(baseDir, p))
            return asset::ToUtf8(*found);

        for (const auto& root : asset::SearchRoots())
            if (const fs::path* found = FindBestTextureMatch(root, p))
                return asset::ToUtf8(*found);

        return asset::ToUtf8(baseDir / p);
    }

    bool LooksLikeNormalMap(const std::string& path)
    {
        const std::string lower = ToLowerAscii(path);
        return lower.find("ddn") != std::string::npos
            || lower.find("_normal") != std::string::npos
            || lower.find("normal") != std::string::npos
            || lower.find("norm") != std::string::npos
            || lower.find("_n.") != std::string::npos;
    }

    struct MtlEntry
    {
        std::string DiffusePath;
        std::string NormalPath;
        std::string DisplacementPath;
        SubMeshMaterial Material{};
    };

    std::string BaseMaterialName(const std::string& name)
    {
        // Blender often exports duplicate material slots as
        // "material", "material.001", "material.002", ...
        // The duplicate may lose map_Kd even though it is visually
        // the same material.  Strip only the Blender numeric suffix.
        if (name.size() > 4 && name[name.size() - 4] == '.')
        {
            const char a = name[name.size() - 3];
            const char b = name[name.size() - 2];
            const char c = name[name.size() - 1];
            if (std::isdigit(static_cast<unsigned char>(a))
                && std::isdigit(static_cast<unsigned char>(b))
                && std::isdigit(static_cast<unsigned char>(c)))
            {
                return name.substr(0, name.size() - 4);
            }
        }
        return name;
    }

    bool IsBaseColorTexture(const std::string& path)
    {
        const std::string lower = ToLowerAscii(path);
        return lower.find("basecolor") != std::string::npos
            || lower.find("albedo") != std::string::npos
            || lower.find("diffuse") != std::string::npos
            || lower.find("_diff") != std::string::npos;
    }

    void RepairBlenderDuplicateMaterials(
        std::unordered_map<std::string, MtlEntry>& materials)
    {
        struct Donor
        {
            std::string DiffusePath;
            std::string NormalPath;
            std::string DisplacementPath;
        };

        std::unordered_map<std::string, Donor> donors;

        // First pass: collect valid maps from every member of each
        // Blender duplicate-material family.
        for (const auto& [name, entry] : materials)
        {
            Donor& donor = donors[BaseMaterialName(name)];

            if (donor.DiffusePath.empty()
                && !entry.DiffusePath.empty()
                && IsBaseColorTexture(entry.DiffusePath))
            {
                donor.DiffusePath = entry.DiffusePath;
            }

            if (donor.NormalPath.empty() && !entry.NormalPath.empty())
                donor.NormalPath = entry.NormalPath;

            if (donor.DisplacementPath.empty() && !entry.DisplacementPath.empty())
                donor.DisplacementPath = entry.DisplacementPath;
        }

        // Second pass: fill only missing maps.  Explicit maps in the MTL
        // always win.
        for (auto& [name, entry] : materials)
        {
            const auto it = donors.find(BaseMaterialName(name));
            if (it == donors.end()) continue;

            const Donor& donor = it->second;

            if (entry.DiffusePath.empty() && !donor.DiffusePath.empty())
                entry.DiffusePath = donor.DiffusePath;

            if (entry.NormalPath.empty() && !donor.NormalPath.empty())
                entry.NormalPath = donor.NormalPath;

            if (entry.DisplacementPath.empty() && !donor.DisplacementPath.empty())
                entry.DisplacementPath = donor.DisplacementPath;
        }
    }

    std::unordered_map<std::string, MtlEntry> LoadMtl(const fs::path& mtlPath, const fs::path& baseDir,
                                                     DirectStorageReader* storage)
    {
        std::unordered_map<std::string, MtlEntry> result;
        std::ifstream file;
        std::istringstream memory;
        if (storage)
        {
            if (!fs::is_regular_file(mtlPath)) return result;
            memory.str(storage->Read(mtlPath));
        }
        else file.open(mtlPath);
        std::istream& f = storage ? static_cast<std::istream&>(memory) : file;
        if (!f) return result;

        std::string line, current;
        while (std::getline(f, line))
        {
            line = Trim(line);
            if (line.empty() || line[0] == '#') continue;

            std::istringstream ss(line);
            std::string cmd;
            ss >> cmd;
            cmd = ToLowerAscii(cmd);

            if (cmd == "newmtl")
            {
                std::getline(ss, current);
                current = Trim(current);
                if (!current.empty()) result[current];
            }
            else if (cmd == "kd" && !current.empty())
            {
                auto& m = result[current].Material;
                ss >> m.Kd.x >> m.Kd.y >> m.Kd.z;
            }
            else if (cmd == "ks" && !current.empty())
            {
                auto& m = result[current].Material;
                ss >> m.Ks.x >> m.Ks.y >> m.Ks.z;
            }
            else if (cmd == "ns" && !current.empty())
            {
                ss >> result[current].Material.Ns;
            }
            else if (cmd == "map_kd" && !current.empty())
            {
                // map_Kd is authoritative.  Do not reject a BaseColor file merely
                // because its name also contains "opacity"/"mask": modern packs
                // commonly store alpha together with base color.
                result[current].DiffusePath = ResolveTexturePath(baseDir, MapPath(ss));
            }
            else if (cmd == "map_ka" && !current.empty())
            {
                // Some OBJ exporters put the visible color texture in map_Ka only.
                // Use it as a fallback, but never override an explicit map_Kd.
                if (result[current].DiffusePath.empty())
                    result[current].DiffusePath = ResolveTexturePath(baseDir, MapPath(ss));
            }
            else if ((cmd == "map_bump" || cmd == "bump" || cmd == "norm" || cmd == "map_kn") && !current.empty())
            {
                result[current].NormalPath = ResolveTexturePath(baseDir, MapPath(ss));
            }
            else if ((cmd == "disp" || cmd == "map_disp") && !current.empty())
            {
                const std::string resolved = ResolveTexturePath(baseDir, MapPath(ss));
                if (LooksLikeNormalMap(resolved) && result[current].NormalPath.empty())
                    result[current].NormalPath = resolved;
                else
                    result[current].DisplacementPath = resolved;
            }
        }

        RepairBlenderDuplicateMaterials(result);
        return result;
    }

    fs::path ResolveMtlPath(const fs::path& objPath, const std::string& token)
    {
        const fs::path baseDir = objPath.parent_path();
        const fs::path fromObj = baseDir / asset::Utf8Path(token);
        if (Exists(fromObj)) return fromObj;

        // Handles Sponza.obj renamed after Blender still says "mtllib Untitled.mtl".
        const fs::path sibling = baseDir / (objPath.stem().wstring() + L".mtl");
        if (Exists(sibling)) return sibling;

        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(baseDir, ec))
            if (entry.is_regular_file(ec) && ToLowerAscii(asset::ToUtf8(entry.path().extension())) == ".mtl")
                return entry.path();
        return fromObj;
    }

    struct FaceIdx
    {
        int p = -1, t = -1, n = -1;
        bool operator==(const FaceIdx& other) const noexcept { return p == other.p && t == other.t && n == other.n; }
    };

    struct FaceIdxHash
    {
        size_t operator()(const FaceIdx& i) const noexcept
        {
            return static_cast<size_t>(i.p + 1) * 73856093u
                 ^ static_cast<size_t>(i.t + 1) * 19349663u
                 ^ static_cast<size_t>(i.n + 1) * 83492791u;
        }
    };

    int ResolveIndex(int idx, int count)
    {
        if (idx > 0) return idx - 1;
        if (idx < 0) return count + idx;
        return -1;
    }

    FaceIdx ParseFaceToken(const std::string& token, int pc, int tc, int nc)
    {
        FaceIdx result;
        const size_t s1 = token.find('/');
        if (s1 == std::string::npos)
        {
            result.p = ResolveIndex(std::stoi(token), pc);
            return result;
        }

        if (s1 > 0) result.p = ResolveIndex(std::stoi(token.substr(0, s1)), pc);
        const size_t s2 = token.find('/', s1 + 1);
        if (s2 == std::string::npos)
        {
            if (s1 + 1 < token.size()) result.t = ResolveIndex(std::stoi(token.substr(s1 + 1)), tc);
            return result;
        }
        if (s2 > s1 + 1) result.t = ResolveIndex(std::stoi(token.substr(s1 + 1, s2 - s1 - 1)), tc);
        if (s2 + 1 < token.size()) result.n = ResolveIndex(std::stoi(token.substr(s2 + 1)), nc);
        return result;
    }

    constexpr uint64_t kMeshCacheMagic = 0x32454853454D4743ull; // "CGMESH2" little-endian-ish marker
    constexpr uint32_t kMeshCacheVersion = 7;

    template<class T>
    bool ReadPod(std::istream& f, T& value)
    {
        f.read(reinterpret_cast<char*>(&value), sizeof(T));
        return static_cast<bool>(f);
    }

    template<class T>
    void WritePod(std::ofstream& f, const T& value)
    {
        f.write(reinterpret_cast<const char*>(&value), sizeof(T));
    }

    bool CacheIsCurrent(const fs::path& cachePath, const fs::path& objPath)
    {
        std::error_code ec;
        if (!Exists(cachePath)) return false;
        const auto cacheTime = fs::last_write_time(cachePath, ec);
        if (ec) return false;
        const auto objTime = fs::last_write_time(objPath, ec);
        if (ec || cacheTime < objTime) return false;

        const fs::path siblingMtl = objPath.parent_path() / (objPath.stem().wstring() + L".mtl");
        if (Exists(siblingMtl))
        {
            const auto mtlTime = fs::last_write_time(siblingMtl, ec);
            if (!ec && cacheTime < mtlTime) return false;
        }
        return true;
    }

    bool ReadString(std::istream& f, std::string& s)
    {
        uint32_t size = 0;
        if (!ReadPod(f, size) || size > (1u << 20)) return false;
        s.resize(size);
        if (size) f.read(s.data(), size);
        return static_cast<bool>(f);
    }

    void WriteString(std::ofstream& f, const std::string& s)
    {
        const uint32_t size = static_cast<uint32_t>(s.size());
        WritePod(f, size);
        if (size) f.write(s.data(), size);
    }

    bool ReadMeshCache(std::istream& f, const fs::path& objPath, MeshData& mesh, bool requireTangents)
    {
        uint64_t magic = 0;
        uint32_t version = 0;
        uint32_t cacheHasTangents = 0;
        uint64_t vertexCount = 0, indexCount = 0, subMeshCount = 0;
        uint32_t diffuseCount = 0, normalCount = 0, displacementCount = 0;
        if (!ReadPod(f, magic) || !ReadPod(f, version) || magic != kMeshCacheMagic || version != kMeshCacheVersion)
            return false;
        if (!ReadPod(f, cacheHasTangents) || (requireTangents && cacheHasTangents == 0)) return false;
        if (!ReadPod(f, vertexCount) || !ReadPod(f, indexCount) || !ReadPod(f, subMeshCount)
            || !ReadPod(f, diffuseCount) || !ReadPod(f, normalCount) || !ReadPod(f, displacementCount)
            || !ReadPod(f, mesh.BoundsMin) || !ReadPod(f, mesh.BoundsMax)) return false;

        if (vertexCount > 20000000ull || indexCount > 100000000ull || subMeshCount > 1000000ull
            || diffuseCount > 100000u || normalCount > 100000u || displacementCount > 100000u) return false;

        mesh.Vertices.resize(static_cast<size_t>(vertexCount));
        mesh.Indices.resize(static_cast<size_t>(indexCount));
        mesh.SubMeshes.resize(static_cast<size_t>(subMeshCount));
        if (vertexCount) f.read(reinterpret_cast<char*>(mesh.Vertices.data()), static_cast<std::streamsize>(vertexCount * sizeof(MeshVertex)));
        if (indexCount) f.read(reinterpret_cast<char*>(mesh.Indices.data()), static_cast<std::streamsize>(indexCount * sizeof(uint32_t)));
        if (subMeshCount) f.read(reinterpret_cast<char*>(mesh.SubMeshes.data()), static_cast<std::streamsize>(subMeshCount * sizeof(SubMesh)));
        if (!f) return false;

        auto readPaths = [&](uint32_t count, std::vector<std::string>& paths)
        {
            paths.resize(count);
            for (std::string& p : paths) if (!ReadString(f, p)) return false;
            return true;
        };
        if (!readPaths(diffuseCount, mesh.DiffusePaths) || !readPaths(normalCount, mesh.NormalPaths)
            || !readPaths(displacementCount, mesh.DisplacementPaths)) return false;

        // Cached paths can contain the previous machine/folder. Resolve them again by basename.
        const fs::path baseDir = objPath.parent_path();
        for (auto& p : mesh.DiffusePaths) if (!p.empty()) p = ResolveTexturePath(baseDir, p);
        for (auto& p : mesh.NormalPaths) if (!p.empty()) p = ResolveTexturePath(baseDir, p);
        for (auto& p : mesh.DisplacementPaths) if (!p.empty()) p = ResolveTexturePath(baseDir, p);
        return !mesh.Vertices.empty() && !mesh.Indices.empty();
    }

    bool TryLoadMeshCache(const fs::path& objPath, MeshData& mesh, bool requireTangents,
                          DirectStorageReader* storage)
    {
        fs::path cachePath = objPath;
        cachePath += L".cgcache";
        if (!CacheIsCurrent(cachePath, objPath)) return false;

        if (!storage)
        {
            std::ifstream file(cachePath, std::ios::binary);
            return ReadMeshCache(file, objPath, mesh, requireTangents);
        }

        // A missing, outdated or unreadable cache can always be rebuilt from the OBJ.
        std::string bytes;
        try
        {
            bytes = storage->Read(cachePath);
        }
        catch (const std::runtime_error&)
        {
            return false;
        }
        std::istringstream memory(bytes, std::ios::binary);
        return ReadMeshCache(memory, objPath, mesh, requireTangents);
    }

    void TryWriteMeshCache(const fs::path& objPath, const MeshData& mesh, bool hasTangents)
    {
        std::error_code ec;
        const auto fileSize = fs::file_size(objPath, ec);
        if (ec || fileSize < 32ull * 1024ull * 1024ull) return; // cache only large OBJ files

        fs::path cachePath = objPath;
        cachePath += L".cgcache";
        std::ofstream f(cachePath, std::ios::binary | std::ios::trunc);
        if (!f) return;

        WritePod(f, kMeshCacheMagic);
        WritePod(f, kMeshCacheVersion);
        const uint32_t tangentFlag = hasTangents ? 1u : 0u;
        WritePod(f, tangentFlag);
        const uint64_t vertexCount = mesh.Vertices.size();
        const uint64_t indexCount = mesh.Indices.size();
        const uint64_t subMeshCount = mesh.SubMeshes.size();
        const uint32_t diffuseCount = static_cast<uint32_t>(mesh.DiffusePaths.size());
        const uint32_t normalCount = static_cast<uint32_t>(mesh.NormalPaths.size());
        const uint32_t displacementCount = static_cast<uint32_t>(mesh.DisplacementPaths.size());
        WritePod(f, vertexCount); WritePod(f, indexCount); WritePod(f, subMeshCount);
        WritePod(f, diffuseCount); WritePod(f, normalCount); WritePod(f, displacementCount);
        WritePod(f, mesh.BoundsMin); WritePod(f, mesh.BoundsMax);
        if (vertexCount) f.write(reinterpret_cast<const char*>(mesh.Vertices.data()), static_cast<std::streamsize>(vertexCount * sizeof(MeshVertex)));
        if (indexCount) f.write(reinterpret_cast<const char*>(mesh.Indices.data()), static_cast<std::streamsize>(indexCount * sizeof(uint32_t)));
        if (subMeshCount) f.write(reinterpret_cast<const char*>(mesh.SubMeshes.data()), static_cast<std::streamsize>(subMeshCount * sizeof(SubMesh)));
        for (const auto& p : mesh.DiffusePaths) WriteString(f, p);
        for (const auto& p : mesh.NormalPaths) WriteString(f, p);
        for (const auto& p : mesh.DisplacementPaths) WriteString(f, p);
    }

    void ComputeMissingNormals(MeshData& mesh)
    {
        std::vector<XMFLOAT3> accum(mesh.Vertices.size(), {0.f, 0.f, 0.f});
        for (size_t i = 0; i + 2 < mesh.Indices.size(); i += 3)
        {
            const uint32_t ia = mesh.Indices[i], ib = mesh.Indices[i + 1], ic = mesh.Indices[i + 2];
            const XMVECTOR a = XMLoadFloat3(&mesh.Vertices[ia].Pos);
            const XMVECTOR b = XMLoadFloat3(&mesh.Vertices[ib].Pos);
            const XMVECTOR c = XMLoadFloat3(&mesh.Vertices[ic].Pos);
            XMFLOAT3 n{};
            XMStoreFloat3(&n, XMVector3Cross(b - a, c - a));
            for (uint32_t idx : {ia, ib, ic})
            {
                accum[idx].x += n.x; accum[idx].y += n.y; accum[idx].z += n.z;
            }
        }
        for (size_t i = 0; i < mesh.Vertices.size(); ++i)
        {
            XMVECTOR n = XMLoadFloat3(&mesh.Vertices[i].Normal);
            if (XMVectorGetX(XMVector3LengthSq(n)) < 1e-10f)
            {
                n = XMLoadFloat3(&accum[i]);
                if (XMVectorGetX(XMVector3LengthSq(n)) < 1e-10f) n = XMVectorSet(0.f, 1.f, 0.f, 0.f);
                XMStoreFloat3(&mesh.Vertices[i].Normal, XMVector3Normalize(n));
            }
        }
    }

    void MarkDisplacementSeams(MeshData& mesh)
    {
        // OBJ commonly duplicates a geometric vertex at UV islands or hard-normal seams.
        // If displacement is evaluated independently on both copies, the two patches can
        // move to different positions and a visible crack appears.  Keep displacement
        // exactly zero on such shared geometric seams and smoothly ramp it up inside
        // each patch through barycentric interpolation in the domain shader.
        std::map<std::tuple<float, float, float>, std::vector<size_t>> groups;

        for (size_t i = 0; i < mesh.Vertices.size(); ++i)
        {
            const auto& p = mesh.Vertices[i].Pos;
            groups[{p.x, p.y, p.z}].push_back(i);
        }

        for (const auto& [position, indices] : groups)
        {
            if (indices.size() < 2)
                continue;

            for (size_t index : indices)
                mesh.Vertices[index].DisplacementWeight = 0.f;
        }
    }

    void ComputeTangents(MeshData& mesh)
    {
        std::vector<XMFLOAT3> accum(mesh.Vertices.size(), {0.f, 0.f, 0.f});
        for (size_t i = 0; i + 2 < mesh.Indices.size(); i += 3)
        {
            const MeshVertex& v0 = mesh.Vertices[mesh.Indices[i]];
            const MeshVertex& v1 = mesh.Vertices[mesh.Indices[i + 1]];
            const MeshVertex& v2 = mesh.Vertices[mesh.Indices[i + 2]];
            const XMVECTOR e1 = XMLoadFloat3(&v1.Pos) - XMLoadFloat3(&v0.Pos);
            const XMVECTOR e2 = XMLoadFloat3(&v2.Pos) - XMLoadFloat3(&v0.Pos);
            const float du1 = v1.TexC.x - v0.TexC.x, dv1 = v1.TexC.y - v0.TexC.y;
            const float du2 = v2.TexC.x - v0.TexC.x, dv2 = v2.TexC.y - v0.TexC.y;
            const float det = du1 * dv2 - du2 * dv1;
            if (std::fabs(det) < 1e-8f) continue;
            XMFLOAT3 t{};
            XMStoreFloat3(&t, (e1 * dv2 - e2 * dv1) * (1.f / det));
            for (int j = 0; j < 3; ++j)
            {
                auto& a = accum[mesh.Indices[i + j]];
                a.x += t.x; a.y += t.y; a.z += t.z;
            }
        }
        for (size_t i = 0; i < mesh.Vertices.size(); ++i)
        {
            XMVECTOR n = XMLoadFloat3(&mesh.Vertices[i].Normal);
            XMVECTOR t = XMLoadFloat3(&accum[i]);
            t = t - n * XMVector3Dot(t, n);
            if (XMVectorGetX(XMVector3LengthSq(t)) < 1e-10f)
            {
                XMVECTOR axis = std::fabs(mesh.Vertices[i].Normal.y) < 0.9f
                    ? XMVectorSet(0.f, 1.f, 0.f, 0.f)
                    : XMVectorSet(1.f, 0.f, 0.f, 0.f);
                t = XMVector3Cross(axis, n);
            }
            XMStoreFloat3(&mesh.Vertices[i].Tangent, XMVector3Normalize(t));
        }
    }
}

bool LoadObj(const std::string& path, MeshData& out, bool computeTangents,
             DirectStorageReader* storage, bool markDisplacementSeams)
{
    const fs::path objPath = asset::Utf8Path(path);
    out = MeshData{};
    if (TryLoadMeshCache(objPath, out, computeTangents, storage))
    {
        if (markDisplacementSeams) MarkDisplacementSeams(out);
        return true;
    }

    std::ifstream file;
    std::istringstream memory;
    if (storage) memory.str(storage->Read(objPath));
    else file.open(objPath);
    std::istream& f = storage ? static_cast<std::istream&>(memory) : file;
    if (!f) return false;

    out = MeshData{};
    const fs::path baseDir = objPath.parent_path();

    std::vector<XMFLOAT3> positions;
    std::vector<XMFLOAT3> normals;
    std::vector<XMFLOAT2> texcoords;
    positions.reserve(100000);
    normals.reserve(100000);
    texcoords.reserve(100000);

    std::unordered_map<FaceIdx, uint32_t, FaceIdxHash> vertexCache;
    std::unordered_map<std::string, MtlEntry> materials;
    std::unordered_map<std::string, uint32_t> diffIdx, normIdx, dispIdx;
    out.DiffusePaths = {""};
    out.NormalPaths = {""};
    out.DisplacementPaths = {""};

    std::string currentMaterial;
    uint32_t groupStart = 0;
    bool groupOpen = false;
    bool anyMissingNormals = false;

    auto addPath = [](const std::string& p, auto& map, auto& paths) -> uint32_t {
        if (p.empty()) return 0;
        const auto [it, inserted] = map.emplace(p, static_cast<uint32_t>(paths.size()));
        if (inserted) paths.push_back(p);
        return it->second;
    };

    auto flushGroup = [&]() {
        if (!groupOpen) return;
        const uint32_t end = static_cast<uint32_t>(out.Indices.size());
        if (end <= groupStart) { groupOpen = false; return; }
        SubMesh sm{};
        sm.IndexStart = groupStart;
        sm.IndexCount = end - groupStart;
        const auto it = materials.find(currentMaterial);
        if (it != materials.end())
        {
            sm.Material = it->second.Material;
            sm.DiffuseTexIndex = addPath(it->second.DiffusePath, diffIdx, out.DiffusePaths);
            sm.NormalTexIndex = addPath(it->second.NormalPath, normIdx, out.NormalPaths);
            sm.DisplacementTexIndex = addPath(it->second.DisplacementPath, dispIdx, out.DisplacementPaths);
        }
        const std::string materialLower = ToLowerAscii(currentMaterial);
        if (materialLower.find("dirt_decal") != std::string::npos || materialLower.find("decal") != std::string::npos)
            sm.IndexCount = 0;
        out.SubMeshes.push_back(sm);
        groupOpen = false;
        groupStart = end;
    };

    auto openGroup = [&](const std::string& material) {
        flushGroup();
        currentMaterial = material;
        groupOpen = true;
        groupStart = static_cast<uint32_t>(out.Indices.size());
    };

    std::string line;
    while (std::getline(f, line))
    {
        if (line.empty() || line[0] == '#') continue;

        if (line.rfind("mtllib ", 0) == 0)
        {
            std::istringstream ss(line);
            std::string cmd, token;
            ss >> cmd;
            while (ss >> token)
            {
                const fs::path mtlPath = ResolveMtlPath(objPath, token);
                auto loaded = LoadMtl(mtlPath, mtlPath.parent_path(), storage);
                materials.insert(loaded.begin(), loaded.end());
            }
            continue;
        }

        if (line.rfind("usemtl ", 0) == 0)
        {
            std::istringstream ss(line);
            std::string cmd, material;
            ss >> cmd;
            std::getline(ss, material);
            material = Trim(material);
            if (!material.empty()) openGroup(material);
            continue;
        }

        std::istringstream ss(line);
        std::string tag;
        ss >> tag;
        if (tag == "v")
        {
            XMFLOAT3 p{}; ss >> p.x >> p.y >> p.z; positions.push_back(p);
        }
        else if (tag == "vn")
        {
            XMFLOAT3 n{}; ss >> n.x >> n.y >> n.z; normals.push_back(n);
        }
        else if (tag == "vt")
        {
            XMFLOAT2 t{}; ss >> t.x >> t.y; t.y = 1.f - t.y; texcoords.push_back(t);
        }
        else if (tag == "f")
        {
            if (!groupOpen) openGroup(currentMaterial);
            std::vector<uint32_t> face;
            std::string token;
            while (ss >> token)
            {
                const FaceIdx fi = ParseFaceToken(token, static_cast<int>(positions.size()), static_cast<int>(texcoords.size()), static_cast<int>(normals.size()));
                auto [it, inserted] = vertexCache.emplace(fi, static_cast<uint32_t>(out.Vertices.size()));
                if (inserted)
                {
                    MeshVertex v{};
                    if (fi.p >= 0 && fi.p < static_cast<int>(positions.size()))
                    {
                        v.Pos = positions[fi.p];
                        out.BoundsMin.x = std::min(out.BoundsMin.x, v.Pos.x);
                        out.BoundsMin.y = std::min(out.BoundsMin.y, v.Pos.y);
                        out.BoundsMin.z = std::min(out.BoundsMin.z, v.Pos.z);
                        out.BoundsMax.x = std::max(out.BoundsMax.x, v.Pos.x);
                        out.BoundsMax.y = std::max(out.BoundsMax.y, v.Pos.y);
                        out.BoundsMax.z = std::max(out.BoundsMax.z, v.Pos.z);
                    }
                    if (fi.t >= 0 && fi.t < static_cast<int>(texcoords.size())) v.TexC = texcoords[fi.t];
                    if (fi.n >= 0 && fi.n < static_cast<int>(normals.size())) v.Normal = normals[fi.n];
                    else anyMissingNormals = true;
                    out.Vertices.push_back(v);
                }
                face.push_back(it->second);
            }
            for (size_t i = 1; i + 1 < face.size(); ++i)
            {
                out.Indices.push_back(face[0]);
                out.Indices.push_back(face[i]);
                out.Indices.push_back(face[i + 1]);
            }
        }
    }

    flushGroup();
    if (out.Vertices.empty() || out.Indices.empty()) return false;
    if (out.SubMeshes.empty())
        out.SubMeshes.push_back({0, static_cast<uint32_t>(out.Indices.size()), 0, 0, 0, {}});

    if (anyMissingNormals) ComputeMissingNormals(out);
    if (computeTangents) ComputeTangents(out);
    if (markDisplacementSeams) MarkDisplacementSeams(out);
    TryWriteMeshCache(objPath, out, computeTangents);
    return true;
}
