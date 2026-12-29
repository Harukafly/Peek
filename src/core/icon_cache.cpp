#include "core/icon_cache.h"

#include <shellapi.h>

namespace peek {

IconCache::IconCache(std::size_t capacity) : capacity_(capacity) {}

IconCache::~IconCache() {
    Clear();
}

void IconCache::Clear() {
    std::lock_guard lock(mutex_);
    for (auto& [_, entry] : entries_) if (entry.icon) DestroyIcon(entry.icon);
    entries_.clear();
    order_.clear();
}

HICON IconCache::Get(const std::wstring& exe_path) {
    std::lock_guard lock(mutex_);
    if (auto found = entries_.find(exe_path); found != entries_.end()) {
        order_.splice(order_.begin(), order_, found->second.order);
        return found->second.icon;
    }
    SHFILEINFOW shell{};
    if (exe_path.empty() || ExtractIconExW(exe_path.c_str(), 0, nullptr, &shell.hIcon, 1) != 1 || !shell.hIcon) {
        return LoadIconW(nullptr, IDI_APPLICATION);
    }
    order_.push_front(exe_path);
    entries_.emplace(exe_path, Entry{shell.hIcon, order_.begin()});
    while (entries_.size() > capacity_) {
        const std::wstring key = order_.back();
        auto item = entries_.find(key);
        if (item != entries_.end()) {
            if (item->second.icon) DestroyIcon(item->second.icon);
            entries_.erase(item);
        }
        order_.pop_back();
    }
    return shell.hIcon;
}

} // namespace peek
