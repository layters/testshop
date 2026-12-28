"""Count who stored a record: compile the real Node::send_put against offline peers."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[1]
node = (root / 'src/core/protocol/p2p/node.cpp').read_text()
send_put = re.search(r'^int Node::send_put\([^\n]*\n.*?^}', node, re.M | re.S).group()
declaration = send_put.split('\n')[0].replace('Node::', '').rstrip(' {')
source = r'''
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <unordered_map>
#include <unordered_set>

#define NEROSHOP_USE_PROTOBUF
// Just enough of the protobuf messages: a reply is one byte, a response or an error.
namespace neroshop {
struct Query {
    std::string tid_;
    void set_query(const std::string&) {}
    void set_version(const std::string&) {}
    void set_tid(const std::string& tid) { tid_ = tid; }
    std::map<std::string, std::string>* mutable_args() { static std::map<std::string, std::string> args; return &args; }
    const std::string& tid() const { return tid_; }
};
class Node;
struct Error { void set_code(int) {} };
struct DhtMessage {
    Query q;
    Error e;
    char kind = 'q';
    Query* mutable_query() { return &q; }
    const Query& query() const { return q; }
    void mutable_response() { kind = 'r'; }
    Error* mutable_error() { kind = 'e'; return &e; }
    bool has_response() const { return kind == 'r'; }
    size_t ByteSizeLong() const { return 1 + q.tid_.size(); }
    void SerializeToArray(void* data, size_t) const {
        auto* out = static_cast<uint8_t*>(data);
        out[0] = kind;
        std::copy(q.tid_.begin(), q.tid_.end(), out + 1);
    }
    bool ParseFromArray(const void* data, size_t size) {
        const auto* in = static_cast<const char*>(data);
        kind = in[0];
        q.tid_.assign(in + 1, size - 1);
        return true;
    }
    std::vector<uint8_t> encode() const {
        std::vector<uint8_t> bytes(ByteSizeLong());
        SerializeToArray(bytes.data(), bytes.size());
        return bytes;
    }
};
template<class... T> void log_debug(T&&...) {}
template<class... T> void log_warn(T&&...) {}
template<class... T> void log_error(T&&...) {}
constexpr int NEROSHOP_DHT_REPLICATION_FACTOR = 3, NEROSHOP_DHT_RECV_TIMEOUT = 20;
constexpr const char* NEROSHOP_DHT_VERSION = "test";
constexpr const char* color_reset = "";

enum class Answer { Stores, Refuses, Silent };
std::vector<std::shared_ptr<Node>> network;
std::vector<int> providers;

struct Table { int get_node_count() const; };

class Node {
public:
    Answer answer = Answer::Stores;
    int port = 0;
    std::atomic<bool> running{true}, announce_retry{false};
    std::atomic<int> check_counter{0};
    std::mutex pending_mutex;
    std::unordered_map<std::string, std::promise<std::vector<uint8_t>>> pending_requests;
    Table table;
    Table* routing_table = &table;
    int transactions = 0;
    ''' + declaration + r''';
    std::string get_id() { return "self"; }
    std::string get_address() const { return "peer"; }
    uint16_t get_port() const { return port; }
    static bool is_value_publishable(const std::string&) { return true; }
    std::string generate_transaction_id() { return std::to_string(++transactions); }
    void add_provider(const std::string&, const std::pair<std::string, int>& peer) { providers.push_back(peer.second); }
    std::vector<std::shared_ptr<Node>> find_node(const std::string&, size_t count) {
        auto found = network;
        found.resize(std::min(count, found.size()));
        return found;
    }
    void send_query(const std::string&, uint16_t to, const std::vector<uint8_t>& payload) {
        DhtMessage request, reply;
        assert(request.ParseFromArray(payload.data(), payload.size()));
        const Answer behaviour = network.at(to)->answer;
        if (behaviour == Answer::Silent) return;
        if (behaviour == Answer::Stores) reply.mutable_response();
        else reply.mutable_error()->set_code(1);
        std::lock_guard lock(pending_mutex);
        pending_requests.at(request.query().tid()).set_value(reply.encode());
    }
};
int Table::get_node_count() const { return network.size(); }

''' + send_put + r'''
}

using namespace neroshop;

int failures = 0;
void check(const char* name, std::vector<Answer> answers, int stored) {
    network.clear();
    providers.clear();
    for (size_t i = 0; i < answers.size(); ++i) {
        network.push_back(std::make_shared<Node>());
        network.back()->answer = answers[i];
        network.back()->port = i;
    }
    Node node;
    const int result = node.send_put("key", "value");
    const bool pass = result == stored && static_cast<int>(providers.size()) == stored;
    std::cout << (pass ? "PASS " : "FAIL ") << name << ": stored " << result << '\n';
    failures += !pass;
}

int main() {
    const auto yes = Answer::Stores, no = Answer::Refuses, none = Answer::Silent;
    check("every peer stores it", {yes, yes, yes}, 3);
    check("every peer refuses it", {no, no, no}, 0);
    check("one of two refuses it", {yes, no}, 1);
    check("nobody answers", {none, none, none}, 0);
    return failures != 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'send_put_test'
    subprocess.run([os.getenv('CXX', 'c++'), '-std=c++17', '-pthread', 
                    '-x', 'c++', '-', '-o', str(exe)],
                   input=source, text=True, check=True, timeout=90)
    raise SystemExit(subprocess.run([exe], timeout=10).returncode)
