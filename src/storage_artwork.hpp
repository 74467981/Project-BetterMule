// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <windows.h>

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include "desktop_game_data.hpp"

namespace bettermule::desktop {

enum class StoragePanel { inventory, stash, cube, shared };

class StorageArtwork {
public:
    void load(const std::filesystem::path& directory, const std::filesystem::path& installation, bool loadPanels = true);
    void clearItems() { items_.clear(); }
    void cacheItem(const std::wstring& key, const std::wstring& code, const std::wstring& sprite,
                   std::optional<unsigned> variant);
    bool drawBackground(HDC target, StoragePanel panel, RECT bounds) const;
    bool drawItem(HDC target, const std::wstring& code, RECT bounds) const;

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
    std::filesystem::path installation_;
    std::unique_ptr<GameArchive> archive_;
    std::array<Image, 4> panels_;
    std::map<std::wstring, Image> items_;
    std::map<std::string, std::string> gameSprites_;
};

} // namespace bettermule::desktop
