#!/usr/bin/env python3
"""Exercise whole payment rows, consent and untrusted seller messages."""

import sys

from PyQt5.QtCore import QPointF, Qt
from PyQt5.QtGui import QGuiApplication
from PyQt5.QtTest import QTest

from render import CHECKOUT, DIRECT, ESCROW, MULTISIG, Page, wait

app = QGuiApplication(sys.argv[:1])


def click_row(page, label):
    row = page.button(label)
    row.forceActiveFocus()
    wait()
    point = row.mapToScene(QPointF(row.width() - 24, row.height() / 2)).toPoint()
    QTest.mouseClick(page.window, Qt.LeftButton, Qt.NoModifier, point)
    wait()


for dark in (True, False):
    page = Page(CHECKOUT, (540, 600), dark=dark)
    try:
        options = (ESCROW, MULTISIG, DIRECT)
        for option in (MULTISIG, DIRECT, MULTISIG):
            click_row(page, option)
            assert [o for o in options if page.button(o).property("checked")] == [option]
            consent, = [b for b in page.buttons() if "CheckBox" in b.metaObject().className()]
            assert not consent.property("checked"), "consent carried over from another payment method"
            assert not page.button("Place order").isEnabled()
            page.click(consent.property("text"))
            assert page.button("Place order").isEnabled()
        click_row(page, ESCROW)
        assert page.button(ESCROW).property("checked") and page.button("Place order").isEnabled()
        assert not page.user.calls
    finally:
        page.close()

message = '<b>Seller</b> does not accept this for "' + "Mug" * 70 + '".'
page = Page(CHECKOUT, (540, 600), refused={"Finalize": message})
try:
    labels = [item for item in page.items() if message in (item.property("text") or "")]
    assert labels, "message missing or shortened"
    assert all(item.property("textFormat") == 0 for item in labels)  # Text.PlainText
    assert not page.overflowing()
    assert not page.button(DIRECT).isEnabled()
    click_row(page, DIRECT)
    assert page.button(ESCROW).property("checked") and not page.user.calls
finally:
    page.close()

# Two mugs from Oak still mean one seller. Adding Pine creates two orders.
page = Page(CHECKOUT, (1280, 900))
try:
    page.click(DIRECT)
    assert page.field("riskAccepted").property("text") == "I trust this seller and accept the risk"
    page.user.items.append(dict(key="Pine", seller_id="Pine", quantity=1, name="Mug"))
    page.user.cartQuantityChanged.emit()
    wait(120)
    assert page.field("riskAccepted").property("text") == "I trust these sellers and accept the risk"
    assert page.button("Pay the sellers directly").property("checked")
    page.fill_address()
    page.click("I trust these sellers and accept the risk")
    assert page.shows("Order Summary") and page.shows("Combined total")
    page.click("Place orders")
    assert page.shows("2 orders placed.")
    assert page.shows("Go to Orders for each seller’s address and the exact amount to pay.")
finally:
    page.close()

# Without escrow, readiness errors arrive on submission, before any order is sent.
for code, message in (("node", "Connect your wallet to a node first."),
                      ("sync", "Wait for your wallet to finish syncing, then try again.")):
    page = Page(CHECKOUT, (1024, 600), enabled=False)
    try:
        page.user.reply = lambda shipping, reviewed: dict(code=code)
        page.click("I trust this seller and accept the risk")
        page.fill_address()
        page.click("Place order")
        assert page.field("checkoutFeedback").property("text") == message, code
    finally:
        page.close()

# With escrow off, say why the other options are missing, but not if the listing has none.
NOTE = "Escrow is turned off, so you can only pay the seller directly."
OTHER = 'not accepted for "Mug"'
for enabled, refused, expected in (
        (False, {}, True),
        (False, {"Escrow": "no arbiter is configured"}, True),
        (False, {"Escrow": "no arbiter is configured", "Multisig": OTHER}, True),
        (False, {"Escrow": OTHER}, True),
        (False, {"Escrow": OTHER, "Multisig": OTHER}, False),
        (False, {"Finalize": OTHER}, False),
        (True, {}, False)):
    page = Page(CHECKOUT, (540, 600), enabled=enabled, refused=refused)
    try:
        assert bool(page.shows(NOTE)) == expected, (enabled, refused)
        assert not page.overflowing()
        if expected:
            page.fill_address()
            page.click("I trust this seller and accept the risk")
            page.click("Place order")
            assert page.shows("Order placed.") and not page.shows(NOTE)
    finally:
        page.close()

# A second click at the same position must not place a duplicate order.
for option, risk, code in ((MULTISIG, "I accept that the money can be locked forever", 1),
                           (DIRECT, "I trust this seller and accept the risk", 2)):
    page = Page(CHECKOUT, (540, 640))
    page.fill_address()
    page.click(option)
    page.click(risk)
    button = page.button("Place order")
    point = button.mapToScene(QPointF(button.width() / 2, button.height() / 2)).toPoint()
    page.click(risk)
    assert button.isVisible() and not button.isEnabled()
    QTest.mouseClick(page.window, Qt.LeftButton, Qt.NoModifier, point)
    wait()
    assert not page.user.calls
    page.click(risk)
    page.click("Place order")
    assert not page.button("Place order")
    QTest.mouseClick(page.window, Qt.LeftButton, Qt.NoModifier, point)
    wait()
    assert page.user.calls == [["checkout", code]]
    if option == DIRECT:
        assert page.shows("come online") and page.shows("update") and page.shows("Do not pay")
    page.close()
print("checkout_test: ok")
