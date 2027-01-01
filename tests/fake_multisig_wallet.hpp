#pragma once

// In-memory stand-in for a multisig wallet, for tests only: no cryptography, no network.
// It keeps the rules of the real one that matter to EscrowSession:
//  - key exchange rounds have to match, and a finished step cannot be repeated
//  - every payout needs fresh nonces from both signers (export_info/import_info)
//  - using the same nonces for two different transactions would leak the key
//  - changes exist in memory only until save()

#include "../src/core/market/escrow_types.hpp"
#include "../src/core/wallet/monero/monero_submit_error.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <functional>
#include <optional>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

struct FakeChain {
    struct Coin { uint64_t amount; bool spent; };
    std::map<std::string, std::vector<Coin>> coins;       // escrow address -> deposits
    std::map<std::string, uint64_t> paid;                 // address -> received
    std::map<std::string, std::set<std::string>> nonces;  // nonce -> transactions it was used for
    std::vector<std::string> relayed;
    uint64_t fee = 30000000, min_fee = 0;                 // min_fee: what the nodes accept
    std::map<std::string, uint64_t> locked;               // escrow address -> deposits with less than 10 confirmations
    bool balance_unavailable = false; // daemon cannot provide a current balance
    bool online = true, confirmed = false; // confirmed: what was relayed is 10 blocks deep
    int counter = 0;

    void deposit(const std::string& address, uint64_t amount) { coins[address].push_back({ amount, false }); }
    uint64_t balance(const std::string& address) {
        uint64_t sum = 0;
        for(const auto& coin : coins[address]) if(!coin.spent) sum += coin.amount;
        return sum;
    }
    void unlock(const std::string& address) { deposit(address, locked[address]); locked.erase(address); }
    // Call when a (partly) signed transaction leaves a participant
    void reveal(const std::string& hex) {
        nlohmann::json tx = nlohmann::json::parse(hex, nullptr, false);
        if(!tx.is_object() || !tx.contains("nonces")) return;
        nlohmann::json body = tx;
        body.erase("signers");
        for(const auto& signer : tx["signers"]) nonces[tx["nonces"][signer.get<std::string>()].get<std::string>()].insert(body.dump());
    }
    bool nonce_reused() const {
        for(const auto& entry : nonces) if(entry.second.size() > 1) return true;
        return false;
    }
};

class FakeMultisigWallet : public neroshop::MultisigWallet {
    struct Data {
        std::string id, members, nonce, peer, peer_nonce;
        int stage = 0, total = 0; // stage: key exchange messages produced so far
        bool ready = false;
    };
    FakeChain& chain;
    Data memory, disk;

    static void fail(const char * what) { throw std::runtime_error(std::string(what) + " 4SecretAddressInErrorText"); }
    std::string kex(int round) const { return "kex" + std::to_string(round) + "/" + memory.id + "/" + (round ? memory.members : "-"); }

    static std::string output_key(size_t index) {
        std::string key = std::to_string(index);
        return std::string(64 - key.size(), '0') + key;
    }
    bool visible(size_t index) const {
        return !visible_deposits || (index < 8 * sizeof(unsigned) && (*visible_deposits & (1U << index)));
    }

    void early() { if(writes_early) save(); }
    static std::string txid(const nlohmann::json& tx) { return "txid-" + tx.at("nonces").begin()->get<std::string>(); }

public:
    std::function<void()> on_save;                                   // crash injection
    std::function<void(nlohmann::json&)> tamper;                     // makes this wallet build a wrong payout
    int signatures = 0, prepared = 0;
    bool writes_early = false;                                       // like wallet2, which stores its files while it works
    std::optional<unsigned> visible_deposits;                       // bit i shows output i
    bool lagging = false;                                            // not synced yet

    FakeMultisigWallet(FakeChain& chain, const std::string& id) : chain(chain) { memory.id = id; disk = memory; }
    void reload() { memory = disk; }

    std::string prepare() override {
        if(memory.stage > 1) fail("already multisig");
        memory.stage = 1;
        std::string hex = kex(0); // the real one signs with a new random number each time
        hex.back() = static_cast<char>('a' + prepared++ % 26);
        return hex;
    }
    std::string make(const std::vector<std::string>& peers, int threshold) override {
        if(memory.stage != 1 || threshold != 2) fail("already multisig");
        std::set<std::string> ids { memory.id };
        for(const auto& peer : peers) {
            if(peer.compare(0, 5, "kex0/") != 0 || peer.size() < 8) fail("bad key exchange message");
            ids.insert(peer.substr(5, peer.size() - 7));
        }
        if(ids.size() != peers.size() + 1) fail("duplicate signer");
        for(const auto& id : ids) memory.members += (memory.members.empty() ? "" : "+") + id;
        memory.total = static_cast<int>(ids.size());
        memory.stage = 2;
        early();
        return kex(1);
    }
    std::string exchange(const std::vector<std::string>& peers) override {
        if(memory.stage < 2 || memory.ready) fail("already finalized");
        const std::string prefix = "kex" + std::to_string(memory.stage - 1) + "/", suffix = "/" + memory.members;
        for(const auto& peer : peers) {
            if(peer.compare(0, prefix.size(), prefix) != 0 || peer.size() < suffix.size() ||
                peer.compare(peer.size() - suffix.size(), suffix.size(), suffix) != 0) fail("unexpected key exchange round");
        }
        // main rounds (N - M + 1) plus the final verification round
        if(memory.stage++ == memory.total) { memory.ready = true; early(); return ""; }
        early();
        return kex(memory.stage - 1);
    }
    bool ready() const override { return memory.ready; }
    std::string address() const override { return "escrow:" + memory.members; }
    std::string export_info() override {
        if(!memory.ready) fail("not multisig");
        memory.nonce = "n" + std::to_string(++chain.counter);
        memory.peer.clear();
        memory.peer_nonce.clear();
        return memory.id + "=" + memory.nonce;
    }
    void import_info(const std::vector<std::string>& peers) override {
        if(!chain.online) fail("no daemon");
        const size_t split = peers.at(0).find('=');
        if(peers.size() != 1 || split == std::string::npos) fail("bad info");
        memory.peer = peers[0].substr(0, split);
        memory.peer_nonce = peers[0].substr(split + 1);
    }
    uint64_t unlocked_balance() override {
        if(chain.balance_unavailable) fail("no daemon");
        if(lagging) return 0;
        uint64_t total = 0;
        const auto& coins = chain.coins[address()];
        for(size_t i = 0; i < coins.size(); ++i) if(visible(i) && !coins[i].spent) total += coins[i].amount;
        return total;
    }
    uint64_t locked_balance() override { return lagging ? 0 : chain.locked[address()]; }
    std::string create_payout(const std::vector<neroshop::Payout>& payouts, bool subtract_fee_from_first) override {
        if(!chain.online) fail("no daemon");
        if(memory.nonce.empty() || memory.peer_nonce.empty()) fail("no nonces");
        std::vector<size_t> inputs, available;
        uint64_t wanted = 0, taken = 0;
        for(const auto& payout : payouts) wanted += payout.amount;
        const auto& coins = chain.coins[address()];
        for(size_t i = 0; i < coins.size(); ++i) if(visible(i) && !coins[i].spent) available.push_back(i);
        std::stable_sort(available.begin(), available.end(), [&](auto a, auto b) { return coins[a].amount > coins[b].amount; });
        for(size_t i : available) if(taken < wanted) { taken += coins[i].amount; inputs.push_back(i); }
        if(taken < wanted || inputs.size() > 100) fail("cannot build transaction");
        nlohmann::json tx { { "from", address() }, { "fee", chain.fee }, { "change", taken - wanted }, { "change_ours", true },
            { "nonces", { { memory.id, memory.nonce }, { memory.peer, memory.peer_nonce } } }, { "signers", { memory.id } },
            { "inputs", inputs }, { "decoys", ++chain.counter } }; // building it again never gives the same transaction
        for(size_t i = 0; i < payouts.size(); ++i) {
            tx["outputs"].push_back({ payouts[i].address, payouts[i].amount - (i == 0 && subtract_fee_from_first ? chain.fee : 0) });
        }
        if(tamper) tamper(tx);
        memory.nonce.clear();
        early();
        return tx.dump();
    }
    neroshop::TxSummary describe(const std::string& hex) override {
        nlohmann::json tx = nlohmann::json::parse(hex);
        neroshop::TxSummary summary { {}, tx.at("fee").get<uint64_t>(), tx.at("change").get<uint64_t>(), tx.at("change_ours").get<bool>() };
        for(const auto& output : tx.at("outputs")) summary.outputs.push_back({ output.at(0).get<std::string>(), output.at(1).get<uint64_t>() });
        for(size_t id : tx.at("inputs")) summary.inputs.push_back(output_key(id));
        return summary;
    }
    neroshop::SignResult sign(const std::string& hex) override {
        nlohmann::json tx = nlohmann::json::parse(hex);
        if(memory.nonce.empty() || tx.at("nonces").value(memory.id, "") != memory.nonce) fail("nonces do not match");
        memory.nonce.clear();
        early();
        signatures++;
        tx["signers"].push_back(memory.id);
        return { tx.dump(), tx["signers"].size() == 2, { txid(tx) } };
    }
    std::vector<std::string> submit(const std::string& hex) override {
        if(!chain.online) throw std::runtime_error("payout_not_sent");
        nlohmann::json tx = nlohmann::json::parse(hex);
        const std::string from = tx.at("from");
        uint64_t total = tx.at("fee").get<uint64_t>() + tx.at("change").get<uint64_t>();
        for(const auto& output : tx.at("outputs")) total += output.at(1).get<uint64_t>();
        if(tx.at("signers").size() != 2)
            throw std::runtime_error(neroshop::monero_submit_error("Not enough signers signed this transaction"));
        if(std::find(chain.relayed.begin(), chain.relayed.end(), hex) != chain.relayed.end())
            return { txid(tx) };
        auto& coins = chain.coins[from];
        const auto inputs = tx.at("inputs").get<std::set<size_t>>();
        const auto reject = [] {
            throw std::runtime_error(neroshop::monero_submit_error("Failed to submit multisig tx: transaction was rejected by daemon"));
        };
        if(tx.at("fee").get<uint64_t>() < chain.min_fee || inputs.size() != tx.at("inputs").size()) reject();
        uint64_t taken = 0;
        for(size_t index : inputs) {
            if(index >= coins.size() || coins[index].spent) reject();
            taken += coins[index].amount;
        }
        if(taken != total || inputs.empty()) reject();
        for(size_t index : inputs) coins[index].spent = true;
        if(const auto change = tx.at("change").get<uint64_t>()) chain.deposit(from, change);
        for(const auto& output : tx.at("outputs")) chain.paid[output.at(0)] += output.at(1).get<uint64_t>();
        chain.reveal(hex);
        chain.relayed.push_back(hex);
        return { txid(tx) };
    }
    neroshop::PayoutState payout_state(const std::vector<std::string>& txids) override {
        if(!chain.online) fail("no daemon");
        for(const auto& hex : chain.relayed) {
            if(txid(nlohmann::json::parse(hex)) == txids.at(0)) return chain.confirmed ? neroshop::PayoutState::Final : neroshop::PayoutState::Pending;
        }
        return neroshop::PayoutState::Missing;
    }
    void save() override {
        if(on_save) on_save(); // before the write
        disk = memory;
        if(on_save) on_save(); // after the write
    }
};
