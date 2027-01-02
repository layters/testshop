#pragma once

#include <chrono>

namespace neroshop::images {

// 2 MiB in 22 base64 blocks at 20 KiB/s takes 136.54 s before round trips.
// Four workers may queue behind one seller. The page can show six photos,
// so its outer watchdog also covers two still waiting for a GUI worker.
inline constexpr int network_workers = 4;
inline constexpr int gallery_size = 6;
inline constexpr std::chrono::seconds transfer_timeout{180};
inline constexpr std::chrono::seconds discovery_timeout{15};
inline constexpr auto queue_timeout = (network_workers - 1) * transfer_timeout;
inline constexpr auto ipc_timeout = queue_timeout + transfer_timeout + discovery_timeout + std::chrono::seconds(20);
inline constexpr auto viewer_timeout = ipc_timeout + (gallery_size - network_workers) * transfer_timeout
                                     + std::chrono::seconds(10);

} // namespace neroshop::images
