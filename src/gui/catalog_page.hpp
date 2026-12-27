#pragma once

#include <algorithm>

namespace neroshop {

// Page numbers are one-based. Page zero is reserved for an empty catalog.
struct CatalogPage {
    static constexpr int pageSize = 24;

    int total = 0;
    int number = 0;

    int count() const { return total == 0 ? 0 : 1 + (total - 1) / pageSize; }
    int offset() const { return number == 0 ? 0 : (number - 1) * pageSize; }
    int size() const { return std::min(pageSize, total - offset()); }

    void update(int results, int requested) {
        total = std::max(0, results);
        number = total == 0 ? 0 : std::clamp(requested, 1, count());
    }
};

}
