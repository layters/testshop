#pragma once

#ifndef PAYMENT_CHOICE_HPP_NEROSHOP
#define PAYMENT_CHOICE_HPP_NEROSHOP

// Which payment options the buyer may pick for a cart. One order uses one option, so every
// seller has to accept it.

#include "escrow_session.hpp"
#include "order_seal.hpp"
#include "payment.hpp"
#include "../protocol/p2p/signed_text.hpp"

#include <map>
#include <utility>
#include <vector>

namespace neroshop {

using OrderListings = std::map<std::string, nlohmann::json>;

// The order must leave at least one piconero after both fees, just as in
// validate_escrow_terms(). The arbiter fee rounds down, so the remainder rounds up.
inline constexpr uint64_t minimum_order_total(PaymentOption option) {
    if(option == PaymentOption::Finalize) return 1;
    constexpr EscrowPolicy policy{};
    static_assert(policy.arbiter_fee_bps < 10000 && policy.max_network_fee <= UINT64_MAX / 10000);
    const uint32_t bps = option == PaymentOption::Escrow ? policy.arbiter_fee_bps : 0;
    return policy.max_network_fee * 10000 / (10000 - bps) + 1;
}

struct PaymentChoice {
    OrderListings listings; // the exact records checked for this purchase
    std::map<PaymentOption, std::string> refused; // the options that are not possible, and why
    std::string problem;                          // set if no order can be placed at all
    bool missing_listing = false; // a missing reply does not prove a listing was removed
    bool allows(PaymentOption option) const {
        return problem.empty() && option >= PaymentOption::Escrow && option <= PaymentOption::Finalize && !refused.count(option);
    }
};

struct CartListing { std::string seller_id; nlohmann::json listing; }; // the seller the cart names, and the listing found

// The seller's id is the Monero address that a direct payment goes to, so the listing has to be signed with
// its key. The signature covers the whole record (see Serializer::sign), so nobody changed the price or the
// options on the way either.
inline PaymentChoice payment_choice(const std::vector<CartListing>& cart, const order_seal::Verifier& verify, bool has_arbiter, bool check_options = true) {
    PaymentChoice choice;
    if(cart.empty()) choice.problem = "Your cart is empty.";
    std::map<std::string, std::string> currencies; // of each seller
    if(check_options && !has_arbiter) choice.refused[PaymentOption::Escrow] = "no arbiter is configured";
    for(const auto& [seller_id, listing] : cart) try {
        if(!listing.is_object() || listing.value("metadata", "") != "listing") {
            choice.missing_listing = true;
            choice.problem = "A listing in your cart could not be loaded. Try again later.";
            return choice;
        }
        if(listing.at("seller_id") != seller_id || !verify(get_signed_text(listing.dump()), seller_id, listing.at("signature").get<std::string>())) {
            choice.problem = "A listing in your cart is not signed by its seller. Do not order it, remove it from your cart.";
            return choice;
        }
        if(!listing.at("price").is_number() || !(listing.at("price").get<double>() > 0.0)) {
            choice.problem = "A listing in your cart has no price. Remove it from your cart.";
            return choice;
        }
        if(!check_options) continue; // Still authenticate the price when experimental escrow is off.
        const auto currency = listing.at("currency").get<std::string>();
        if(currencies.emplace(seller_id, currency).first->second != currency) {
            choice.problem = "Your cart has products of one seller in different currencies. Order them one after the other.";
            return choice;
        }
        const auto accepted = listing.value("payment_options", nlohmann::json::array({ "Escrow" })); // the default in Listing
        for(PaymentOption option : { PaymentOption::Escrow, PaymentOption::Multisig, PaymentOption::Finalize }) {
            bool found = false;
            for(const auto& name : accepted) found = found || name == get_payment_option_as_string(option);
            if(!found) choice.refused.emplace(option, "not accepted for \"" + listing.at("product").at("name").get<std::string>() + "\"");
        }
    } catch(const std::exception&) { // malformed listing from the network, or not an address
        choice.problem = "A listing in your cart is damaged. Remove it from your cart.";
        return choice;
    }
    if(choice.problem.empty() && choice.refused.size() == 3) {
        choice.problem = "There is no payment option that works for everything in your cart. Order from one seller at a time, or ask the seller to accept another option.";
    }
    return choice;
}

// Keep one snapshot per checkout. Fetching the items again to price the order can
// change the terms or lose some items if the connection drops after validation.
template<typename Items, typename Get>
PaymentChoice checkout_listings(const Items& items, Get get, const order_seal::Verifier& verify, bool has_arbiter, bool check_options = true) {
    OrderListings snapshot;
    std::vector<CartListing> cart;
    for(const auto& item : items) {
        auto [it, added] = snapshot.try_emplace(item.key);
        if(added) {
            try { it->second = get(item.key); }
            catch(const nlohmann::json::exception&) { it->second = nullptr; }
        }
        cart.push_back({ item.seller_id, it->second });
    }
    auto choice = payment_choice(cart, verify, has_arbiter, check_options);
    if(choice.problem.empty()) choice.listings = std::move(snapshot);
    return choice;
}

}
#endif
