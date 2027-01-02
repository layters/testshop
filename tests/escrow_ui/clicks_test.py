#!/usr/bin/env python3
"""What a click costs and what it tells the user. No screenshots."""

import sys

from PyQt5.QtGui import QGuiApplication

from render import CHECKOUT, ORDERS, SCENARIOS, Page, wait

app = QGuiApplication(sys.argv[:1])

# Turning escrow off still allows finishing an order or declining an old invitation.
page = Page(ORDERS, (1024, 600), enabled=False, **SCENARIOS["03_seller_has_offer"])
assert not page.button("Accept") and page.button("Decline")
assert not page.shows("Accept or decline")
page.close()
page = Page(ORDERS, (1024, 600), enabled=False, **SCENARIOS["08_paid_buyer_can_release"])
assert page.button("Approve release").isEnabled()
page.close()
old = dict(SCENARIOS["01_no_escrow_yet"]["orders"][0], signed=False)
page = Page(ORDERS, (1024, 600), orders=[old])
assert not page.button("Open escrow (experimental)")
page.close()

for scenario, actions, unavailable in (
        ("13_dispute_arbiter", ["rule_buyer"], "Rule for seller"),
        ("14_ruling_needs_confirm", ["cancel"], "Refund buyer"),
        ("15_broadcasting", [], "Cancel pending payout"),
        ("27_deposit_gone", [], "Open dispute")):
    record = dict(SCENARIOS[scenario]["escrows"][0], actions=actions)
    page = Page(ORDERS, (1024, 600), escrows=[record])
    assert page.button(unavailable) is None, scenario
    page.close()

buyer_waiting = dict(SCENARIOS["08_paid_buyer_can_release"]["escrows"][0],
                     phase="releasing", actions=["cancel"],
                     state="Releasing the money to the seller, waiting for the seller. "
                           "You signed a release. The seller can complete it at any time.")
page = Page(ORDERS, (1024, 600), escrows=[buyer_waiting])
page.click("Cancel pending payout")
assert page.shows("Cancel this payout attempt?")
assert page.shows("If you already signed it, the other side can still complete it.")
page.close()

page = Page(ORDERS, (1024, 600), **SCENARIOS["08_paid_buyer_can_release"])
reads = page.user.order_reads
page.click("Approve release")
page.click("Yes, do it")
assert page.user.calls, "the click did nothing"
assert page.user.order_reads == reads, "an escrow click reads all orders from the network again"
page.close()

# The list is rebuilt while a question is open: "yes" must still act, unless the order changed
paid = SCENARIOS["08_paid_buyer_can_release"]["escrows"][0]
for change, acts in (({"notice": "changed meanwhile"}, True), ({"phase": "halted", "alarm": "Stopped."}, False)):
    page = Page(ORDERS, (1024, 600), **SCENARIOS["08_paid_buyer_can_release"])
    page.click("Approve release")
    page.user.escrows = [dict(paid, **change)]
    page.user.escrowsChanged.emit()
    wait(300)
    if page.button("Yes, do it"):
        page.click("Yes, do it")
    assert bool(page.user.calls) == acts, change
    assert acts or page.shows("changed while you were deciding")
    page.close()

for failure in ("", "unknown"):
    page = Page(CHECKOUT, (1024, 600), failure=failure)
    page.fill_address()
    page.click("Place order")
    assert page.user.calls, "no order was placed"
    assert page.shows("Order not confirmed") == bool(failure), "a failed order is not reported"
    page.close()
print("clicks_test: ok")
