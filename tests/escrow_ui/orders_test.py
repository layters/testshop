#!/usr/bin/env python3
"""Exercise order cards, backup and payment controls against the fake backend."""

import re
import sys

from PyQt5.QtCore import QMetaObject, Qt, QUrl
from PyQt5.QtGui import QGuiApplication
from PyQt5.QtQml import QQmlComponent

from render import ORDERS, ROOT, Page, wait
from scenarios import ADDRESS, BUYER, ENABLED, MONEY_BUTTONS, ORDER_ID, PAY_AMOUNT, SCENARIOS, SELLER, escrow, order

app = QGuiApplication(sys.argv[:1])
SIZE = (540, 640)


def status_messages(display):
    """Check assembled examples against the actual status strings, including appended warnings."""
    market = ROOT / "src/core/market"
    parts = {"buyer", "seller", "arbiter", "the ", " and the ", "release", "refund", "ruling"}
    for name in ("escrow_session.cpp", "escrow_session_adapter.cpp", "escrow_controller.cpp"):
        source = (market / name).read_text(encoding="utf-8")
        assignments = re.findall(r'\b(?:text|state|unverified)\s*\+?=((?:"[^"]*"|[^";])+);', source)
        literals = {part for expr in assignments for part in re.findall(r'"([^"]*)"', expr) if part}
        assert literals, name
        parts.update(literals)
    parts.update(re.findall(r'constexpr char \w+\[\] = "([^"]+)"', display))
    texts = {e["state"] for case in SCENARIOS.values() for e in case["escrows"] if e["state"]}
    pattern = re.compile("(?:" + "|".join(map(re.escape, sorted(parts, key=len, reverse=True))) + ")+")
    for text in texts:
        assert pattern.fullmatch(text), text
    return sorted(texts | {part for part in parts if any(c.isalpha() for c in part)})


# A different sentence must never grant permission to ship, hide a warning or change a ruling.
page = Page(ORDERS, SIZE)
orders, = [item for item in page.items() if hasattr(item, "headline")]
display = (ROOT / "src/core/market/escrow_text.hpp").read_text(encoding="utf-8")
waiting = {"order": order(option="Finalize", direct="waiting"), "role": "buyer"}
assert "Do not pay" in orders.headline(waiting)
assert "come online" in orders.note(waiting) and "signed key" in orders.note(waiting)
for text in status_messages(display):
    buyer = escrow("buyer", state=text, phase="funded", hint="release")
    seller = escrow("seller", state=text, phase="funded", hint="ship")
    assert orders.headline({"escrow": buyer}) == "Release payment only after your order arrives.", text
    assert orders.headline({"escrow": seller}) == "Payment is in escrow. You can ship the order.", text
    assert orders.canShip(seller) and orders.canShip(dict(seller, phase="releasing")), text
    for row in (buyer, seller):
        unconfirmed = dict(row, hint="")
        assert orders.headline({"escrow": unconfirmed}) == text, text
        assert not orders.canShip(unconfirmed), text
        done = dict(row, phase="settled", finished=True)
        assert orders.thirdStep(dict(done, hint="ruling")) == "Dispute", text
        assert orders.thirdStep(dict(done, hint="")) == "Receive", text

# The Monero adapter builds some codes at runtime, so looking for literal errors misses them.
wallet = (ROOT / "src/core/wallet/monero/multisig_wallet.cpp").read_text(encoding="utf-8")
operations = set(re.findall(r'guarded\("([a-z_]+)"', wallet))
mapped = set(re.findall(r'\{ "([a-z_]+)",', display))
missing = {name + "_failed" for name in operations} - mapped
assert operations and not missing, missing

# Code explanations and retry descriptions keep their own lines on the card.
reasons = re.findall(r'\{\s*"[^"]+",\s*"([^"]+)"\s*\}', display)
assert reasons
for reason in reasons:
    row = escrow(error=reason, notice=reason + "; " + reason)
    assert orders.warning({"escrow": row}) == "\n".join([reason] * 3), reason
page.close()


def named(page, name):
    return [item for item in page.items() if item.objectName() == name]


def hidden_payment(page):
    assert not page.shows(ADDRESS)
    assert not page.qr.requests
    assert not named(page, "paymentAddress") and not named(page, "paymentQr")
    assert not any(page.button(label) for label in ("Copy amount", "Copy address", "Copied"))


def check_payment(page, address, amount):
    field, = named(page, "paymentAddress")
    assert field.property("readOnly") and field.property("selectByMouse")
    assert field.property("textFormat") == Qt.PlainText and field.property("text") == address
    qr, = named(page, "paymentQr")
    assert qr.property("source").toString() == "image://wallet_qr/" + address
    assert qr.property("status") == 1  # Image.Ready
    assert qr.width() > 0 and qr.height() > 0
    page.click("Copy address")
    assert app.clipboard().text() == address
    assert page.button("Copy amount"), "No way to copy the exact amount after backup"
    page.click("Copy amount")
    assert app.clipboard().text() == amount
    assert not page.user.calls


def update(page, **changes):
    page.user.escrows = [dict(page.user.escrows[0], **changes)]
    page.user.escrowsChanged.emit()
    wait(300)


# Finishing a payout must not turn the dispute step back into "Receive".
page = Page(ORDERS, SIZE, **SCENARIOS["16_settled"])
assert page.shows("Receive")
update(page, hint="ruling")
assert page.shows("Dispute") and not page.shows("Receive")
page.close()

# Wording can change without changing the seller's shipping instruction.
page = Page(ORDERS, SIZE, **SCENARIOS["09_paid_seller"])
update(page, hint="ship", state="Updated wording")
assert page.shows("You can ship the order.") and page.shows("Shipping address")
update(page, hint="", state="Waiting for the escrow wallet to sync. Do not pay or ship yet.")
assert page.shows("Waiting for the escrow wallet") and not page.shows("Shipping address")
reads = page.user.order_reads
page.click("Refresh")
assert page.user.refreshes == 1 and page.user.order_reads == reads + 1
assert not page.shows("Shipping address") and not page.user.calls
page.close()

# The last digit would be lost if the page used a floating-point amount.
page = Page(ORDERS, SIZE, **SCENARIOS["06_ready_to_pay"])
hidden_payment(page)
page.click("Back up to see the address")
hidden_payment(page)
page.click("Cancel")
hidden_payment(page)
page.click("Back up to see the address")
page.click("I saved it")
check_payment(page, ADDRESS, "5000.000000000006")
# A warning must hide the payment controls even with a cached address and a backup.
page.qr.requests.clear()
update(page, alarm=SCENARIOS["17_setup_stopped"]["escrows"][0]["alarm"])
hidden_payment(page)
page.close()

# A warning while backing up must dismiss the prompt as well.
page = Page(ORDERS, SIZE, **SCENARIOS["06_ready_to_pay"])
page.click("Back up to see the address")
update(page, phase="halted", alarm="Do not pay.", finished=True)
assert not page.button("I saved it")
hidden_payment(page)
page.close()

# Order ids alone do not identify a sale. These two buyers even share a short id.
other_buyer = BUYER[:-1] + "v"
purchase = order("buyer", customer_id=SELLER, seller_id=BUYER)
sale = order("seller", customer_id=BUYER, seller_id=SELLER, shipping_address="17 Oak Street")
offer = dict(sale, customer_id=other_buyer, shipping_address="19 Pine Street")
page = Page(ORDERS, (1024, 1600), orders=[purchase, sale, offer], escrows=[
    dict(SCENARIOS["03_seller_has_offer"]["escrows"][0], order_id=ORDER_ID + "@" + other_buyer),
    SCENARIOS["09_paid_seller"]["escrows"][0],
    SCENARIOS["08_paid_buyer_can_release"]["escrows"][0],
])
cards = ["\n".join(item.property("text") for item in page.items(card) if isinstance(item.property("text"), str))
         for card in named(page, "orderCard")]
assert len(cards) == 3
paid, = [texts for texts in cards if "Refund buyer" in texts]
assert "17 Oak Street" in paid and "19 Pine Street" not in paid
assert page.button("Approve release") and page.button("Accept")
page.click("Refund buyer")
assert page.shows("Refund the buyer?") and not page.user.calls
page.click("Yes, do it")
assert page.user.calls == [["escrowRequestRefund", ORDER_ID + "@" + BUYER]]
page.close()

page = Page(ORDERS, SIZE, enabled=False)
page.user.orders_failed = True
page.user.escrowsChanged.emit()
wait(300)
assert page.shows("Could not load orders") and not page.shows("No orders yet")
page.user.orders_failed = False
page.user.escrowsChanged.emit()
wait(300)
assert page.shows("No orders yet") and not page.shows("Could not load orders")
page.close()

page = Page(ORDERS, SIZE, enabled=False, **SCENARIOS["39_pending_excess"])
assert page.shows("1.25 XMR unlocked") and page.shows("2 XMR unconfirmed or locked")
assert page.shows("Do not refund") and not page.shows("Overpaid") and not page.shows("Paid in full")
hidden_payment(page)
page.close()

page = Page(ORDERS, SIZE, enabled=False, orders=[order("seller", option="Finalize", direct="waiting")])
assert page.shows("wallet and its node") and not page.shows("signed key")
page.close()

page = Page(ORDERS, SIZE, enabled=False, orders=[order("seller", option="Finalize", direct="node")])
assert page.shows("node is still syncing") and page.shows("Do not ship")
page.close()

for state, message in (("limit", "unpaid addresses"), ("reserved", "reserved"),
                       ("key", "signed key"), ("history", "payment history")):
    page = Page(ORDERS, SIZE, enabled=False, orders=[order("seller", option="Finalize", direct=state)])
    assert page.shows(message) and page.shows("No address sent"), state
    hidden_payment(page)
    page.close()

for state, message in (("waiting", "Wait for the seller"), ("conflict", "Conflicting addresses"),
                       ("legacy", "already paid")):
    page = Page(ORDERS, SIZE, enabled=False, orders=[order(option="Finalize", direct=state)])
    assert page.shows(message) and page.shows("Do not pay") and not page.shows(SELLER), state
    if state == "waiting":
        assert page.shows("come online") and page.shows("update")
        assert page.shows("signed key") and page.shows("sign in again") and page.shows("unpaid")
    hidden_payment(page)
    page.close()

for state, message in (("unpaid", "No payment"), ("partial", "Partial payment"),
                       ("pending", "confirmation or unlock"), ("paid", "Paid in full")):
    page = Page(ORDERS, SIZE, enabled=False, orders=[order("seller", option="Finalize", direct=state,
                received="1.250000000001", extra="0.000000000001" if state == "paid" else "")])
    assert page.shows(message), state
    if state == "paid":
        assert page.shows("Overpaid by 0.000000000001 XMR")
    hidden_payment(page)
    page.close()

page = Page(ORDERS, SIZE, dark=False, **SCENARIOS["31_direct_buyer"])
check_payment(page, ADDRESS, PAY_AMOUNT)
page.qr.requests.clear()
page.user.orders[0] = dict(page.user.orders[0], direct="conflict")  # stale pay fields must not keep the QR on screen
page.user.escrowsChanged.emit()
wait(300)
assert page.shows("Conflicting addresses")
hidden_payment(page)
page.close()

# Updating a live card must destroy the old QR and both copy buttons.
for state, label in (("partial", "Received"), ("sent-partial", "Sent")):
    row = dict(SCENARIOS["31_direct_buyer"]["orders"][0], direct=state, received="1.25", pay_amount="0.000000000003")
    page = Page(ORDERS, SIZE, orders=[row])
    assert page.shows(label + " 1.25 XMR. 0.000000000003 XMR left.")
    check_payment(page, ADDRESS, "0.000000000003")
    page.close()

for state, text in (("sent", "Payment sent. Don't pay again."), ("pending", "Paid in full. Waiting"),
                    ("paid", "Paid in full.")):
    page = Page(ORDERS, SIZE, **SCENARIOS["31_direct_buyer"])
    assert page.shows("Check with the seller before you pay.")
    page.qr.requests.clear()
    page.user.orders[0] = dict(page.user.orders[0], direct=state, payment_address=ADDRESS)
    page.user.escrowsChanged.emit()
    wait(300)
    assert page.shows(text) and not page.shows("Send exactly") and not page.shows("before you pay")
    hidden_payment(page)
    page.click("Details")
    assert page.shows(ADDRESS) and not page.button("Copy address") and not named(page, "paymentQr")
    page.close()

old = dict(SCENARIOS["31_direct_buyer"]["orders"][0], pay_address=SELLER)
page = Page(ORDERS, SIZE, orders=[old], enabled=False)
hidden_payment(page)
assert not page.shows(SELLER)
page.close()

raw = "1.250000000000"
direct = dict(SCENARIOS["31_direct_buyer"]["orders"][0], total=raw, pay_amount=raw)
page = Page(ORDERS, SIZE, orders=[direct])
assert page.shows("1.25 XMR") and not page.shows(raw)
check_payment(page, ADDRESS, raw)
page.close()

# A seller with escrow turned off never gets the offer, so the card must not tell them to wait for it.
TURN_ON = "Enable escrow in Settings, then sign in again."
for role, waiting in (("seller", "Wait for the buyer to open escrow."), ("buyer", "Open escrow to get started.")):
    for enabled in (True, False):
        page = Page(ORDERS, SIZE, orders=[order(role)], enabled=enabled)
        assert page.shows(waiting if enabled else TURN_ON), (role, enabled)
        assert not page.shows(TURN_ON if enabled else waiting), (role, enabled)
        page.close()

for name in ("07_deposit_too_small", "27_deposit_gone"):
    page = Page(ORDERS, SIZE, **SCENARIOS[name])
    page.click("Back up to see the address")
    page.click("I saved it")
    assert page.shows(ADDRESS) and not page.button("Copy amount"), name
    page.close()

# Disabled actions should not take up space. Each card has at most one primary button.
for name, scenario in SCENARIOS.items():
    if name[:2] not in ENABLED:
        continue
    page = Page(ORDERS, SIZE, **scenario)
    buttons = page.buttons()
    assert all(button.isEnabled() for button in buttons), name
    visible = [b.property("text") for b in buttons if b.property("text") in MONEY_BUTTONS]
    assert sorted(visible) == sorted(ENABLED[name[:2]]), name
    for card in named(page, "orderCard"):
        assert sum(bool(item.property("highlighted")) for item in page.items(card)) <= 1, name
    if name[:2] in ("08", "09", "16"):
        assert len(named(page, "orderCard")) == 1, name
        assert page.shows("1.25 XMR") and not page.shows("1.250000000000"), name
    if name == "16_settled":
        assert not page.shows("New")
    page.close()

# The same phase can acquire a different set of actions before the user responds.
page = Page(ORDERS, SIZE, **SCENARIOS["08_paid_buyer_can_release"])
assert not page.shows("0.00625")
page.click("Approve release")
assert page.shows("1.24375") and not page.shows("0.00625")
update(page, actions=["dispute"])
assert not page.button("Yes, do it") and not page.button("Approve release")
assert not page.user.calls
page.close()

# Leaving the page and coming back keeps the old copy alive underneath (StackView).
def shown_page(page):
    return next(i for i in page.items() if i.metaObject().indexOfProperty("backedUp") >= 0)


page = Page(ORDERS, SIZE, **SCENARIOS["06_ready_to_pay"])
component = QQmlComponent(page.engine, QUrl.fromLocalFile(str(ORDERS)))
covered = component.create()
assert covered, component.errorString()
covered.setParentItem(page.window.contentItem())
covered.setWidth(SIZE[0])
covered.setHeight(SIZE[1])
covered.setVisible(False)
page.click("Back up to see the address")
page.click("I saved it")
assert not page.button("I saved it") and page.shows(ADDRESS)
covered.deleteLater()
page.close()

# The seed must not open over whatever page the user went to before it arrived.
page = Page(ORDERS, SIZE, **SCENARIOS["06_ready_to_pay"])
button, left = page.button("Back up to see the address"), shown_page(page)
QMetaObject.invokeMethod(button, "clicked")  # does not process the queued answer yet
left.setVisible(False)
wait(120)
assert not page.button("I saved it")
left.setVisible(True)
wait(120)
assert not page.button("I saved it")
page.click("Back up to see the address")
assert page.button("I saved it")
page.close()
print("orders_test: ok")
