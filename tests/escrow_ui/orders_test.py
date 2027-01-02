#!/usr/bin/env python3
"""Exercise order cards, backup and payment controls against the fake backend."""

import json
import re
import sys

from PyQt5.QtCore import QMetaObject, QPointF, Qt, QThread, QUrl
from PyQt5.QtGui import QGuiApplication, QImage
from PyQt5.QtQuick import QQuickImageProvider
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
        assert orders.thirdStep(dict(role=row["role"], escrow=dict(done, hint="ruling"))) == "Dispute", text
        assert orders.thirdStep(dict(role=row["role"], escrow=dict(done, hint=""))) == ("Receive" if row is buyer else "Delivery"), text

# The seller reads a postal address, not the JSON that checkout saves.
saved = {"name": "Jack", "address": "12 Robot Street", "apt_number": "", "city": "Boston",
         "state": "Massachusetts", "zip_code": "02115"}
for address, shown in (
    (json.dumps(saved), "Jack\n12 Robot Street\nBoston, Massachusetts 02115"),
    (json.dumps(dict(saved, apt_number="Apt 4", state="", country="Canada")),
     "Jack\n12 Robot Street, Apt 4\nBoston, 02115\nCanada"),
    (json.dumps(dict(saved, name="Jack\nPaid \u202e")), "Jack Paid\n12 Robot Street\nBoston, Massachusetts 02115"),
    ("17 Oak Street", None), ("12", None), ("null", None), ("[]", None), ("{}", None), ('{"address":', None),
    (json.dumps(dict(saved, note="Ring twice")), None), (json.dumps(dict(saved, city=5)), None),
):
    assert orders.shippingText(address) == (shown or address), address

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

page = Page(ORDERS, SIZE, orders=[order("seller", shipping_address=json.dumps(saved))],
            escrows=SCENARIOS["09_paid_seller"]["escrows"])
assert page.shows("12 Robot Street\nBoston") and not page.shows("zip_code")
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
assert page.button("Approve release") and not page.button("Refund buyer")
assert not page.button("Approve release").property("highlighted") and page.shows("In escrow")
assert page.button("Sales (2)").property("attention") == 2
assert not page.button("Purchases (1)").property("attention") and not page.shows("needs attention")
page.click("Sales (2)")
cards = ["\n".join(item.property("text") for item in page.items(card) if isinstance(item.property("text"), str))
         for card in named(page, "orderCard")]
assert len(cards) == 2
paid, = [texts for texts in cards if "Refund buyer" in texts]
assert "17 Oak Street" in paid and "19 Pine Street" not in paid
assert not page.button("Approve release") and page.button("Accept")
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

# A stored order further along than Pending must not reuse stale payment fields
# or invite either party to open a new escrow.
for status in ("Processing", "Shipped", "Delivered", "Cancelled", "Expired", "Disputed"):
    direct = dict(SCENARIOS["31_direct_buyer"]["orders"][0], status=status)
    page = Page(ORDERS, SIZE, orders=[direct, order(order_id="another", status=status)])
    hidden_payment(page)
    assert not page.shows("Send exactly") and not page.button("Open escrow (experimental)"), status
    page.close()

# Count actual provider calls, including misses. Qt's image cache alone could
# hide a destroyed and re-created delegate, so keep the Image objects too.
class ListingPhotos(QQuickImageProvider):
    def __init__(self):
        super().__init__(QQuickImageProvider.Image)
        self.requests = []
        self.on_gui_thread = False

    def requestImage(self, key, size):
        self.on_gui_thread |= QThread.currentThread() == app.thread()
        self.requests.append(key)
        image = QImage()
        if key in ("id=tea&image_id=tea.png", "id=sale&image_id=tea.png", "id=cup&image_id=thumbnail.jpg"):
            image = QImage(42, 42, QImage.Format_RGB32)
            image.fill(Qt.green)
        return image, image.size()


def product(key, image=""):
    return dict(key=key, image=image, name="Tea", quantity=1)


photos = ListingPhotos()
rows = [order(order_id=str(i), content_id=str(i), option="Finalize", direct="paid",
              counterparty_name="Same shop", seller_id=SELLER + str(i), items=[item])
        for i, item in enumerate([product("tea", "tea.png"), product("cup", "missing.jpg"),
                                  product("pot", "broken.jpg"), product("none"),
                                  product("../tea", "tea.png"), product("tea", "x.jpg&image_id=a.png")])]
page = Page(ORDERS, (900, 1300), orders=rows, listing=photos)
assert not photos.on_gui_thread
assert sorted(photos.requests) == sorted(["id=tea&image_id=tea.png", "id=cup&image_id=missing.jpg",
                                         "id=cup&image_id=thumbnail.jpg", "id=pot&image_id=broken.jpg",
                                         "id=pot&image_id=thumbnail.jpg"]), photos.requests
assert len(named(page, "moneroIcon")) == len(rows)
for card in named(page, "orderCard"):
    amount, = [i for i in page.items(card) if i.objectName() == "orderAmount"]
    details, = [i for i in page.items(card) if i.objectName() == "detailsButton"]
    assert amount.property("lineCount") == 1
    assert amount.mapToItem(card, QPointF()).y() < details.mapToItem(card, QPointF()).y()
assert page.shows("Same shop …" + rows[0]["seller_id"][-6:])
assert page.shows("Same shop …" + rows[1]["seller_id"][-6:])
tiles = named(page, "orderPhoto")
assert len(tiles) == len(rows) and all(58 <= t.width() < 80 for t in tiles)
assert not any(t.property("isBroken") for t in tiles)  # a missing photo is no warning
assert sum(i.property("text") == "No photo" for i in page.items()) == 4
images = [child for tile in tiles for child in tile.childItems() if child.property("asynchronous")]
# Orders use the plain image. The one for full listings stays hidden.
assert sum(i.property("imageIndex") is None for i in images) == len(rows)
assert [i.property("imageIndex") for i in images if i.isVisible()] == [None, None]
changes = []
for child in images:
    child.visibleChanged.connect(lambda: changes.append("visibility"))
    child.sourceChanged.connect(lambda: changes.append("source"))
before = photos.requests[:]
for state in ("paid", "pending", "paid"):
    page.user.orders = [dict(row, direct=state) for row in rows]
    if state == "pending":
        page.user.orders[0].pop("counterparty_name")
    page.user.escrowsChanged.emit()
    wait()
    prefix = "Seller" if state == "pending" else "Same shop"
    assert page.shows(prefix + " …" + rows[0]["seller_id"][-6:])
    assert tiles == named(page, "orderPhoto") and not changes and photos.requests == before
    assert all(child.parentItem() in tiles for child in images)
page.click("Details")
assert page.shows("Seller " + rows[0]["seller_id"])
page.close()

photos = ListingPhotos()
sale = order("seller", content_id="sale", items=[product("sale")])
page = Page(ORDERS, (420, 1060), dark=False, orders=[sale], listing=photos)
assert page.shows("Buyer …" + BUYER[-6:]) and page.shows("No photo") and not photos.requests
tile, = named(page, "orderPhoto")
sale.update(counterparty_name="<b>Nora</b>\n\x00\x7f\x85\u202e\u2066\u2029" + "x"*300, items=[product("sale", "tea.png")])
page.user.escrowsChanged.emit()
wait()
assert named(page, "orderPhoto") == [tile] and photos.requests == ["id=sale&image_id=tea.png"], photos.requests
line, = named(page, "orderSubline")
assert line.property("textFormat") == Qt.PlainText and not line.property("truncated")
assert line.property("text").startswith("Buyer <b>Nora</b>" + " "*7 + "x"*12 + " …" + BUYER[-6:])
page.click("Details")
assert page.shows("Buyer " + BUYER) and not page.overflowing()
page.close()

photos = ListingPhotos()
page = Page(ORDERS, SIZE, listing=photos, escrows=[dict(SCENARIOS["13_dispute_arbiter"]["escrows"][0],
            counterparty_name="Private", items=[product("tea", "tea.png")])])
assert not named(page, "orderPhoto") and not photos.requests and not page.shows("Private")
page.close()

# Malformed rows cannot hide valid neighbours or turn the product title into markup.
name = "<b>Tea</b>\n\x7f\x85\u2028\u2029\u202e\u2066" + "x" * 300
page = Page(ORDERS, (420, 900), orders=[order(items=[
    None, {"key": "a", "quantity": "<b>1</b>"}, {"key": "b", "quantity": 2**40},
    {"key": "c", "name": name, "quantity": 3}, {"key": "d", "quantity": 1}])])
page.click("Details")
assert page.shows("+1 more") and not named(page, "orderSubline")[0].property("truncated")
assert page.shows("Qty 4") and page.shows("×3") and page.shows("Item d (unavailable)")
labels = [i for i in page.items() if str(i.property("text")).startswith("<b>Tea")]
assert len(labels) == 2 and all(i.property("textFormat") == Qt.PlainText and
                                len(i.property("text")) <= 172 for i in labels)
assert all(i.property("text").startswith("<b>Tea</b>" + " " * 7 + "x" * 142 + "…") for i in labels)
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
    assert page.shows("Payment address ready.") and page.shows("Check with the seller before you pay")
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

page = Page(ORDERS, SIZE, **SCENARIOS["07_deposit_too_small"])
page.click("Back up to see the address")
page.click("I saved it")
assert page.shows(ADDRESS) and not page.button("Copy amount")
page.qr.requests.clear()
update(page, **SCENARIOS["27_deposit_gone"]["escrows"][0])
assert page.shows("Do not ship or pay again")
hidden_payment(page)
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
# Funding is not proof of delivery. A real confirmation still needs attention.
for mode in ("2-of-2", "2-of-3"):
    row = dict(SCENARIOS["08_paid_buyer_can_release"]["escrows"][0], mode=mode, notice="Both people must sign." if mode == "2-of-2" else "")
    page = Page(ORDERS, SIZE, escrows=[row])
    assert page.shows("only after your order arrives") and not page.shows("Action needed")
    assert not page.shows("needs attention") and not page.button("Approve release").property("highlighted")
    update(page, needs_confirmation=True, phase="refunding")
    assert page.shows("1 needs attention") and page.button("Confirm").property("highlighted")
    update(page, error="Check your connection.")
    assert not page.button("Confirm").property("highlighted")
    page.close()

for case in ("25_signed_refund", "27_deposit_gone", "30_paid_out_unconfirmed"):
    row = SCENARIOS[case]["escrows"][0]
    page = Page(ORDERS, SIZE, escrows=[dict(row, error="Wallet unavailable.")])
    assert page.shows(row["state"]) and page.shows("Wallet unavailable.")
    update(page, pending=True)
    assert page.shows(row["state"]) and page.shows("Wallet unavailable.")
    hidden_payment(page)
    page.close()

page = Page(ORDERS, SIZE, **SCENARIOS["17_setup_stopped"])
assert page.shows("Alert") and page.shows("Closed (1)") and not page.shows("needs attention")
page.close()

# Both tabs advertise work, including a warning with no primary action.
arbiter = SCENARIOS["13_dispute_arbiter"]["escrows"][0]
page = Page(ORDERS, (420, 800), orders=[order()], escrows=[arbiter])
assert page.button("Purchases (1)").property("attention") == page.button("Arbiter (1)").property("attention") == 1
assert page.button("Open escrow (experimental)") and not page.overflowing()
page.click("Arbiter (1)")
assert page.shows("Buyer …" + BUYER[-6:]) and page.button("Rule for buyer")
update(page, phase="awaiting_deposit", actions=[], notice="Check your wallet.")
assert page.button("Arbiter (1)").property("attention") == 1 and page.shows("Check your wallet.")
page.close()

for row in (arbiter, escrow("seller", mode="2-of-2", phase="funded", hint="ship")):
    page = Page(ORDERS, (540, 900), escrows=[row])
    assert not named(page, "roleToggleBar") and page.shows("Buyer …" + BUYER[-6:])
    assert page.shows("Back up this escrow wallet") and not page.shows("Receive")
    page.click("Back up")
    page.click("I saved it")
    assert not page.shows("Back up this escrow wallet") and not page.button("Back up")
    page.click("Details")
    assert page.button("Back up") and page.shows("Buyer " + BUYER)
    page.close()

page = Page(ORDERS, SIZE, orders=[order("seller", option="Multisig")])
assert page.shows("Multisig · 2-of-2") and page.shows("Delivery") and not page.shows("Receive")
page.close()
page = Page(ORDERS, (420, 800), **SCENARIOS["31_direct_buyer"])
field, = named(page, "paymentAddress")
assert field.property("lineCount") <= 3 and field.width() > 300
page.close()

# Measure the painted step number and check mark against their own circles.
def luminance(color):
    def linear(c):
        return c / 12.92 if c <= .04045 else ((c + .055) / 1.055) ** 2.4
    return sum(w * linear(c) for w, c in zip((.2126, .7152, .0722), color.getRgbF()))


for dark in (False, True):
    for case, symbol in (("13_dispute_arbiter", "3"), ("34_settled_ruling", "✓")):
        page = Page(ORDERS, SIZE, dark=dark, **SCENARIOS[case])
        label = [i for i in page.items() if i.property("text") == symbol][-1]
        assert named(page, "orderCard")[0].property("stepAlert") == (symbol == "3")
        low, high = sorted(luminance(i.property("color")) for i in (label, label.parentItem()))
        assert (high + .05) / (low + .05) >= 4.5
        page.close()

# A content key follows the same order even if two conflicting versions swap places.
pair = [order(option="Finalize", content_id=k, direct="conflict", items=[dict(key=k, name=k, quantity=1)])
        for k in ("Tea", "Coffee")]
page = Page(ORDERS, (540, 900), orders=pair)
assert page.shows("2 orders") and page.shows("Tea") and page.shows("Coffee")
page.click("Details")
def expanded_title():
    card, = [c for c in named(page, "orderCard") if c.property("expanded")]
    return card.property("titleText")
title = expanded_title()
page.user.orders.reverse()
page.user.escrowsChanged.emit()
wait()
assert expanded_title() == title and len(named(page, "orderCard")) == 2
page.close()

# A direct record cannot take the session from the escrow record with the same ID.
page = Page(ORDERS, (640, 900), orders=[order(), pair[0]], escrows=SCENARIOS["08_paid_buyer_can_release"]["escrows"])
assert len(named(page, "orderCard")) == 2 and page.button("Approve release") and page.shows("Tea")
page.close()

# Direct and unopened escrow decisions must expire too.
for row, label in ((order(option="Finalize", unconfirmed=True), "Seller has the order"),
                   (order(), "Open escrow (experimental)")):
    page = Page(ORDERS, SIZE, orders=[dict(row, content_id="original")])
    page.click(label)
    if row.get("unconfirmed"):
        page.user.orders[0].update(direct="conflict", unconfirmed=False)
    else:
        page.user.orders[0].update(status="Cancelled")
    page.user.escrowsChanged.emit()
    wait(200)
    assert page.shows("changed while you were deciding") and not page.button("Yes, do it") and not page.user.calls
    page.close()

# Retain focus while the chosen action exists, even when another action disappears.
page = Page(ORDERS, SIZE, **SCENARIOS["08_paid_buyer_can_release"])
release = page.button("Approve release")
release.forceActiveFocus(Qt.TabFocusReason)
update(page, actions=["release"])
assert page.window.activeFocusItem() == release
update(page, actions=[])
assert page.window.activeFocusItem() == page.button("Details")
page.close()

# Use object identity and viewport coordinates, not just an equal button label.
page = Page(ORDERS, (630, 630), orders=[order(order_id=str(i), content_id=str(i)) for i in range(50)])
view, = named(page, "ordersList")
view.positionViewAtIndex(30, 0)
wait()
button = next(b for b in page.buttons() if b.property("text").startswith("Open escrow")
              and 0 < b.mapToItem(view, QPointF()).y() < view.height() - b.height())
button.forceActiveFocus(Qt.TabFocusReason)
y = button.mapToItem(view, QPointF()).y()
for change in ("same", "insert", "message"):
    if change == "insert":
        page.user.orders.append(order(order_id="new", created_at="2027-01-01"))
    if change == "message":
        next(i for i in page.items() if hasattr(i, "headline")).setProperty("escrowMessage", "Check your wallet.")
    page.user.escrowsChanged.emit()
    wait(180)
    assert page.window.activeFocusItem() == button and button.mapToItem(view, QPointF()).y() == y, change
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
