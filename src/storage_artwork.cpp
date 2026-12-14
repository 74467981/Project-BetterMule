// SPDX-License-Identifier: GPL-3.0-or-later

#define NOMINMAX
#include "desktop_ui.hpp"
#include "storage_artwork.hpp"

#include "item_view.hpp"
#include <wincodec.h>

#include <algorithm>
#include <set>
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

std::unordered_map<std::string, std::string> gameSpriteIndex(const GameArchive& archive, const char* file,
                                                              bool named = false)
{
    constexpr auto base = R"(
        SELECT item.key, item.value ->> '$.asset'
        FROM json_each(?1) AS entry, json_each(entry.value) AS item
        WHERE item.type = 'object'
    )";
    constexpr auto special = R"(
        SELECT item.key, item.value ->> '$.normal'
        FROM json_each(?1) AS entry, json_each(entry.value) AS item
        WHERE item.type = 'object'
          AND item.value ->> '$.normal' = item.value ->> '$.uber'
          AND item.value ->> '$.normal' = item.value ->> '$.ultra'
    )";
    auto paths = readJsonPairs(archive.read(file, 1024 * 1024), named ? special : base);
    constexpr std::string_view valid = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-/";
    std::erase_if(paths, [&](const auto& entry) {
        return entry.second.size() > 128 || entry.second.find_first_not_of(valid) != std::string::npos;
    });
    for (auto& [key, path] : paths) std::ranges::replace(path, '/', '\\');
    return paths;
}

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

StorageArtwork::Image StorageArtwork::fromSprite(std::string_view bytes, RECT crop)
{
    // D2R's single-frame uncompressed SpA1 format stores straight RGBA pixels.
    constexpr unsigned headerSize = 40;
    if (bytes.size() < headerSize || !bytes.starts_with("SpA1")) return {};
    const auto word = [&](unsigned offset, unsigned size) {
        std::uint32_t value = 0;
        for (unsigned index = 0; index < size; ++index) {
            value |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + index])) << (8 * index);
        }
        return value;
    };
    const auto width = word(8, 4);
    const auto height = word(12, 4);
    if (word(4, 2) != 31 || word(20, 4) != 1 || word(36, 4) != 4 ||
        width == 0 || height == 0 || width > 2048 || height > 2048 ||
        word(6, 2) != width || word(32, 4) != width * height * 4 ||
        bytes.size() < headerSize + width * height * 4) return {};
    if (IsRectEmpty(&crop)) crop = {0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    if (crop.left < 0 || crop.top < 0 || crop.right > static_cast<LONG>(width) ||
        crop.bottom > static_cast<LONG>(height)) return {};

    Image image;
    image.width = crop.right - crop.left;
    image.height = crop.bottom - crop.top;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = image.width;
    info.bmiHeader.biHeight = -image.height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* buffer = nullptr;
    image.bitmap.reset(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &buffer, nullptr, 0));
    if (!image.bitmap) return {};
    const auto* source = reinterpret_cast<const unsigned char*>(bytes.data()) + headerSize;
    auto* out = static_cast<unsigned char*>(buffer);
    for (LONG y = crop.top; y < crop.bottom; ++y) {
        const auto* pixel = source + (y * width + crop.left) * 4;
        for (LONG x = crop.left; x < crop.right; ++x, pixel += 4, out += 4) {
            const auto alpha = pixel[3];
            out[0] = static_cast<unsigned char>((pixel[2] * alpha + 127) / 255);
            out[1] = static_cast<unsigned char>((pixel[1] * alpha + 127) / 255);
            out[2] = static_cast<unsigned char>((pixel[0] * alpha + 127) / 255);
            out[3] = alpha;
        }
    }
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

void StorageArtwork::load(const std::filesystem::path& directory, const std::filesystem::path& preferredInstallation,
                          bool loadPanels)
{
    constexpr std::array names{L"inventory.png", L"stash.png", L"cube.png", L"shared-stash.png"};
    std::array<Image, names.size()> panels;
    std::unique_ptr<GameArchive> archive;
    std::unordered_map<std::string, std::string> sprites, uniques, sets;
    if (!directory.empty()) {
        if (!std::filesystem::is_directory(directory)) throw std::runtime_error("Choose an existing artwork folder");
        for (std::size_t index = 0; loadPanels && index < names.size(); ++index) {
            panels[index] = read(directory / names[index], 2048);
        }
    } else {
        if (directory_.empty() && preferredInstallation_ == preferredInstallation && panelsLoaded_ == loadPanels && archive_)
            return;
        const auto tryInstallation = [&](const std::filesystem::path& installation) {
            try {
                auto candidate = std::make_unique<GameArchive>(installation);
                auto index = gameSpriteIndex(*candidate, "hd\\items\\items.json");
                if (index.empty()) {
                    if (!archive) archive = std::move(candidate);
                    return false;
                }
                sprites = std::move(index);
                archive = std::move(candidate);
                return true;
            } catch (const std::runtime_error&) {
                return false;
            }
        };
        if (preferredInstallation.empty() || !tryInstallation(preferredInstallation)) {
            for (const auto& installation : gameArtworkLocations()) {
                if (installation != preferredInstallation && tryInstallation(installation)) break;
            }
        }
        if (archive) {
            uniques = gameSpriteIndex(*archive, "hd\\items\\uniques.json", true);
            sets = gameSpriteIndex(*archive, "hd\\items\\sets.json", true);
        }
        if (archive && loadPanels) {
            constexpr std::array paths{
                "hd\\global\\ui\\panel\\inventory\\background.sprite",
                "hd\\global\\ui\\panel\\stash\\stashpanel_bg_personal.sprite",
                "hd\\global\\ui\\panel\\horadric_cube\\horadriccube_bg.sprite",
                "hd\\global\\ui\\panel\\stash\\stashpanel_bg_shared.sprite",
            };
            // The PC layouts use 98-pixel cells in these four 1162 × 1507 panels.
            constexpr std::array<RECT, 4> grids{
                RECT{93, 897, 1073, 1289}, RECT{89, 219, 1069, 1199},
                RECT{431, 534, 725, 926}, RECT{89, 219, 1069, 1199},
            };
            for (std::size_t index = 0; index < paths.size(); ++index) {
                const auto bytes = archive->read(paths[index], 8 * 1024 * 1024);
                panels[index] = fromSprite(bytes, grids[index]);
            }
            if (!panels[static_cast<std::size_t>(StoragePanel::stash)].bitmap) {
                // Pre-Warlock D2R uses one background for both stashes and a different grid origin.
                const auto bytes = archive->read("hd\\global\\ui\\panel\\stash\\stashpanel_bg.sprite", 8 * 1024 * 1024);
                panels[static_cast<std::size_t>(StoragePanel::stash)] = fromSprite(bytes, {91, 235, 1071, 1215});
            }
        }
    }
    directory_ = directory;
    preferredInstallation_ = preferredInstallation;
    panelsLoaded_ = loadPanels;
    archive_ = std::move(archive);
    gameSprites_ = std::move(sprites);
    uniqueSprites_ = std::move(uniques);
    setSprites_ = std::move(sets);
    panels_ = std::move(panels);
    items_.clear();
}

void StorageArtwork::cachePage(std::span<const ItemVisual> items)
{
    // Keep sprites that survive a filter change, but bound the cache to one visible page.
    std::set<std::wstring_view> visible;
    for (const auto& item : items) visible.insert(item.artworkKey);
    std::erase_if(items_, [&](const auto& entry) { return !visible.contains(entry.first); });
    for (const auto& item : items) {
        if (!item.artworkKey.empty()) cacheItem(item);
    }
}

void StorageArtwork::cacheItem(const ItemVisual& item)
{
    const auto& key = item.artworkKey;
    const auto& code = item.code;
    const auto& sprite = item.sprite;
    const auto variant = item.variant;
    if ((!archive_ && directory_.empty()) || items_.contains(key)) return;
    if (archive_) {
        const auto readAsset = [&](const std::string& path, std::optional<unsigned> variation) {
            for (const auto group : {"armor", "weapon", "misc"}) {
                const auto name = std::string{"hd\\global\\ui\\items\\"} + group + "\\" + path;
                if (variation) {
                    auto image = fromSprite(archive_->read(name + std::to_string(*variation + 1) + ".sprite", 2 * 1024 * 1024));
                    if (image.bitmap) return image;
                }
                auto image = fromSprite(archive_->read(name + ".sprite", 2 * 1024 * 1024));
                if (image.bitmap) return image;
            }
            return Image{};
        };
        const auto base = gameSprites_.find(utf8(code));
        const auto& named = item.quality == 5 ? setSprites_ : uniqueSprites_;
        const auto special = named.find(item.namedArtKey);
        Image image;
        if (special != named.end() && (base == gameSprites_.end() || special->second != base->second)) {
            image = readAsset(special->second, std::nullopt);
        }
        if (!image.bitmap && base != gameSprites_.end()) image = readAsset(base->second, variant);
        items_.emplace(key, std::move(image));
        return;
    }
    const auto readSprite = [this](const std::wstring& name) -> Image {
        if (name.empty() || name.size() > 64 || !std::ranges::all_of(name, [](wchar_t ch) {
            return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                   (ch >= L'0' && ch <= L'9') || ch == L'_' || ch == L'-';
        })) return {};
        return read(directory_ / L"items" / (name + L".png"), 512);
    };
    auto image = variant ? readSprite(code + std::to_wstring(*variant + 1)) : Image{};
    if (!image.bitmap) image = readSprite(code);
    if (!image.bitmap && sprite != code) image = readSprite(sprite);
    items_.emplace(key, std::move(image));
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

void StorageArtwork::drawPlacement(const DRAWITEMSTRUCT& brushTarget, const WithdrawalPreview& preview,
                                   HFONT font, int dpi, std::span<const std::wstring> artworkKeys) const
{
    const auto dc = brushTarget.hDC;
    const auto stock = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    const auto fill = [&](RECT rect, COLORREF color) {
        SetDCBrushColor(dc, color);
        FillRect(dc, &rect, stock);
    };
    fill(brushTarget.rcItem, RGB(18, 24, 33));
    const auto scaled = [dpi](int value) { return MulDiv(value, dpi, 96); };
    if (!preview.stacks.empty()) {
        const int width = brushTarget.rcItem.right, height = brushTarget.rcItem.bottom;
        int side = scaled(80);
        const int count = static_cast<int>(preview.stacks.size());
        while (side > 1 && (width / side) * (height / side) < count) --side;
        const int columns = std::max(1, width / side);
        SetBkMode(dc, TRANSPARENT);
        const auto old = SelectObject(dc, font);
        for (int i = 0; i < count; ++i) {
            const auto& stack = preview.stacks[i];
            const int x = (i % columns) * side, y = (i / columns) * side;
            fill({x + 1, y + 1, x + side - 1, y + side - 1}, RGB(37, 55, 75));
            const auto code = wide(stack.code);
            RECT icon{x + 3, y + 3, x + side - 3, y + side - scaled(23)};
            if (side >= scaled(46) && !drawItem(dc, code, icon)) {
                SetTextColor(dc, RGB(225, 233, 244));
                DrawTextW(dc, code.c_str(), -1, &icon, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            RECT value{x, side >= scaled(46) ? icon.bottom : y, x + side, y + side};
            SetTextColor(dc, RGB(149, 225, 219));
            const auto total = std::to_wstring(stack.before + stack.added);
            DrawTextW(dc, total.c_str(), -1, &value, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SelectObject(dc, old);
        return;
    }
    if (!preview.columns || !preview.rows) return;
    const auto size = std::max<LONG>(1, std::min({
        (brushTarget.rcItem.right - 4) / static_cast<LONG>(preview.columns),
        (brushTarget.rcItem.bottom - 4) / static_cast<LONG>(preview.rows), static_cast<LONG>(scaled(32))}));
    for (unsigned y = 0; y < preview.rows; ++y) {
        for (unsigned x = 0; x < preview.columns; ++x) {
            const LONG left = 2 + size * x, top = 2 + size * y;
            fill({left, top, left + size - 1, top + size - 1},
                preview.occupied[y] & (1u << x) ? RGB(97, 108, 121) : RGB(43, 53, 65));
        }
    }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(242, 247, 254));
    const auto previous = SelectObject(dc, font);
    for (std::size_t index = 0; index < preview.incoming.size(); ++index) {
        const auto& item = preview.incoming[index];
        RECT rect{2 + size * static_cast<LONG>(item.x), 2 + size * static_cast<LONG>(item.y),
            1 + size * static_cast<LONG>(item.x + item.width), 1 + size * static_cast<LONG>(item.y + item.height)};
        fill(rect, RGB(52, 103, 166));
        const auto code = wide(item.code);
        const auto& key = index < artworkKeys.size() ? artworkKeys[index] : code;
        if (!drawItem(dc, key, rect)) {
            DrawTextW(dc, code.c_str(), -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
    }
    SelectObject(dc, previous);
}

} // namespace bettermule::desktop
