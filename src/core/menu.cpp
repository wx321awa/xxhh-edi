// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "edi/core/internal/runtime.h"

#include <algorithm>
#include <utility>

namespace edi {

void MenuEntryRegistry::add(MenuEntry entry)
{
    for (MenuEntry &existing : entries_) {
        if (existing.id == entry.id) {
            existing = std::move(entry);
            return;
        }
    }
    entries_.push_back(std::move(entry));
}

void MenuEntryRegistry::remove(std::string_view id)
{
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [&](const MenuEntry &entry) { return entry.id == id; }),
                   entries_.end());
}

std::vector<MenuEntry> MenuEntryRegistry::visible_entries(const MenuContext &context)
{
    std::vector<MenuEntry> visible;
    for (const MenuEntry &entry : entries_) {
        if (!entry.permission.empty() &&
            !context.permissions.has(context.player.uuid, entry.permission)) {
            continue;
        }
        if (entry.visible && !entry.visible(context)) {
            continue;
        }
        visible.push_back(entry);
    }
    std::stable_sort(visible.begin(), visible.end(), [](const MenuEntry &a, const MenuEntry &b) {
        if (a.order != b.order) {
            return a.order < b.order;
        }
        return a.id < b.id;
    });
    return visible;
}

void MenuEntryRegistry::clear()
{
    entries_.clear();
}

}  // namespace edi