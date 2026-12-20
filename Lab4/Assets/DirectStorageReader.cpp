#include "DirectStorageReader.h"
#include "AssetPath.h"
#include "Dx12Helpers.h"

#include <algorithm>
#include <stdexcept>

#if defined(CG_HAS_DIRECTSTORAGE)
#include <dstorage.h>
#endif

struct DirectStorageReader::Runtime
{
#if defined(CG_HAS_DIRECTSTORAGE)
    HMODULE library = nullptr;
    HANDLE completed = nullptr;
    Microsoft::WRL::ComPtr<IDStorageFactory> factory;
    Microsoft::WRL::ComPtr<IDStorageQueue1> queue;
    Microsoft::WRL::ComPtr<IDStorageStatusArray> status;

    ~Runtime()
    {
        status.Reset();
        queue.Reset();
        factory.Reset();
        if (completed) CloseHandle(completed);
        if (library) FreeLibrary(library);
    }
#endif
};

DirectStorageReader::DirectStorageReader() : m_runtime(std::make_unique<Runtime>())
{
#if defined(CG_HAS_DIRECTSTORAGE)
    auto& runtime = *m_runtime;
    const auto path = asset::ExecutableDirectory() / L"dstorage.dll";
    runtime.library = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!runtime.library) throw std::runtime_error("Не удалось загрузить библиотеки DirectStorage");
    const auto getFactory = reinterpret_cast<decltype(&DStorageGetFactory)>(
        GetProcAddress(runtime.library, "DStorageGetFactory"));
    if (!getFactory) throw std::runtime_error("В DirectStorage нет DStorageGetFactory");
    dx12::ThrowIfFailed(getFactory(IID_PPV_ARGS(&runtime.factory)), "DirectStorage factory");

    DSTORAGE_QUEUE_DESC desc{};
    desc.SourceType = DSTORAGE_REQUEST_SOURCE_FILE;
    desc.Capacity = 512;
    desc.Priority = DSTORAGE_PRIORITY_NORMAL;
    desc.Name = "Mesh demo asset reads";
    dx12::ThrowIfFailed(runtime.factory->CreateQueue(&desc, IID_PPV_ARGS(&runtime.queue)), "DirectStorage queue");
    dx12::ThrowIfFailed(runtime.factory->CreateStatusArray(1, "Asset read result",
        IID_PPV_ARGS(&runtime.status)), "DirectStorage status array");
    runtime.completed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!runtime.completed) throw std::runtime_error("Не удалось создать событие DirectStorage");
#else
    throw std::runtime_error("Сборка без Microsoft DirectStorage SDK");
#endif
}

DirectStorageReader::~DirectStorageReader() = default;

std::string DirectStorageReader::Read(const std::filesystem::path& path)
{
#if defined(CG_HAS_DIRECTSTORAGE)
    auto& runtime = *m_runtime;
    Microsoft::WRL::ComPtr<IDStorageFile> file;
    dx12::ThrowIfFailed(runtime.factory->OpenFile(path.c_str(), IID_PPV_ARGS(&file)), asset::ToUtf8(path).c_str());
    BY_HANDLE_FILE_INFORMATION info{};
    dx12::ThrowIfFailed(file->GetFileInformation(&info), "DirectStorage file size");
    if (info.nFileSizeHigh) throw std::runtime_error("Слишком большой файл модели или текстуры");
    const uint32_t size = info.nFileSizeLow;
    std::string bytes(size, '\0');
    if (!size) return bytes;

    // Keep requests small enough for the default DirectStorage staging buffer.
    constexpr uint32_t chunkSize = 16u * 1024u * 1024u;
    for (uint32_t offset = 0; offset < size;)
    {
        const uint32_t count = std::min(chunkSize, size - offset);
        DSTORAGE_REQUEST request{};
        request.Options.SourceType = DSTORAGE_REQUEST_SOURCE_FILE;
        request.Options.DestinationType = DSTORAGE_REQUEST_DESTINATION_MEMORY;
        request.Source.File = {file.Get(), offset, count};
        request.Destination.Memory = {bytes.data() + offset, count};
        request.UncompressedSize = count;
        runtime.queue->EnqueueRequest(&request);
        offset += count;
    }
    runtime.queue->EnqueueStatus(runtime.status.Get(), 0);
    runtime.queue->EnqueueSetEvent(runtime.completed);
    runtime.queue->Submit();
    if (WaitForSingleObject(runtime.completed, INFINITE) != WAIT_OBJECT_0)
        throw std::runtime_error("Не удалось дождаться чтения DirectStorage");
    dx12::ThrowIfFailed(runtime.status->GetHResult(0), asset::ToUtf8(path).c_str());
    ++m_files;
    m_bytes += size;
    return bytes;
#else
    throw std::runtime_error("Сборка без Microsoft DirectStorage SDK");
#endif
}
