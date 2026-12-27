"""Escrow states shown on the orders page. The state/notice strings follow the
ones produced by EscrowSession::status()."""

ORDER_ID = "6f1c2a9e-3b7d-4c55-9a1e-8d2f4b6c7e90"
ARBITER = "888tNkZrPN6JsEgekjMnABU4TBzc2Dt29EPAvkRxbANsAnjyPbb3iQ1YBRk1UXcdRsiKc9dhwMVgN5S9cQUiyoogDavup3H"
BUYER = "46" + "BuyerExampleAddress" * 4 + "abcdefghijklmnopq"
ADDRESS = "5B8s3obCY2ETeQB3GNAGPK2zRGen5UeW1WzegSizVsmf6z5NvM2GLoN6zzk1vHyzGAAfA8pGhuYAeCFZjHAp59jRVQkunGS"
SELLER = "58SellerExample" + "abcdefghij" * 8
PAY_AMOUNT = "1.250000000003"
WARNING_22 = ("2-of-2: buyer and seller must both sign. If either side disappears or refuses, "
              "the money is locked forever and nobody can recover it.")


def order(role="buyer", option="Escrow", order_id=ORDER_ID, total="1.250000000000", **extra):
    record = {"id": order_id, "role": role, "status": "New", "created_at": "2026-12-26 16:00:00",
            "total": total, "payment_option": option, "signed": True,
            "customer_id": BUYER, "seller_id": SELLER}
    if role == "seller":
        record["shipping_address"] = "Jane Doe, 12 Long Example Street, 12345 Springfield"
    record.update(extra)
    return record


def escrow(role="buyer", mode="2-of-3", stage="active", state="", **extra):
    buyer = role == "buyer"
    record = {"order_id": ORDER_ID if buyer else ORDER_ID + "@" + BUYER,
              "title": ORDER_ID if buyer else ORDER_ID + "  |  buyer " + BUYER[:8], "role": role, "mode": mode, "amount": "1.250000000000",
              "arbiter_id": ARBITER if mode == "2-of-3" else "",
              "arbiter_fee": "0.006250000000" if mode == "2-of-3" else "0.000000000000", "arbiter_fee_always": True,
              "release_amount": "1.243750000000" if mode == "2-of-3" else "1.250000000000",
              "refund_amount": "1.243750000000" if mode == "2-of-3" else "1.250000000000",
              "ruling_amount": "1.243750000000" if mode == "2-of-3" else "1.250000000000",
              "stage": stage, "state": state, "address": "", "alarm": "", "error": "",
              "notice": "", "needs_confirmation": False, "finished": False, "pending": False}
    record.update(extra)
    return record


def ready(role, state, **extra):
    """The address is only set while the session wants a deposit"""
    return escrow(role=role, state=state, address=ADDRESS, **extra)


def funded(role, state, **extra):
    return escrow(role=role, state=state, **extra)


def one(record):
    return {"orders": [] if record["role"] == "arbiter" else [order(record["role"], total=record["amount"])],
            "escrows": [record]}


PAID = "Paid into escrow. Release the money after the order arrives."
PAID_SELLER = "Paid into escrow, waiting for the buyer to release the money. You can ship."

SCENARIOS = {
    "01_no_escrow_yet": {"orders": [order()], "escrows": []},
    "02_buyer_waits_for_seller": one(escrow(stage="offered")),
    "03_seller_has_offer": one(escrow(role="seller", stage="offered")),
    "04_waiting_for_arbiter": one(escrow(stage="waiting")),
    "05_setup_do_not_pay": one(escrow(state="Creating the shared wallet, waiting for the seller and the arbiter. Do not pay yet.")),
    # Multiplying the signed piconero amount by 1e-12 would lose the last digit.
    "06_ready_to_pay": one(ready("buyer", "Waiting for the deposit", amount="5000.000000000006",
                                 arbiter_fee="25.000000000000", release_amount="4975.000000000006",
                                 refund_amount="4975.000000000006", ruling_amount="4975.000000000006")),
    "07_deposit_too_small": one(ready("buyer", "The deposit is too small so far")),
    "08_paid_buyer_can_release": one(funded("buyer", PAID)),
    "09_paid_seller": one(funded("seller", PAID_SELLER)),
    "10_releasing": one(funded("seller", "Releasing the money to the seller, waiting for the buyer. You can ship.")),
    "11_refunding": one(funded("buyer", "Refunding the buyer, waiting for the seller")),
    "12_dispute_buyer": one(funded("buyer", "Dispute open, waiting for the arbiter")),
    "13_dispute_arbiter": one(funded("arbiter", "Dispute open, your decision is needed")),
    "14_ruling_needs_confirm": one(funded("seller", "The arbiter ruled for the seller, but no dispute was opened here. "
                                          "Confirm to accept the ruling and the arbiter fee.", needs_confirmation=True)),
    "15_broadcasting": one(funded("seller", "The payout is fully signed and is being sent to the network")),
    "16_settled": one(funded("buyer", "Settled", finished=True)),
    "17_setup_stopped": one(escrow(state="Stopped during setup. Do not pay. Start a new order.",
                                   alarm="Stopped during setup. Do not pay. Start a new order.",
                                   notice="address_mismatch (seller)", finished=True)),
    "18_errors": {"orders": [order()], "failure": "wallet_not_available",
                  "escrows": [funded("buyer", PAID, error="cannot open the escrow wallet",
                                     notice="retrying: unlocked_balance")]},
    "19_two_of_two_warning": {"orders": [order(option="Multisig")],
                              "escrows": [ready("buyer", "Waiting for the deposit", mode="2-of-2", notice=WARNING_22)]},
    "20_two_of_two_stalled": {"orders": [order("seller", option="Multisig")],
                              "escrows": [funded("seller", "Refunding the buyer, waiting for the buyer. No progress for a long time. "
                                                 "Without the other side the money cannot be moved.",
                                                 mode="2-of-2", notice=WARNING_22)]},
    "21_long_text": {"orders": [dict(order(total="184467.440737095516"), signed=False), order("seller", order_id=ORDER_ID[::-1])],
                     "escrows": [funded("seller", PAID_SELLER,
                                        notice="; ".join(["conflicting_message (arbiter)"] * 6),
                                        error="std::runtime_error: " + "x" * 300)]},
    "31_direct_buyer": {"orders": [order(option="Finalize", total=PAY_AMOUNT, pay_amount=PAY_AMOUNT, pay_address=SELLER)], "escrows": []},
    "32_direct_seller": {"orders": [order("seller", option="Finalize", total=PAY_AMOUNT, pay_amount=PAY_AMOUNT)], "escrows": []},
    "33_fee_only_for_rulings": one(escrow(role="seller", stage="offered", arbiter_fee_always=False,
                                          release_amount="1.250000000000", refund_amount="1.250000000000")),
    "22_empty": {"orders": [], "escrows": []},
    "24_signed_release": one(funded("buyer", "Paid into escrow. You signed a release. The seller can complete it at any time.")),
    "25_signed_refund": one(funded("seller", "Paid into escrow. You signed a refund. The buyer can complete it at any time, "
                                   "whatever the buyer says. Do not ship.")),
    "26_money_stays_behind": one(funded("seller", "Releasing the money to the seller, but part of the money would stay behind "
                                        "for good. Confirm to accept that.", needs_confirmation=True)),
    "27_deposit_gone": one(ready("buyer", "The deposit is no longer visible. Do not ship.")),
    "28_payout_not_accepted": one(funded("seller", "The payout is signed, but the network has not accepted it. "
                                         "You have not been paid. Do not ship.", notice="retrying: submit")),
    "29_processing": one(funded("buyer", PAID, pending=True)),
    "30_paid_out_unconfirmed": one(funded("seller", "Paid out, waiting for 10 confirmations")),
}

# EscrowSessionStatus.phase belonging to each state above, see phase_name()
PHASES = {
    "05": "key_exchange", "06": "awaiting_deposit", "07": "partly_funded", "08": "funded", "09": "funded",
    "10": "releasing", "11": "refunding", "12": "disputed", "13": "disputed", "14": "ruling",
    "15": "broadcasting", "16": "settled", "17": "halted", "18": "funded", "19": "awaiting_deposit",
    "20": "refunding", "21": "funded", "24": "signed_away", "25": "signed_away", "26": "releasing",
    "27": "deposit_missing", "28": "broadcasting", "29": "funded", "30": "settled",
}
# Decisions supplied by the controller. A phase can have different sets of actions.
ACTIONS = {
    "03": ["accept"], "07": ["dispute"], "08": ["dispute", "release"], "09": ["dispute", "refund"],
    "10": ["dispute", "cancel", "refund"], "11": ["dispute", "cancel", "release"], "12": ["release"],
    "13": ["rule_buyer", "rule_seller"], "14": ["cancel"], "15": ["dispute", "cancel"],
    "18": ["release"], "20": ["cancel"], "21": ["dispute", "refund"], "24": ["dispute", "release"],
    "25": ["dispute", "refund"], "26": ["dispute", "cancel", "refund"], "27": ["dispute"],
    "28": ["dispute", "cancel"], "29": ["dispute", "release"],
}
for _name, _scenario in SCENARIOS.items():
    for _record in _scenario["escrows"]:
        _record["phase"] = PHASES.get(_name[:2], "")
        _record["actions"] = ACTIONS.get(_name[:2], [])

# Before the first status of a session there is no phase
SCENARIOS["23_no_phase_yet"] = one(escrow(phase=""))

# Money buttons that must be clickable; every other button of these names is disabled or hidden
MONEY_BUTTONS = ("Approve release", "Request refund", "Open dispute", "Rule for buyer", "Rule for seller",
                 "Cancel pending payout", "Confirm")
ENABLED = {
    "05": [], "06": [], "07": ["Open dispute"],
    "08": ["Approve release", "Open dispute"], "09": ["Request refund", "Open dispute"],
    "10": ["Request refund", "Open dispute", "Cancel pending payout"],
    "11": ["Approve release", "Open dispute", "Cancel pending payout"],
    "12": ["Approve release"], "13": ["Rule for buyer", "Rule for seller"],
    "14": ["Cancel pending payout", "Confirm"], "15": ["Open dispute", "Cancel pending payout"], "16": [], "17": [],
    "19": [], "20": ["Cancel pending payout"], "23": [],
    "24": ["Approve release", "Open dispute"], "25": ["Request refund", "Open dispute"],
    "26": ["Request refund", "Open dispute", "Cancel pending payout", "Confirm"],
    "27": ["Open dispute"], "28": ["Open dispute", "Cancel pending payout"], "29": [], "30": [], "31": [], "32": [], "33": [],
}
