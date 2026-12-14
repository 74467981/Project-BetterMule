// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <windows.h>

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include "desktop_game_data.hpp"
#include "transfer.hpp"

namespace bettermule::desktop {

enum class StoragePanel { inventory, stash, cube, shared };
struct ItemVisual;

class StorageArtwork {
public:
    void load(const std::filesystem::path& directory, const std::filesystem::path& installation, bool loadPanels = true);
    void cachePage(std::span<const ItemVisual> items);
    void cacheItem(const ItemVisual& item);
    bool drawBackground(HDC target, StoragePanel panel, RECT bounds) const;
    bool drawItem(HDC target, const std::wstring& code, RECT bounds) const;
    void drawPlacement(const DRAWITEMSTRUCT& brushTarget, const WithdrawalPreview& preview, HFONT font, int dpi,
                       std::span<const std::wstring> artworkKeys = {}) const;

private:
    struct BitmapDeleter {
        void operator()(HBITMAP bitmap) const { DeleteObject(bitmap); }
    };
    struct Image {
        std::unique_ptr<std::remove_pointer_t<HBITMAP>, BitmapDeleter> bitmap;
        int width = 0;
        int height = 0;
        bool draw(HDC target, RECT bounds, bool fit) const;
    };
    static Image read(const std::filesystem::path& file, unsigned maxSize);
    static Image fromSprite(std::string_view bytes, RECT crop = {});

    std::filesystem::path directory_;
    std::filesystem::path preferredInstallation_;
    bool panelsLoaded_ = false;
    std::unique_ptr<GameArchive> archive_;
    std::array<Image, 4> panels_;
    std::map<std::wstring, Image> items_;
    std::unordered_map<std::string, std::string> gameSprites_, uniqueSprites_, setSprites_;
};

} // namespace bettermule::desktop
