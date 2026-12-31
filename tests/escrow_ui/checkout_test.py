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
    point = row.mapToScene(QPointF(0, row.height() / 2)).toPoint()
    point.setX(page.window.width() - 70)  # Far enough right to miss the title.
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
            assert not page.button("Place order")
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
            page.click("I trust this seller and accept the risk")
            page.click("Place order")
            assert page.shows("Order placed.") and not page.shows(NOTE)
    finally:
        page.close()

# A second click at the same position must not place a duplicate order.
for option, risk, code in ((MULTISIG, "I accept that the money can be locked forever", 1),
                           (DIRECT, "I trust this seller and accept the risk", 2)):
    page = Page(CHECKOUT, (540, 640))
    page.click(option)
    page.click(risk)
    button = page.button("Place order")
    point = button.mapToScene(QPointF(button.width() / 2, button.height() / 2)).toPoint()
    page.click(risk)
    assert not button.isVisible() and not button.isEnabled()
    QTest.mouseClick(page.window, Qt.LeftButton, Qt.NoModifier, point)
    wait()
    assert not page.user.calls
    page.click(risk)
    page.click("Place order")
    assert not button.isVisible() and not button.isEnabled()
    QTest.mouseClick(page.window, Qt.LeftButton, Qt.NoModifier, point)
    wait()
    assert page.user.calls == [["createOrder", code]]
    if option == DIRECT:
        assert page.shows("come online") and page.shows("update") and page.shows("Do not pay")
    page.close()
print("checkout_test: ok")
