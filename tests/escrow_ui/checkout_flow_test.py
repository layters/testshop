#!/usr/bin/env python3
"""Exercise the real checkout page against controlled replies, without a wallet."""

import json
import sys

from PyQt5.QtCore import QObject, QPointF, Qt, QUrl, qInstallMessageHandler
from PyQt5.QtGui import QGuiApplication
from PyQt5.QtQml import QQmlEngine, qmlRegisterType
from PyQt5.QtTest import QTest

from render import CHECKOUT, DIRECT, Page, wait

app = QGuiApplication(sys.argv[:1])
qmlRegisterType(QObject, "neroshop.Enums", 1, 0, "Enum")  # Imported by CartPage.
messages = []
qInstallMessageHandler(lambda _, context, text: messages.append(text))
page = Page(CHECKOUT, (1280, 900))
user = page.user
field = page.field
loader = field("pageLoader")


def checkout():
    return loader.property("item")


def click_twice(update=None):
    button = field("placeOrder")
    point = button.mapToScene(QPointF(button.width() / 2, button.height() / 2)).toPoint()
    QTest.mouseClick(page.window, Qt.LeftButton, Qt.NoModifier, point)
    assert checkout().property("busy") and not button.isEnabled()
    if update:
        update()
    QTest.mouseClick(page.window, Qt.LeftButton, Qt.NoModifier, point)
    checkout().submit()  # A second path to the same action must also be guarded.
    wait(180)
    assert not checkout().property("busy")
    if checkout().property("result") == "changed":
        assert not button.isEnabled(), "A double-click could accept the updated price"
    wait(app.styleHints().mouseDoubleClickInterval())


def visit(path):
    loader.setProperty("source", QUrl.fromLocalFile(str(path)))
    wait(120)


# Resize the same live delegates across the stacked layout breakpoint.
for width in (1025, 1024, 800, 1024, 1025, 1280, 1024):
    page.window.resize(width, 900 if width == 1280 else 600)
    wait()
    assert checkout().property("stacked") == (width <= 1024)
loops = [text for text in messages if "Binding loop" in text]
assert not loops, loops

page.fill_address()
field("name").setProperty("text", "  ")
page.click("Place order")
assert not user.calls and page.shows("Required")

# The encryption limit is measured in UTF-8 bytes, not characters.
page.fill_address()
field("address").setProperty("text", "€" * 314)
page.click("Place order")
assert not user.calls and checkout().property("addressTooLong")

# Returning from the cart keeps the payment choice but asks for consent again.
private = "address-canary-42"
page.fill_address()
field("address").setProperty("text", private)
page.click(DIRECT)
page.click("I trust this seller and accept the risk")
cart = CHECKOUT.with_name("CartPage.qml")
visit(cart)
assert loader.property("item").property("canCheckout")
visit(CHECKOUT)
assert field("address").property("text") == private
assert page.button(DIRECT).property("checked") and not field("riskAccepted").property("checked")

# Signing out must clear the draft even while checkout is closed.
visit(cart)
user.account = ""
user.userLogged.emit()
user.account = "Buyer"
user.userLogged.emit()
visit(CHECKOUT)
assert not field("address").property("text")

# A cart change before dispatch cancels the review, even for the same buyer.
page.fill_address()
checkout().submit()
user.cartQuantityChanged.emit()
wait(180)
assert not user.calls and not checkout().property("busy")

# Switching accounts while the submit timer is pending cancels the operation.
page.fill_address()
checkout().submit()
assert checkout().property("busy")
user.account = "Other"
user.userChanged.emit()
wait(180)
assert not user.calls and not field("address").property("text")


def stale_reply(shipping, reviewed):
    user.account = "Buyer"
    user.userChanged.emit()
    return dict(code="ok", sellers=[dict(seller_id="Oak", code="ok")], changes=[])


user.reply = stale_reply
page.fill_address()
click_twice()
assert len(user.calls) == 1 and checkout().property("result") != "ok"
assert not field("address").property("text")

# Both price and stock changed. The next call must use the new numbers.
reviews = []
addresses_match = []


def changed_then_partial(shipping, reviewed):
    addresses_match.append(json.loads(shipping)["address"] == private)
    reviews.append({item["key"]: item for item in reviewed})
    if len(reviews) == 1:
        change = dict(key="Oak", price=0.25, currency="XMR", quantity=4)
        return dict(code="changed", changes=[change], sellers=[])
    if len(reviews) == 3:
        return dict(code="unknown", message=private, changes=[], sellers=[])
    user.items = [item for item in user.items if item["seller_id"] == "Pine"]
    user.cartQuantityChanged.emit()
    return dict(code="partial", changes=[], sellers=[
        dict(seller_id="Oak", code="ok"), dict(seller_id="Pine", code="unknown")])


user.reply = changed_then_partial
user.items.append(dict(key="Pine", seller_id="Pine", quantity=1, name="Mug"))
user.cartQuantityChanged.emit()
wait(120)
page.fill_address()
field("address").setProperty("text", private)


def reprice():
    # The request must describe the prices at click time, even if a quote
    # changes while Qt is painting the busy button.
    model = QQmlEngine.contextForObject(field("placeOrder")).contextProperty("listings")
    model.prices["Oak"] = 0.25
    model.listingsChanged.emit()


click_twice(reprice)
assert len(reviews) == 1 and reviews[0]["Oak"]["price"] == 0.1
assert checkout().property("result") == "changed" and page.shows("0.2500 XMR")
assert page.shows("6 → 4") and page.shows("0.6000 XMR")
click_twice()
assert len(reviews) == 2 and reviews[1]["Oak"]["price"] == 0.25
assert reviews[1]["Oak"]["stock"] == 4 and reviews[1]["Oak"]["quantity"] == 2
assert checkout().property("result") == "partial"
feedback = field("checkoutFeedback").property("text")
assert "Oak · Order placed" in feedback and "Pine · In cart" in feedback and private not in feedback
assert all(addresses_match) and field("address").property("text") == private
click_twice()
assert len(reviews) == 3 and set(reviews[-1]) == {"Pine"}
assert private not in field("checkoutFeedback").property("text")
user.reply = None
click_twice()
assert checkout().property("result") == "ok"
visit(cart)
visit(CHECKOUT)
assert page.shows("Your cart is empty") and not page.button("Place order")
user.items.append(dict(key="Oak", seller_id="Oak", name="Mug", quantity=1))
visit(cart)
visit(CHECKOUT)
assert not field("address").property("text")
page.close()
assert all(private not in text for text in messages), "Address leaked in Qt messages"
errors = sorted(set(text for text in messages if "Error" in text or "Unable to assign" in text))
assert not errors, errors
print("checkout_flow_test: ok")
