// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <windows.h>
#include <array>
#include <cstddef>
#include <optional>
#include <set>
#include <span>

namespace bettermule::desktop {

struct StackGrid {
    static constexpr unsigned columns = 6, rows = 5, capacity = columns * rows;
    RECT bounds{};

    RECT cell(unsigned slot) const
    {
        const auto x = static_cast<LONG>(slot % columns), y = static_cast<LONG>(slot / columns);
        const auto w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
        return {bounds.left + x * w / static_cast<LONG>(columns), bounds.top + y * h / static_cast<LONG>(rows),
                bounds.left + (x + 1) * w / static_cast<LONG>(columns),
                bounds.top + (y + 1) * h / static_cast<LONG>(rows)};
    }

    static std::size_t pages(std::size_t count) { return count ? 1 + (count - 1) / capacity : 1; }
};

struct ItemPress {
    POINT start;
    std::size_t sourceIndex;
    bool dragging = false;

    bool moved(POINT point, int dx, int dy)
    {
        if (dx < 1) dx = 1;
        if (dy < 1) dy = 1;
        if (point.x <= start.x - dx || point.x >= start.x + dx ||
            point.y <= start.y - dy || point.y >= start.y + dy) dragging = true;
        return dragging;
    }
};

// Keep the Cube in place during bulk selection, even when it is an eligible individual item.
template<typename Tile>
bool canMarkStoredItem(const Tile& tile, std::optional<unsigned> grid)
{
    return tile.depositable && !tile.marked && tile.code != L"box" && (!grid || tile.grid == *grid);
}

template<typename Tiles>
std::size_t markStoredItems(Tiles& tiles, std::optional<unsigned> grid)
{
    std::size_t added = 0;
    for (auto& tile : tiles) {
        if (!canMarkStoredItem(tile, grid)) continue;
        tile.marked = true;
        ++added;
    }
    return added;
}

enum class ArchiveMarkAction { select, clear, invert };

struct ArchiveMarkChanges {
    std::size_t added = 0, removed = 0;
};

template<typename Rows>
ArchiveMarkChanges setArchiveResultMarks(std::set<std::size_t>& marks, const Rows& rows,
                                         std::span<const std::size_t> results, ArchiveMarkAction action)
{
    ArchiveMarkChanges changed;
    for (const auto index : results) {
        const auto id = rows[index].id;
        const auto removed = action == ArchiveMarkAction::select ? 0 : marks.erase(id);
        changed.removed += removed;
        if (action != ArchiveMarkAction::clear && !removed) changed.added += marks.insert(id).second;
    }
    return changed;
}

} // namespace bettermule::desktop
