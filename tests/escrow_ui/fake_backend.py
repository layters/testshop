"""Fake `User` and `Settings` context objects, mirroring the maps built by
UserManager::getOrders() / getEscrows(). No wallet, DHT or daemon involved."""

from pathlib import Path

from PyQt5.QtGui import QGuiApplication, QImage
from PyQt5.QtQuick import QQuickImageProvider
from PyQt5.QtQml import qmlRegisterType, qmlRegisterSingletonType
from PyQt5.QtCore import QObject, QTimer, QUrl, pyqtProperty, pyqtSignal, pyqtSlot

from scenarios import ADDRESS, SELLER


class CartListings(QObject):
    listingsChanged = pyqtSignal()

    def __init__(self, parent=None):
        super().__init__(parent)
        self.session = ""
        self.prices = {}
        self.items = []

    @pyqtProperty(str)
    def sessionKey(self):
        return self.session

    @sessionKey.setter
    def sessionKey(self, session):
        self.session = session

    @pyqtProperty("QStringList")
    def keys(self):
        return self.items

    @keys.setter
    def keys(self, keys):
        self.items = keys
        self.listingsChanged.emit()

    @pyqtProperty("QVariantMap", notify=listingsChanged)
    def listings(self):
        return {k: dict(product_name="Mug", listing_uuid=k, seller_id=k, quantity=6, price=self.prices.get(k, 0.1), currency="XMR")
                for k in self.items}

    @pyqtProperty("QVariantMap", notify=listingsChanged)
    def states(self):
        return {k: "ready" for k in self.items}


qmlRegisterType(CartListings, "neroshop.ListingsModel", 1, 0, "CartListings")
rates = QUrl.fromLocalFile(str(Path(__file__).with_name("Rates.qml").resolve()))
qmlRegisterSingletonType(rates, "neroshop", 1, 0, "CurrencyExchangeRatesProvider")
qmlRegisterSingletonType(rates, "neroshop.CurrencyExchangeRates", 1, 0, "CurrencyExchangeRates")


class ListingImage(QQuickImageProvider):
    def __init__(self):
        super().__init__(QQuickImageProvider.Image)

    def requestImage(self, key, size):
        image = QImage(8, 8, QImage.Format_RGB32)
        image.fill(0)
        return image, image.size()


class Backend(QObject):
    @pyqtSlot(str, result=str)
    def getDisplayNameByUserId(self, seller):
        return seller

    @pyqtSlot(str, result=bool)
    def isSupportedCurrency(self, currency):
        return currency in ("XMR", "USD")

    @pyqtSlot(str, result=int)
    def getCurrencyDecimals(self, currency):
        return 12 if currency == "XMR" else 2

    @pyqtSlot(str, result=str)
    def getCurrencySign(self, currency):
        return "$"

    @pyqtSlot(str)
    def copyTextToClipboard(self, text):
        QGuiApplication.clipboard().setText(text)


class WalletQr(QQuickImageProvider):
    """Fixtures for the two test addresses, encoded with qrcodegen ECC LOW like WalletQrProvider."""
    def __init__(self):
        super().__init__(QQuickImageProvider.Image)
        self.requests = []

    def requestImage(self, address, size):
        self.requests.append(address)
        name = {ADDRESS: "qr_address.png", SELLER: "qr_seller.png"}.get(address)
        image = QImage(str(Path(__file__).with_name(name))) if name else QImage()
        if not size.isEmpty():
            image = image.scaled(size)
        return image, image.size()


class Settings(QObject):
    def __init__(self, dark=True):
        super().__init__()
        self.dark = dark

    @pyqtSlot(str, result=bool)
    def getBool(self, key):
        return self.dark if key == "dark_theme" else False

    @pyqtSlot(str, result=str)
    def getString(self, key):
        return "PurpleDust" if key == "theme" else ""


class User(QObject):
    userChanged = pyqtSignal()
    userLogged = pyqtSignal()
    cartQuantityChanged = pyqtSignal()
    escrowsChanged = pyqtSignal()
    escrowBackupReady = pyqtSignal(str, str, arguments=["order_id", "seed"])

    def __init__(self, orders=(), escrows=(), enabled=True, failure="", refused=None, problem=""):
        super().__init__()
        self.orders, self.escrows = list(orders), list(escrows)
        self.enabled, self.failure = enabled, failure
        self.refreshes = 0
        self.orders_failed = False
        self.order_reads = 0
        self.choice = {"refused": refused or {}, "problem": problem}
        self.account = "Buyer"
        self.items = [dict(key="Oak", seller_id="Oak", quantity=2, name="Mug")]
        self.reply = None
        self.calls = []  # every state-changing call made by the page

    @pyqtProperty(bool, notify=userLogged)
    def logged(self):
        return bool(self.account)

    @pyqtSlot(result=str)
    def getId(self):
        return self.account

    @pyqtProperty("QVariantList", notify=cartQuantityChanged)
    def cartItems(self):
        return self.items

    @pyqtSlot(result=bool)
    def isEscrowEnabled(self):
        return self.enabled

    @pyqtSlot(result=bool)
    def isEscrowActive(self):
        return self.enabled or bool(self.escrows)

    @pyqtSlot(result=bool)
    def ordersFailed(self):
        return self.orders_failed

    @pyqtSlot(result="QVariantList")
    def getOrders(self):
        self.order_reads += 1
        return self.orders

    @pyqtSlot()
    def refreshEscrows(self):
        self.refreshes += 1

    @pyqtSlot(result="QVariantList")
    def getEscrows(self):
        return self.escrows

    @pyqtSlot(str, result=bool)
    def isEscrowPending(self, order_id):
        return any(e["order_id"] == order_id and e["pending"] for e in self.escrows)

    @pyqtSlot(str, result=str)
    def escrowError(self, order_id):
        return ""

    def _submit_shipping(self, method, content_id, *args):
        # A successful submit reserves the order before the queued change signal arrives.
        reason = self._call(method, content_id, *args)
        if not reason:
            self.orders = [dict(o, shippingBusy=True) if o.get("content_id") == content_id else o
                           for o in self.orders]
        return reason

    @pyqtSlot(str, str, result=str)
    def markAsShipped(self, content_id, tracking):
        return self._submit_shipping("markAsShipped", content_id, tracking)

    @pyqtSlot(str, result=str)
    def confirmReceived(self, content_id):
        return self._submit_shipping("confirmReceived", content_id)

    @pyqtSlot(str, result=str)
    def escrowBackup(self, order_id):
        seed = "restore height 3210000\n" + "0123456789abcdef" * 30
        QTimer.singleShot(0, lambda: self.escrowBackupReady.emit(order_id, seed))
        return ""

    @pyqtSlot(str, result=bool)
    def confirmOrder(self, order_id):
        self._call("confirmOrder", order_id)
        self.orders = [dict({k: v for k, v in o.items() if k != "unconfirmed"}, direct="waiting")
                       if o["id"] == order_id else o for o in self.orders]
        return True

    def _call(self, *call):
        self.calls.append(list(call))
        return self.failure

    @pyqtSlot(str, int, "QVariantList", result="QVariantMap")
    def checkout(self, shipping, option, reviewed):
        self._call("checkout", option)
        if self.reply:
            return self.reply(shipping, reviewed)
        code = "unknown" if self.failure else "ok"
        sellers = [dict(seller_id=item["seller_id"], code=code) for item in self.items]
        if not self.failure:
            self.items = []
            self.cartQuantityChanged.emit()
        return dict(code=code, sellers=sellers, changes=[])

    @pyqtSlot(result="QVariantMap")
    def getPaymentChoice(self):
        return self.choice

    @pyqtSlot(str, result=str)
    def escrowOpen(self, order_id):
        return self._call("escrowOpen", order_id)

    @pyqtSlot(str, result=str)
    def escrowAccept(self, order_id):
        return self._call("escrowAccept", order_id)

    @pyqtSlot(str, result=str)
    def escrowDecline(self, order_id):
        return self._call("escrowDecline", order_id)

    @pyqtSlot(str, result=str)
    def escrowApproveRelease(self, order_id):
        return self._call("escrowApproveRelease", order_id)

    @pyqtSlot(str, result=str)
    def escrowRequestRefund(self, order_id):
        return self._call("escrowRequestRefund", order_id)

    @pyqtSlot(str, result=str)
    def escrowOpenDispute(self, order_id):
        return self._call("escrowOpenDispute", order_id)

    @pyqtSlot(str, bool, result=str)
    def escrowRuleDispute(self, order_id, buyer_wins):
        return self._call("escrowRuleDispute", order_id, buyer_wins)

    @pyqtSlot(str, result=str)
    def escrowConfirmRuling(self, order_id):
        return self._call("escrowConfirmRuling", order_id)

    @pyqtSlot(str, result=str)
    def escrowCancelAttempt(self, order_id):
        return self._call("escrowCancelAttempt", order_id)
