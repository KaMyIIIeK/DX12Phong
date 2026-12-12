#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

class DirectStorageReader
{
public:
    DirectStorageReader();
    ~DirectStorageReader();
    DirectStorageReader(const DirectStorageReader&) = delete;
    DirectStorageReader& operator=(const DirectStorageReader&) = delete;

    std::string Read(const std::filesystem::path& path);
    uint32_t FileCount() const { return m_files; }
    uint64_t ByteCount() const { return m_bytes; }

private:
    struct Runtime;
    std::unique_ptr<Runtime> m_runtime;
    uint32_t m_files = 0;
    uint64_t m_bytes = 0;
};
