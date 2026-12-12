#include "ImageLoader.h"
#include "AssetPath.h"
#include "DirectStorageReader.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <wincodec.h>
#include <objbase.h>
#include <wrl.h>

using Microsoft::WRL::ComPtr;

namespace
{
    bool LoadTga(std::istream& f, Image& out)
    {
        if (!f) return false;

        uint8_t hdr[18]{};
        f.read(reinterpret_cast<char*>(hdr), 18);
        if (!f) return false;

        const uint8_t idLen = hdr[0];
        const uint8_t cmType = hdr[1];
        const uint8_t imgType = hdr[2];
        const uint16_t w = hdr[12] | (hdr[13] << 8);
        const uint16_t h = hdr[14] | (hdr[15] << 8);
        const uint8_t bpp = hdr[16];
        const uint8_t desc = hdr[17];

        if (cmType || !w || !h) return false;
        if (bpp != 24 && bpp != 32) return false;
        if (imgType != 2 && imgType != 10) return false;
        if (idLen) f.seekg(idLen, std::ios::cur);

        const uint32_t bytesPerPixel = bpp / 8u;
        const uint32_t pixelCount = static_cast<uint32_t>(w) * h;
        out.Width = w;
        out.Height = h;
        out.BGRA.assign(static_cast<size_t>(pixelCount) * 4u, 255u);

        auto write = [&](uint32_t i, const uint8_t* p) {
            uint8_t* dst = out.BGRA.data() + static_cast<size_t>(i) * 4u;
            dst[0] = p[0]; dst[1] = p[1]; dst[2] = p[2];
            dst[3] = (bytesPerPixel == 4) ? p[3] : 255u;
        };

        std::vector<uint8_t> tmp(bytesPerPixel);
        if (imgType == 2)
        {
            std::vector<uint8_t> raw(static_cast<size_t>(pixelCount) * bytesPerPixel);
            f.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
            if (!f) return false;
            for (uint32_t i = 0; i < pixelCount; ++i)
                write(i, &raw[static_cast<size_t>(i) * bytesPerPixel]);
        }
        else
        {
            for (uint32_t i = 0; i < pixelCount;)
            {
                uint8_t packet = 0;
                f.read(reinterpret_cast<char*>(&packet), 1);
                if (!f) return false;
                const uint32_t count = (packet & 0x7Fu) + 1u;
                if (packet & 0x80u)
                {
                    f.read(reinterpret_cast<char*>(tmp.data()), bytesPerPixel);
                    if (!f) return false;
                    for (uint32_t k = 0; k < count && i < pixelCount; ++k, ++i) write(i, tmp.data());
                }
                else
                {
                    for (uint32_t k = 0; k < count && i < pixelCount; ++k, ++i)
                    {
                        f.read(reinterpret_cast<char*>(tmp.data()), bytesPerPixel);
                        if (!f) return false;
                        write(i, tmp.data());
                    }
                }
            }
        }

        if (!(desc & 0x20u))
        {
            const uint32_t rowBytes = static_cast<uint32_t>(w) * 4u;
            std::vector<uint8_t> row(rowBytes);
            for (uint32_t y = 0; y < static_cast<uint32_t>(h) / 2u; ++y)
            {
                uint8_t* top = out.BGRA.data() + static_cast<size_t>(y) * rowBytes;
                uint8_t* bottom = out.BGRA.data() + static_cast<size_t>(h - 1 - y) * rowBytes;
                std::memcpy(row.data(), top, rowBytes);
                std::memcpy(top, bottom, rowBytes);
                std::memcpy(bottom, row.data(), rowBytes);
            }
        }
        return true;
    }

    bool LoadWic(const std::string& path, Image& out, std::string* bytes)
    {
        const HRESULT initResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        (void)initResult;

        ComPtr<IWICImagingFactory> factory;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
                return false;

        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICStream> stream;
        if (bytes)
        {
            if (bytes->empty() || FAILED(factory->CreateStream(&stream)) ||
                FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(bytes->data()),
                    static_cast<DWORD>(bytes->size()))) ||
                FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr,
                    WICDecodeMetadataCacheOnDemand, &decoder))) return false;
        }
        else if (FAILED(factory->CreateDecoderFromFilename(ToWide(path).c_str(), nullptr, GENERIC_READ,
                    WICDecodeMetadataCacheOnDemand, &decoder))) return false;

        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, &frame))) return false;

        UINT w = 0, h = 0;
        frame->GetSize(&w, &h);
        if (!w || !h) return false;

        ComPtr<IWICFormatConverter> converter;
        if (FAILED(factory->CreateFormatConverter(&converter))) return false;
        if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
                WICBitmapDitherTypeNone, nullptr, 0.f, WICBitmapPaletteTypeCustom))) return false;

        out.Width = w;
        out.Height = h;
        out.BGRA.resize(static_cast<size_t>(w) * h * 4u);
        return SUCCEEDED(converter->CopyPixels(nullptr, w * 4u, static_cast<UINT>(out.BGRA.size()), out.BGRA.data()));
    }
}

bool LoadImage(const std::string& path, Image& out, DirectStorageReader* storage)
{
    if (path.size() < 4) return false;
    std::string ext = asset::ToUtf8(asset::Utf8Path(path).extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
    std::string bytes;
    if (storage)
    {
        if (!std::filesystem::is_regular_file(asset::Utf8Path(path))) return false;
        bytes = storage->Read(asset::Utf8Path(path));
    }
    if (ext == ".tga")
    {
        if (storage)
        {
            std::istringstream memory(bytes, std::ios::binary);
            if (LoadTga(memory, out)) return true;
        }
        else
        {
            std::ifstream file(asset::Utf8Path(path), std::ios::binary);
            if (LoadTga(file, out)) return true;
        }
    }
    return LoadWic(path, out, storage ? &bytes : nullptr);
}
