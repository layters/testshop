#pragma once

// What the local daemon says about a "put". It answers with an error also when the value was
// stored, but by fewer nodes than NEROSHOP_DHT_REPLICATION_FACTOR.

#if defined(NEROSHOP_USE_PROTOBUF)
#include "../p2p/dht_rescode.hpp"
#include "../rpc/protobuf.hpp"
#include <cstdint>
#include <vector>
#endif

namespace neroshop {

enum class PutResult {
    Sent,     // at least one other node has it
    OnlyHere, // nobody else has it yet
    Failed,
    Unknown,  // no answer in time, common over Tor. It may well be sent
};

// Retry only unanswered puts of the same value. A failed retry says nothing
// about delivery of the earlier request.
template<class Put>
PutResult put_with_retry(Put put) {
    for(int attempt = 0; attempt < 3; ++attempt) {
        const PutResult result = put();
        if(result == PutResult::Unknown) continue;
        if(attempt > 0 && result == PutResult::Failed) return PutResult::Unknown;
        return result;
    }
    return PutResult::Unknown;
}

#if defined(NEROSHOP_USE_PROTOBUF)
inline PutResult put_result(const std::vector<uint8_t>& reply) {
    neroshop::DhtMessage message;
    if(reply.empty() || !message.ParseFromArray(reply.data(), static_cast<int>(reply.size()))) return PutResult::Unknown;
    if(!message.has_error()) return message.has_response() ? PutResult::Sent : PutResult::Unknown;
    if(message.error().code() == static_cast<int>(DhtResultCode::StorePartial)) return PutResult::Sent;
    if(message.error().code() == static_cast<int>(DhtResultCode::StoreToSelf)) return PutResult::OnlyHere;
    return PutResult::Failed;
}
#endif

}
