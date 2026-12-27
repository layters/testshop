#pragma once

#include <string>

#include <nlohmann/json.hpp>

namespace neroshop {

// What the author of a record signs: everything in it except the signature itself. The keys are sorted, so the
// text is the same on every node. Empty if the value is not an object or is nested too deeply (dump() is recursive)
inline std::string get_signed_text(const std::string& value) {
    constexpr int max_depth = 16;
    bool too_deep = false;
    auto json = nlohmann::json::parse(value, [&too_deep](int depth, nlohmann::json::parse_event_t, nlohmann::json&) {
        if(depth > max_depth) { too_deep = true; }
        return depth <= max_depth;
    }, false);
    if(too_deep || !json.is_object()) { return ""; }
    json.erase("signature");
    return json.dump();
}

}
