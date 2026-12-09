// SPDX-License-Identifier: GPL-3.0-or-later

#define NOMINMAX
#include "storage_artwork.hpp"

#include <wincodec.h>

#include <algorithm>
#include <stdexcept>

namespace bettermule::desktop {
namespace {

template<typename T>
struct ComRelease {
    void operator()(T* object) const { object->Release(); }
};

struct ComScope {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~ComScope() { if (SUCCEEDED(result)) CoUninitialize(); }
};

} // namespace

StorageArtwork::Image StorageArtwork::read(const std::filesystem::path& file, unsigned maxSize)
{
    if (!std::filesystem::exists(file)) return {};
    const ComScope com;
    if (FAILED(com.result) && com.result != RPC_E_CHANGED_MODE) {
        throw std::runtime_error("Cannot initialize the Windows image decoder");
    }

    IWICImagingFactory* rawFactory = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, reinterpret_cast<void**>(&rawFactory)))) {
        throw std::runtime_error("Cannot create the Windows image decoder");
    }
    std::unique_ptr<IWICImagingFactory, ComRelease<IWICImagingFactory>> factory(rawFactory);
    IWICBitmapDecoder* rawDecoder = nullptr;
    if (FAILED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ,
                                                   WICDecodeMetadataCacheOnDemand, &rawDecoder))) return {};
    std::unique_ptr<IWICBitmapDecoder, ComRelease<IWICBitmapDecoder>> decoder(rawDecoder);
    IWICBitmapFrameDecode* rawFrame = nullptr;
    if (FAILED(decoder->GetFrame(0, &rawFrame))) return {};
    std::unique_ptr<IWICBitmapFrameDecode, ComRelease<IWICBitmapFrameDecode>> frame(rawFrame);
    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0 ||
        width > maxSize || height > maxSize) return {};

    IWICFormatConverter* rawConverter = nullptr;
    if (FAILED(factory->CreateFormatConverter(&rawConverter))) return {};
    std::unique_ptr<IWICFormatConverter, ComRelease<IWICFormatConverter>> converter(rawConverter);
    if (FAILED(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                      nullptr, 0, WICBitmapPaletteTypeCustom))) return {};

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -static_cast<LONG>(height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    Image image;
    image.bitmap.reset(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0));
    if (!image.bitmap || FAILED(converter->CopyPixels(nullptr, width * 4, width * height * 4,
                                                      static_cast<BYTE*>(pixels)))) return {};
    image.width = static_cast<int>(width);
    image.height = static_cast<int>(height);
    return image;
}

bool StorageArtwork::Image::draw(HDC target, RECT bounds, bool fit) const
{
    if (!bitmap || bounds.right <= bounds.left || bounds.bottom <= bounds.top) return false;
    int targetWidth = bounds.right - bounds.left;
    int targetHeight = bounds.bottom - bounds.top;
    if (fit) {
        const auto scale = std::min(static_cast<double>(targetWidth) / width,
                                    static_cast<double>(targetHeight) / height);
        const int scaledWidth = std::max(1, static_cast<int>(width * scale));
        const int scaledHeight = std::max(1, static_cast<int>(height * scale));
        bounds.left += (targetWidth - scaledWidth) / 2;
        bounds.top += (targetHeight - scaledHeight) / 2;
        targetWidth = scaledWidth;
        targetHeight = scaledHeight;
    }
    const auto source = CreateCompatibleDC(target);
    if (!source) return false;
    const auto previous = SelectObject(source, bitmap.get());
    const auto drawn = AlphaBlend(target, bounds.left, bounds.top, targetWidth, targetHeight,
                                  source, 0, 0, width, height, {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
    SelectObject(source, previous);
    DeleteDC(source);
    return drawn != FALSE;
}

void StorageArtwork::load(const std::filesystem::path& directory)
{
    constexpr std::array names{L"inventory.png", L"stash.png", L"cube.png", L"shared-stash.png"};
    std::array<Image, names.size()> panels;
    if (!directory.empty()) {
        if (!std::filesystem::is_directory(directory)) throw std::runtime_error("Choose an existing artwork folder");
        for (std::size_t index = 0; index < names.size(); ++index) {
            panels[index] = read(directory / names[index], 2048);
        }
    }
    directory_ = directory;
    panels_ = std::move(panels);
    items_.clear();
}

void StorageArtwork::cacheItem(const std::wstring& code, const std::wstring& sprite)
{
    if (directory_.empty() || items_.contains(code)) return;
    const auto readSprite = [this](const std::wstring& name) -> Image {
        if (name.empty() || name.size() > 64 || !std::ranges::all_of(name, [](wchar_t ch) {
            return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                   (ch >= L'0' && ch <= L'9') || ch == L'_' || ch == L'-';
        })) return {};
        return read(directory_ / L"items" / (name + L".png"), 512);
    };
    auto image = readSprite(code);
    if (!image.bitmap && sprite != code) image = readSprite(sprite);
    items_.emplace(code, std::move(image));
}

bool StorageArtwork::drawBackground(HDC target, StoragePanel panel, RECT bounds) const
{
    if (panels_[static_cast<std::size_t>(panel)].draw(target, bounds, false)) return true;
    return panel == StoragePanel::shared && panels_[static_cast<std::size_t>(StoragePanel::stash)].draw(target, bounds, false);
}

bool StorageArtwork::drawItem(HDC target, const std::wstring& code, RECT bounds) const
{
    const auto image = items_.find(code);
    return image != items_.end() && image->second.draw(target, bounds, true);
}

} // namespace bettermule::desktop
