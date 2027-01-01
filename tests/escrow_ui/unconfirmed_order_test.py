#!/usr/bin/env python3
"""A direct order that is not known to have been sent offers no way to pay it, until the buyer says so."""

import sys

from PyQt5.QtGui import QGuiApplication

from render import ORDERS, Page
from scenarios import PAY_AMOUNT, SELLER, order

app = QGuiApplication(sys.argv[:1])

page = Page(ORDERS, (1024, 600), orders=[order(option="Finalize", total=PAY_AMOUNT, unconfirmed=True)])
assert page.shows("Not confirmed as sent. Do not pay.")
assert page.shows("Ask the seller if they have this order. Do not order it again yet.")
assert not page.shows("Send exactly") and not page.shows(SELLER) and not page.button("Copy address")
page.click("Seller has the order")
assert page.shows("Did the seller tell you they have this order? Pay only if they did.")
page.click("Go back")
assert not page.user.calls and not page.button("Copy address")
page.click("Seller has the order")
page.click("Yes, do it")
assert page.user.calls == [["confirmOrder", order()["id"]]], page.user.calls
assert page.shows("Wait for the seller") and not page.button("Copy address") and not page.shows(SELLER)
assert page.shows("come online") and page.shows("update")
assert not page.button("Seller has the order")
page.close()
print("unconfirmed_order_test: ok")
