#!/usr/bin/env python3
"""Renders the orders page and the checkout page offscreen with a fake backend,
saves screenshots and a report of the buttons offered in every state. Exits
with 1 if a check in check() fails.

    python3 tests/escrow_ui/render.py --out shots
    python3 tests/escrow_ui/render.py --large-fonts --out shots/large
"""

import argparse
import http.server
import json
import os
import runpy
import sys
import tempfile
import threading
from functools import lru_cache
from itertools import combinations, product
from pathlib import Path

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
os.environ.setdefault("QT_QUICK_BACKEND", "software")

from PyQt5 import pyrcc_main # Debian and Ubuntu: pyqt5-dev-tools
from PyQt5.QtCore import QPointF, QRectF, Qt, QTimer, QEventLoop, QUrl, qInstallMessageHandler
from PyQt5.QtGui import QGuiApplication
from PyQt5.QtQml import QQmlApplicationEngine, QQmlNetworkAccessManagerFactory
from PyQt5.QtNetwork import QNetworkAccessManager, QNetworkRequest
from PyQt5.QtTest import QTest

sys.path.insert(0, str(Path(__file__).parent))
from fake_backend import Backend, ListingImage, Settings, User, WalletQr
from scenarios import ADDRESS, ENABLED, MONEY_BUTTONS, PAY_AMOUNT, SCENARIOS, SELLER, escrow, order

ROOT = Path(__file__).resolve().parents[2]
ORDERS = ROOT / "qml/pages/subpages/OrdersPage.qml"
CHECKOUT = ROOT / "qml/pages/OrderCheckoutPage.qml"
ESCROW = "Escrow with an arbiter"
MULTISIG = "Escrow without an arbiter"
DIRECT = "Pay the seller directly"
HOST = """
import QtQuick 2.12
import QtQuick.Controls 2.12
import "%s" as NeroshopComponents

ApplicationWindow {
    id: host
    visible: true
    width: %d
    height: %d
    color: NeroshopComponents.Style.getColorsFromTheme()[0]
    Rectangle { anchors.fill: parent; color: host.color; z: -1 }
    Loader { objectName: "pageLoader"; anchors.fill: parent; source: "%s" }
}
"""

warnings = []


def wait(ms=80):
    loop = QEventLoop()
    QTimer.singleShot(ms, loop.quit)
    loop.exec_()


@lru_cache(maxsize=1)  # Keep the registered bytes alive while Qt still references them.
def load_resources():
    # Register the same fonts and QML resources as the desktop app.
    with tempfile.TemporaryDirectory(dir=Path(__file__).parent) as temp:
        resources = str(Path(temp) / "resources.py")
        if not pyrcc_main.processResourceFile([str(ROOT / "qml.qrc")], resources, False):
            raise RuntimeError("Cannot build qml.qrc")
        return runpy.run_path(resources)


class Page:
    def __init__(self, page, size, dark=True, network=None, listing=None, **backend):
        self.user, self.settings = User(**backend), Settings(dark)
        self.checkout = page == CHECKOUT
        load_resources()
        self.engine = QQmlApplicationEngine()
        self.engine.addImportPath("qrc:/assets/fonts")
        if self.checkout:
            self.engine.rootContext().setContextProperty("settingsDialog", {"currency": {"currentText": "USD"}})
            if listing is None:
                listing = ListingImage()
        if listing is not None:
            self.engine.addImageProvider("listing", listing)
        self.backend, self.qr = Backend(), WalletQr()
        self.engine.addImageProvider("wallet_qr", self.qr)
        if network:
            self.engine.setNetworkAccessManagerFactory(network)
        context = self.engine.rootContext()
        context.setContextProperty("Backend", self.backend)
        context.setContextProperty("User", self.user)
        context.setContextProperty("Settings", self.settings)
        host = HOST % (QUrl.fromLocalFile(str(ROOT / "qml/components")).toString(),
                       size[0], size[1], QUrl.fromLocalFile(str(page)).toString())
        self.engine.loadData(host.encode(), QUrl.fromLocalFile(tempfile.gettempdir() + "/Host.qml"))
        if not self.engine.rootObjects():
            raise RuntimeError("cannot load " + str(page))
        self.window = self.engine.rootObjects()[0]
        wait(120)

    def field(self, name):
        return next(item for item in self.items() if item.objectName() == name)

    def fill_address(self):
        fields = dict(name="Buyer", address="Test address", city="Portland", zip_code="97035", country="US")
        for name, value in fields.items():
            self.field(name).setProperty("text", value)

    def items(self, root=None):
        """Visible items, including popups (they live in the window overlay)."""
        root = root or self.window.contentItem()
        for child in root.childItems():
            if child.isVisible():
                yield child
                yield from self.items(child)

    def buttons(self):
        found = []
        for item in self.items():
            name = item.metaObject().className()
            if ("Button" in name or "CheckBox" in name) and item.property("text"):
                found.append(item)
        return found

    def button(self, text):
        for item in self.buttons():
            if item.property("text") == text:
                return item
        return None

    def shows(self, text):
        return any(text in item.property("text") for item in self.items() if isinstance(item.property("text"), str))

    def click(self, text):
        item = self.button(text)
        if item is None:
            raise AssertionError("no button " + repr(text))
        if self.checkout and item.isEnabled():
            item.forceActiveFocus()
            wait(20)
        centre = item.mapToScene(QPointF(item.width() / 2, item.height() / 2)).toPoint()
        QTest.mouseClick(self.window, Qt.LeftButton, Qt.NoModifier, centre)
        wait(120)

    def overflowing(self):
        """Texts that do not fit into the window."""
        cut = []
        for item in self.items():
            text = item.property("text")
            if not isinstance(text, str) or not text or item.childItems():
                continue
            right = item.mapToScene(QPointF(item.width(), 0)).x()
            if right > self.window.width() + 1 or item.property("truncated"):
                cut.append(text[:80])
        return cut

    def shot(self, path):
        wait(40)
        # QQuickWindow.grabWindow() returns nothing with the software renderer offscreen
        grab = self.window.contentItem().grabToImage()
        loop = QEventLoop()
        grab.ready.connect(loop.quit)
        QTimer.singleShot(5000, loop.quit)
        loop.exec_()
        if not grab.image().save(str(path)):
            raise RuntimeError("cannot save " + str(path))

    def close(self):
        self.window.close()
        self.engine.deleteLater()
        wait(20)


def check(report):
    """What the pages must guarantee, on top of being readable in the screenshots."""
    failed = []

    def expect(condition, message):
        if not condition:
            failed.append(message)

    for name, result in report.items():
        expect(not result["overflowing"], "%s: text does not fit: %s" % (name, result["overflowing"]))
        if name.startswith("orders_") and name[7:9] in ENABLED:
            enabled = sorted(text for text, on in result["buttons"] if on and text in MONEY_BUTTONS)
            expect(enabled == sorted(ENABLED[name[7:9]]), "%s: enabled %s" % (name, enabled))
        if "address_before" in result:
            expect(not result["address_before"], name + ": address shown before the backup")
            expect(result["address_after"], name + ": no address after the backup")
            expect(result["asked_to_pay"] == result["should_pay"], name + ": wrong request to pay")
        if name.startswith("click_"):
            if name.endswith("_confirmed"):
                expect(len(result["calls"]) == 1, "%s: calls %s" % (name, result["calls"]))
            else:
                expect(not result["calls_after_one_click"], name + ": acted without confirmation")
        if name.startswith("checkout_2of2_after_click"):
            expect(not result["calls_after_one_click"], name + ": 2-of-2 order without accepting the warning")
        if name.startswith("checkout_2of2_accepted"):
            expect(result["calls_after_one_click"] == [["checkout", 1]], name + ": order not placed")
        if name.startswith("checkout_") and "expected_calls" in result:
            expect(result["calls"] == result["expected_calls"], "%s: calls %s" % (name, result["calls"]))
        if "options" in result:
            expect(result["options"] == result["expected_options"], "%s: options %s" % (name, result["options"]))
        if "should_show" in result:
            expect(not result["missing"], "%s: does not show %s" % (name, result["missing"]))
    return failed


def large_fonts(record):
    def box(item):
        shown = QRectF(item.mapToScene(QPointF()), item.size())
        # Text scrolled out of a clipping parent isn't drawn, so it can't overlap anything.
        parent = item.parentItem()
        while parent:
            if parent.clip():
                shown = shown.intersected(QRectF(parent.mapToScene(QPointF()), parent.size()))
            parent = parent.parentItem()
        return shown

    orders = ("06_ready_to_pay", "13_dispute_arbiter", "26_money_stays_behind",
              "31_direct_buyer", "34_settled_ruling", "35_direct_wait", "36_direct_limit",
              "37_direct_key", "38_direct_reserved", "39_pending_excess")
    cases = {"orders_" + name: (ORDERS, SCENARIOS[name]) for name in orders}
    cases["orders_photo"] = (ORDERS, {"orders": [
        order(option="Finalize", direct="paid", total="184467.440737095516",
              counterparty_name="Kestrel " + "x"*80, items=[dict(key="tea", quantity=1, name="Tea")])]})
    cases["orders_ship"] = (ORDERS, {"orders": [
        order("seller", option="Finalize", direct="paid", content_id="sale", canShip=True)]})
    cases["orders_shipped"] = (ORDERS, {"orders": [
        order(option="Finalize", direct="paid", content_id="purchase", canReceive=True,
              shippingStatus="shipped", tracking="Parcel Post\nAA 1234 5678")]})
    cases["tracking_dialog"] = cases["orders_ship"]
    cases["receipt_dialog"] = cases["orders_shipped"]
    dialogs = {"tracking_dialog": "Mark as shipped", "receipt_dialog": "I received it"}
    cases["checkout"] = (CHECKOUT, {})
    for width, scale, dark, name in product((420, 540), (125, 150), (True, False), cases):
        key = f"{name}_{width}_{scale}_{'dark' if dark else 'light'}"
        path, scenario = cases[name]
        page = Page(path, (width, 640), dark=dark, **scenario)
        # Measure a modal separately from the page it covers.
        root = None
        if name in dialogs:
            page.click(dialogs[name])
            root = page.button("Go back").parentItem().parentItem()
            if name == "tracking_dialog":
                page.window.activeFocusItem().setProperty("text", "Parcel Post\nAA 1234 5678")
        items = list(page.items(root))
        # Scaling the whole window would leave the same space for each label.
        # Change the rendered text itself, including labels with fixed pixel sizes.
        labels = [i for i in items if i.property("text") and i.property("textFormat") is not None]
        for item in labels:
            font = item.property("font")
            if font.pixelSize() > 0:
                font.setPixelSize(round(font.pixelSize() * scale / 100))
            else:
                font.setPointSizeF(font.pointSizeF() * scale / 100)
            item.setProperty("font", font)
        wait()
        record(key, page)
        for item in labels:
            painted = item.property("paintedWidth") or item.property("contentWidth") or 0
            assert painted <= item.width() + 1, (key, item.property("text"), painted, item.width())
        buttons = page.buttons()
        if root:
            assert QRectF(0, 0, width, 640).contains(box(root)), key
            buttons = [b for b in buttons if b in items]
        for group in (labels, buttons):
            for a, b in combinations(group, 2):
                assert not box(a).intersects(box(b)), (key, a.property("text"), b.property("text"))
        for card in (i for i in page.items() if i.objectName() == "orderCard"):
            for item in page.items(card):
                if item.property("text") and not box(item).isEmpty():
                    assert box(card).contains(box(item)), (key, item.property("text"))
        page.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default="shots")
    parser.add_argument("--large-fonts", action="store_true", help="check narrow pages with 125%% and 150%% text")
    args = parser.parse_args()
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    qInstallMessageHandler(lambda mode, context, message: warnings.append(message))
    app = QGuiApplication(sys.argv[:1])
    report = {}

    def record(name, page):
        page.shot(out / (name + ".png"))
        report[name] = {
            "buttons": [[b.property("text"), b.isEnabled()] for b in page.buttons()],
            "overflowing": page.overflowing(),
        }

    if args.large_fonts:
        large_fonts(record)
        return finish(report, out, [])

    sizes = {"": (1024, 600), "_narrow": (540, 640)}
    for name, scenario in SCENARIOS.items():
        for suffix, size in sizes.items():
            page = Page(ORDERS, size, **scenario)
            record("orders_" + name + suffix, page)
            page.close()

    page = Page(ORDERS, (1024, 600), dark=False, **SCENARIOS["08_paid_buyer_can_release"])
    record("orders_light_theme", page)
    page.close()

    for scenario in ("06_ready_to_pay", "31_direct_buyer"):
        page = Page(ORDERS, (540, 640), dark=False, **SCENARIOS[scenario])
        if scenario.startswith("06"):
            page.click("Back up to see the address")
            page.click("I saved it")
        record("orders_" + scenario + "_light_narrow", page)
        page.close()
    page = Page(CHECKOUT, (540, 640), dark=False)
    record("checkout_light_narrow", page)
    page.close()

    # What a click on each dangerous action does (first click only)
    clicks = {
        "open": ("01_no_escrow_yet", "Open escrow (experimental)"),
        "accept": ("03_seller_has_offer", "Accept"),
        "release": ("08_paid_buyer_can_release", "Approve release"),
        "refund": ("09_paid_seller", "Refund buyer"),
        "dispute": ("08_paid_buyer_can_release", "Open dispute"),
        "rule_buyer": ("13_dispute_arbiter", "Rule for buyer"),
        "confirm_ruling": ("14_ruling_needs_confirm", "Confirm"),
        "accept_loss": ("26_money_stays_behind", "Confirm"),
        "decline": ("03_seller_has_offer", "Decline"),
        "failed_action": ("18_errors", "Approve release"),
    }
    for name, (scenario, button) in clicks.items():
        for suffix, size in sizes.items():
            page = Page(ORDERS, size, **SCENARIOS[scenario])
            page.click(button)
            record("click_" + name + suffix, page)
            report["click_" + name + suffix]["calls_after_one_click"] = list(page.user.calls)
            page.click("Yes, do it")
            record("click_" + name + suffix + "_confirmed", page)
            report["click_" + name + suffix + "_confirmed"]["calls"] = list(page.user.calls)
            page.close()

    # The address to pay is shown only after the escrow wallet was backed up
    for suffix, size in sizes.items():
        page = Page(ORDERS, size, **SCENARIOS["27_deposit_gone"])
        assert not page.shows(ADDRESS) and not page.button("Back up to see the address")
        assert not page.shows("Send exactly") and not page.shows("Send only the missing part")
        page.close()
        for name in ("06_ready_to_pay", "07_deposit_too_small", "19_two_of_two_warning"):
            page = Page(ORDERS, size, **SCENARIOS[name])
            before = page.shows(ADDRESS)
            page.click("Back up to see the address")
            record("backup_" + name + suffix, page)
            page.click("I saved it")
            record("backup_" + name + suffix + "_saved", page)
            asked = page.shows("Send exactly") or page.shows("Send only the missing part")
            report["backup_" + name + suffix].update(address_before=before, address_after=page.shows(ADDRESS),
                                                      asked_to_pay=asked, should_pay=True)
            if name.startswith("06"):
                assert any(i.objectName() == "orderAmount" and i.property("text") == "5000.000000000006 XMR" for i in page.items())
                texts = ["5000.000000000006 XMR", "2-of-3", "Send exactly 5000.000000000006 XMR"]
                report["backup_" + name + suffix + "_saved"].update(should_show=texts, missing=[t for t in texts if not page.shows(t)])
            page.close()

    for suffix, size in sizes.items():
        page = Page(CHECKOUT, size)
        record("checkout_2of3" + suffix, page)
        texts = ["0.5% of each fully funded order", "network fee"]
        report["checkout_2of3" + suffix].update(should_show=texts, missing=[t for t in texts if not page.shows(t)])
        page.click(MULTISIG)
        record("checkout_2of2" + suffix, page)
        assert not page.button("Place order").isEnabled()
        record("checkout_2of2_after_click" + suffix, page)
        report["checkout_2of2_after_click" + suffix]["calls_after_one_click"] = list(page.user.calls)
        page.fill_address()
        page.click("I accept that the money can be locked forever")
        page.click("Place order")
        record("checkout_2of2_accepted" + suffix, page)
        report["checkout_2of2_accepted" + suffix]["calls_after_one_click"] = list(page.user.calls)
        page.close()
        page = Page(CHECKOUT, size, enabled=False)
        page.fill_address()
        record("checkout_escrow_off" + suffix, page)
        assert page.shows("Direct payments have no escrow protection.")
        assert not page.button("Place order").isEnabled()
        page.click("Place order")
        assert not page.user.calls
        page.click("I trust this seller and accept the risk")
        page.click("Place order")
        assert page.shows("Order placed.") and not page.button("Place order")
        report["checkout_escrow_off" + suffix].update(calls=list(page.user.calls), expected_calls=[["checkout", 2]])
        page.close()

        page = Page(CHECKOUT, size, enabled=False, refused={"Finalize": 'not accepted for "Mug"'})
        record("checkout_escrow_required" + suffix, page)
        assert page.shows("Enable escrow in Settings, then sign in again.")
        assert not page.button("Place order").isEnabled()
        page.click("Place order")
        assert not page.user.calls
        page.close()

        # Which options can be picked, which one is picked first, and what a click on "Place order" does then
        no_escrow, no_multisig, direct = {"Escrow": 'not accepted for "Mug"'}, {"Multisig": 'not accepted for "Lamp"'}, {"Finalize": 'not accepted for "Mug"'}
        cases = {
            "all": ({}, "", [True, True, True], [["checkout", 0]]),
            "no_direct": (direct, "", [True, True, False], [["checkout", 0]]),
            "only_direct": ({**no_escrow, **no_multisig}, "", [False, False, True], []),
            "only_multisig": ({**no_escrow, **direct}, "", [False, True, False], []),
            "nothing": ({**no_escrow, **no_multisig, **direct}, "There is no payment option that works for everything in your cart. "
                        "Order from one seller at a time, or ask the seller to accept another option.", [False] * 3, []),
            "bad_listing": ({}, "A listing in your cart is not signed by its seller. Do not order it, remove it from your cart.", [False] * 3, []),
        }
        for name, (refused, problem, options, calls) in cases.items():
            page = Page(CHECKOUT, size, refused=refused, problem=problem)
            name = "checkout_options_" + name + suffix
            record(name, page)
            # The success screen replaces the choices. Check every reason while choosing.
            texts = [t for t in [problem, *refused.values()] if t]
            report[name].update(options=[on for text, on in report[name]["buttons"] if text in (ESCROW, MULTISIG, DIRECT)], expected_options=options,
                                should_show=texts, missing=[t for t in texts if not page.shows(t)])
            if calls:
                page.fill_address()
                page.click("Place order")
                assert page.shows("Order placed.") and not page.button("Place order")
            else:
                assert not page.button("Place order").isEnabled(), name
            report[name].update(calls=list(page.user.calls), expected_calls=calls)
            page.close()

        page = Page(CHECKOUT, size)
        page.fill_address()
        page.click(DIRECT)
        record("checkout_direct" + suffix, page)
        assert not page.button("Place order").isEnabled()  # nothing yet
        page.click("I trust this seller and accept the risk")
        page.click(ESCROW) # changing the option takes the consent back
        page.click(DIRECT)
        assert not page.button("Place order").isEnabled()  # still nothing
        page.click("I trust this seller and accept the risk")
        page.click("Place order")
        assert not page.button("Place order")  # already placed
        record("checkout_direct_placed" + suffix, page)
        texts = ["Order placed."]
        report["checkout_direct_placed" + suffix].update(calls=list(page.user.calls), expected_calls=[["checkout", 2]], should_show=texts,
                                                          missing=[t for t in texts if not page.shows(t)])
        page.close()
        page = Page(CHECKOUT, size, failure="unknown")
        page.fill_address()
        page.click("Place order")
        record("checkout_failed" + suffix, page)
        report["checkout_failed" + suffix].update(should_show=["couldn’t find out why"], missing=[] if page.shows("couldn’t find out why") else ["the reason"])
        page.close()

        for name, texts in {"31_direct_buyer": [ADDRESS, "Send exactly " + PAY_AMOUNT, PAY_AMOUNT + " XMR", "Direct"],
                            "32_direct_seller": [PAY_AMOUNT, "Partial payment received.", "Received 0.5 XMR."],
                            "33_fee_only_for_rulings": ["After a ruling", "receives 1.25 XMR"],
                            "03_seller_has_offer": ["receives 1.24375 XMR", "0.00625 XMR even without a dispute"],
                            "07_deposit_too_small": ["With the exact deposit", "Short deposits pay no arbiter fee"],
                            "13_dispute_arbiter": ["With the exact deposit", "0.001 XMR or more", "Smaller amounts and late payments can be lost", "network fee"]}.items():
            page = Page(ORDERS, size, **SCENARIOS[name])
            if name[:2] in ("31", "32"):
                assert not page.shows(SELLER)
                assert any(i.objectName() == "orderAmount" and i.property("text") == PAY_AMOUNT + " XMR" for i in page.items())
            else:
                assert not page.shows("With the exact deposit")
                page.click("Details")
                record("details_" + name + suffix, page)
            missing = [t for t in texts if not page.shows(t)] + (["no escrow button"] if name[0:2] in ("31", "32") and page.button("Open escrow (experimental)") else [])
            report["orders_" + name + suffix].update(should_show=texts, missing=missing)
            page.close()

    for suffix, size in sizes.items():
        page = Page(ORDERS, size, **SCENARIOS["08_paid_buyer_can_release"])
        page.click("Approve release")
        page.click("Go back")
        expect_nothing = list(page.user.calls)
        record("cancelled_release" + suffix, page)
        report["cancelled_release" + suffix]["calls"] = expect_nothing
        page.close()

    # Text of strangers is never rendered as markup: an <img> would call home, past Tor
    calls = []
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            calls.append(self.path)
            self.send_error(404)
        def log_message(self, *args):
            pass
    # Also run in sandboxes that forbid a loopback listener. In that case catch
    # requests at Qt's network boundary, before any bytes leave the process.
    class Monitor(QNetworkAccessManager):
        def createRequest(self, operation, request, data):
            if request.url().scheme() in ("http", "https"):
                calls.append(request.url().toString())
                request = QNetworkRequest(QUrl("data:,blocked"))
            return super().createRequest(operation, request, data)

    class Factory(QQmlNetworkAccessManagerFactory):
        def create(self, parent):
            self.manager = Monitor(parent)
            return self.manager

    network = None
    try:
        server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
    except PermissionError:
        server, network = None, Factory()
    if server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
    def markup(name):
        return 'x <img src="http://127.0.0.1:%d/%s">' % (server.server_port if server else 80, name)
    sale = dict(order("seller"), **{f: markup("order_" + f) for f in ("id", "status", "created_at", "shipping_address", "tracking")})
    offer = escrow("seller", stage="offered", **{f: markup(f) for f in ("title", "state", "error", "notice", "arbiter_id")})
    page = Page(ORDERS, (1024, 2200), network=network, orders=[sale],
                escrows=[offer, dict(offer, order_id="alarm", alarm=markup("alarm")),
                         dict(offer, order_id="active", stage="active", phase="funded", error="")])
    for button in page.buttons():
        if button.property("text") == "Details":
            button.toggle()
            button.toggled.emit()
    wait(400)
    for field in ("order_id", "order_status", "order_created_at", "order_shipping_address", "order_tracking", "title",
                  "state", "error", "notice", "arbiter_id", "alarm"):
        assert page.shows(markup(field)), field
    for item in page.items():
        if "<img" in str(item.property("text")):
            assert item.property("textFormat") == Qt.PlainText
    page.click("Decline")
    wait(400)
    page.close()
    if server:
        server.shutdown()
        server.server_close()

    return finish(report, out, calls)


def finish(report, out, calls):
    failures = check(report)
    failures += ["markup loaded " + path for path in calls]
    failures += [name + ": Go back still acted" for name, result in report.items()
                 if name.startswith("cancelled_") and result["calls"]]
    report["failed_checks"] = failures
    report["qml_warnings"] = sorted(set(warnings))
    (out / "report.json").write_text(json.dumps(report, indent=1))
    print("%d screenshots in %s" % (len(list(out.glob("*.png"))), out))
    failed = failures + [w for w in warnings if "Error" in w or "is not installed" in w or "Unable to assign" in w]
    for message in failed:
        print(message, file=sys.stderr)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
