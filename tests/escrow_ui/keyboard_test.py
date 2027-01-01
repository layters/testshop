#!/usr/bin/env python3
"""Drive checkout and order confirmations using only keyboard events."""

import sys

from PyQt5.QtCore import QEvent, Qt
from PyQt5.QtGui import QGuiApplication, QKeyEvent
from PyQt5.QtQml import QQmlEngine, QQmlExpression
from PyQt5.QtTest import QTest

from render import CHECKOUT, DIRECT, ESCROW, MULTISIG, ORDERS, Page, SCENARIOS, wait
from scenarios import order

app = QGuiApplication(sys.argv[:1])


def press(page, key, modifiers=Qt.NoModifier):
    QTest.keyClick(page.window, key, modifiers)
    wait(60)


def accessible(item, field):
    expression = QQmlExpression(QQmlEngine.contextForObject(item), item, "Accessible." + field)
    value, undefined = expression.evaluate()
    assert not undefined
    return value


def focused(page, label):
    item = page.window.activeFocusItem()
    assert item and item == page.button(label), (label, item and item.property("text"))
    assert accessible(item, "name").strip(), "No accessible name for " + label


def tab(page, label):
    press(page, Qt.Key_Tab)
    focused(page, label)


def open_by_key(page, label, key=Qt.Key_Space):
    for _ in page.buttons():
        press(page, Qt.Key_Tab)
        if page.window.activeFocusItem() == page.button(label):
            break
    focused(page, label)
    press(page, key)


page = Page(CHECKOUT, (540, 640))
fields = set()
for _ in range(14):
    press(page, Qt.Key_Tab)
    current = page.window.activeFocusItem()
    if current == page.button(ESCROW):
        break
    if current and current.objectName() in ("name", "address", "city", "state", "zip_code", "country"):
        fields.add(current.objectName())
        press(page, Qt.Key_1 if current.objectName() == "zip_code" else Qt.Key_A)
assert {"name", "address", "city", "zip_code", "country"} <= fields
focused(page, ESCROW)
tab(page, MULTISIG)
press(page, Qt.Key_Space)
assert page.button(MULTISIG).property("checked")
tab(page, DIRECT)
consent, = [b for b in page.buttons() if "CheckBox" in b.metaObject().className()]
tab(page, consent.property("text"))
press(page, Qt.Key_Space)
assert consent.property("checked") and not page.user.calls
tab(page, "Place order")
press(page, Qt.Key_Space)
wait(120)
assert page.user.calls == [["checkout", 1]]
page.close()

page = Page(ORDERS, (540, 640), **SCENARIOS["08_paid_buyer_can_release"])
open_by_key(page, "Approve release")
focused(page, "Go back")
tab(page, "Yes, do it")
tab(page, "Go back")
press(page, Qt.Key_Space)
assert not page.button("Yes, do it") and not page.user.calls
page.close()

sale = order("seller", option="Finalize", direct="paid", content_id="sale", canShip=True)
page = Page(ORDERS, (420, 640), orders=[sale])
open_by_key(page, "Mark as shipped")
editor = page.window.activeFocusItem()
assert editor.objectName() == "trackingEditor" and accessible(editor, "name")
tab(page, "Go back")
assert editor.property("text") == ""
tab(page, "Send update")
press(page, Qt.Key_Tab)
assert editor == page.window.activeFocusItem()
press(page, Qt.Key_Tab, Qt.ShiftModifier)
focused(page, "Send update")
press(page, Qt.Key_Tab)
editor.setProperty("text", "🚚" * 128 + "1")
for field in ("name", "description"):
    assert "Shorten" in accessible(editor, field) and "512" in accessible(editor, field)
assert not page.button("Send update").isEnabled()
press(page, Qt.Key_Backtab, Qt.ShiftModifier)
focused(page, "Go back")
press(page, Qt.Key_Tab)
assert editor == page.window.activeFocusItem()
editor.setProperty("text", "Post 123")
assert all("Shorten" not in accessible(editor, field) for field in ("name", "description"))
press(page, Qt.Key_Escape)
assert not page.user.calls and not page.button("Send update")
focused(page, "Mark as shipped")
press(page, Qt.Key_Space)
tab(page, "Go back")
tab(page, "Send update")
press(page, Qt.Key_Return)
assert page.user.calls == [["markAsShipped", "sale", ""]]
page.close()

purchase = order(option="Finalize", direct="paid", content_id="purchase", shippingStatus="shipped", canReceive=True)
page = Page(ORDERS, (420, 640), orders=[purchase])
open_by_key(page, "I received it")
focused(page, "Go back")
tab(page, "Confirm receipt")
press(page, Qt.Key_Escape)
assert not page.user.calls and not page.button("Confirm receipt")
focused(page, "I received it")
press(page, Qt.Key_Space)
tab(page, "Confirm receipt")
press(page, Qt.Key_Enter, Qt.KeypadModifier)
assert page.user.calls == [["confirmReceived", "purchase"]]
page.close()

# Holding Return opens the dialog but doesn't answer it. Details still opens and closes.
page = Page(ORDERS, (420, 640), orders=[purchase])
open_by_key(page, "I received it", Qt.Key_Return)
focused(page, "Go back")
QGuiApplication.sendEvent(page.window, QKeyEvent(QEvent.KeyPress, Qt.Key_Return, Qt.NoModifier, "", True))
wait(60)
focused(page, "Go back")
press(page, Qt.Key_Return)
assert not page.button("Go back") and not page.user.calls
details, = [b for b in page.buttons() if b.property("checkable") and b.property("text") == "Details"]
details.forceActiveFocus()
for shown in (True, False):
    press(page, Qt.Key_Return)
    assert details.property("checked") == shown
page.close()
print("keyboard_test: ok")
