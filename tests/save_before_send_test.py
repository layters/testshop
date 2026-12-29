"""Run from the repo root. The daemon keeps a record itself before it sends it to other nodes."""
from pathlib import Path
import subprocess
import tempfile

source = Path("src/core/protocol/rpc/protobuf.cpp").read_text().replace("\r\n", "\n")
start = source.index("std::string value = it_val->second;\n            if (!ipc_mode) {")
start = source.index("} else {\n", source.index("// ...", start)) + len("} else {\n")
start = source.index("} else {\n", start - len("} else {\n")) + len("} else {\n")
end = source.index("if (code == static_cast<int>(DhtResultCode::Success) || code ==", start)

program = r"""
#include <cassert>
#include <string>
#include <vector>
enum class DhtResultCode { Success, StoreFailed, StorePartial, StoreToSelf };
constexpr int NEROSHOP_DHT_REPLICATION_FACTOR = 3;
template<class... T> void log_info(T&&...) {}
struct Node {
    bool keeps = true, saves = true;
    int peers = 3;
    std::vector<std::string> steps;
    bool store(const std::string&, const std::string&) { steps.push_back("store"); return keeps; }
    bool cache(const std::string&, const std::string&) { steps.push_back("save"); return saves; }
    void map(const std::string&, const std::string&) {}
    int send_put(const std::string&, const std::string&) { steps.push_back("send"); return peers; }
    static bool is_value_publishable(const std::string&) { return true; }
};
DhtResultCode put(Node& node) {
    const std::string key = "key", value = "value";
    int code = 0;
""" + source[start:end] + r"""
    return static_cast<DhtResultCode>(code);
}
int main() {
    const std::vector<std::string> order = {"store", "save", "send"};
    for (auto [peers, result] : {std::pair{3, DhtResultCode::Success}, std::pair{1, DhtResultCode::StorePartial},
                                 std::pair{0, DhtResultCode::StoreToSelf}}) {
        Node node;
        node.peers = peers;
        assert(put(node) == result && node.steps == order);
    }
    Node full;
    full.saves = false;
    assert(put(full) == DhtResultCode::StoreFailed && full.steps.size() == 2);
    Node invalid;
    invalid.keeps = false;
    assert(put(invalid) == DhtResultCode::StoreFailed && invalid.steps.size() == 1);
}
"""
with tempfile.TemporaryDirectory() as temp:
    (Path(temp) / "test.cpp").write_text(program)
    subprocess.run(["c++", "-std=c++17", "test.cpp", "-o", "test"], cwd=temp, check=True)
    subprocess.run([str(Path(temp) / "test")], cwd=temp, check=True)
print("save_before_send_test: ok")
