#!/usr/bin/env python3
"""Drive checkout and an escrow confirmation using only keyboard events."""

import sys

from PyQt5.QtCore import Qt
from PyQt5.QtGui import QGuiApplication
from PyQt5.QtQml import QQmlEngine, QQmlExpression
from PyQt5.QtTest import QTest

from render import CHECKOUT, DIRECT, ESCROW, MULTISIG, ORDERS, Page, SCENARIOS, wait

app = QGuiApplication(sys.argv[:1])


def press(page, key):
    QTest.keyClick(page.window, key)
    wait(60)


def focused(page, label):
    item = page.window.activeFocusItem()
    assert item and item == page.button(label), (label, item and item.property("text"))
    expression = QQmlExpression(QQmlEngine.contextForObject(item), item, "Accessible.name")
    name, undefined = expression.evaluate()
    assert not undefined and name.strip(), "No accessible name for " + label


def tab(page, label):
    press(page, Qt.Key_Tab)
    focused(page, label)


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
for _ in page.buttons():
    press(page, Qt.Key_Tab)
    if page.window.activeFocusItem() == page.button("Approve release"):
        break
focused(page, "Approve release")
press(page, Qt.Key_Space)
focused(page, "Go back")
tab(page, "Yes, do it")
tab(page, "Go back")
press(page, Qt.Key_Space)
assert not page.button("Yes, do it") and not page.user.calls
page.close()
print("keyboard_test: ok")
