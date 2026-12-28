.pragma library

function preferredFiat(settingsVal, dialogCur, backend) {
    const cur = String(settingsVal || dialogCur || "USD").toUpperCase()
    return (cur !== "XMR" && backend.isSupportedCurrency(cur)) ? cur : "USD"
}

function toXmr(amount, currency, rates) {
    if (amount == null || !isFinite(amount) || amount < 0) return null
    const cur = String(currency || "USD").toUpperCase()
    if (cur === "XMR" || amount === 0) return amount
    const rate = rates.getXmrPrice(cur)
    return (rate > 0 && isFinite(rate)) ? (amount / rate) : null
}

// Rounds display up (ceiling) when truncated so shown XMR never understates payment.
function formatXmrInfo(val, maxDecimals) {
    const maxDec = Math.max(4, Math.min(12, maxDecimals || 12))
    if (val === 0) return { text: "0.0000", exact: "0.0000", rounded: false }
    const trim = function(s) { return s.replace(/(\.\d{4,}?)0+$/, "$1") }
    const neg = val < 0 ? "-" : ""
    // Preserve the shortest decimal when it already fits. For example,
    // (10000.000002).toFixed(12) would invent a trailing atomic unit.
    const magnitude = Math.abs(val)
    const parts = String(magnitude).split(".")
    const fraction = parts[1] || ""
    const full = magnitude >= 1 && magnitude < 1e21 && fraction.length <= maxDec
        ? parts[0] + "." + (fraction + "000000000000").slice(0, maxDec)
        : magnitude.toFixed(maxDec)
    const exact = neg + trim(full)
    const dispDec = magnitude >= 0.001 ? Math.min(6, maxDec) : maxDec
    if (dispDec >= maxDec) return { text: exact, exact: exact, rounded: false }
    const dot = full.indexOf(".")
    if (!/[1-9]/.test(full.slice(dot + 1 + dispDec))) {
        return { text: neg + trim(full.slice(0, dot + 1 + dispDec)), exact: exact, rounded: false }
    }
    const digits = (full.slice(0, dot) + full.slice(dot + 1, dot + 1 + dispDec)).split("")
    let carry = 1
    for (let i = digits.length - 1; i >= 0 && carry; --i) {
        const d = parseInt(digits[i], 10) + carry
        digits[i] = String(d % 10)
        carry = d >= 10 ? 1 : 0
    }
    const all = (carry ? "1" : "") + digits.join("")
    const split = all.length - dispDec
    return { text: neg + trim(all.slice(0, split) + "." + all.slice(split)), exact: exact, rounded: true }
}

function formatFiat(val, code, backend) {
    const upper = String(code || "USD").toUpperCase()
    const dec = backend.getCurrencyDecimals(upper)
    const rawSign = String(backend.getCurrencySign(upper) || "")
    const sign = rawSign.trim().toUpperCase() === upper ? "" : rawSign
    const minUnit = dec > 0 ? Math.pow(10, -dec) : 1
    return (val > 0 && val < minUnit)
        ? "< %1%2 %3".arg(sign).arg(minUnit.toFixed(dec)).arg(upper)
        : "%1%2 %3".arg(sign).arg(val.toFixed(dec)).arg(upper)
}

function resolvePrice(amount, currency, preferred, rates, backend) {
    if (amount == null || !isFinite(amount) || amount < 0) return { valid: false, hasXmr: false, primary: "", tooltip: "", fiatText: "", secondary: "", rateMissing: false, inXmr: false }
    const cur = String(currency || "USD").toUpperCase(), inXmr = cur === "XMR"
    const fiatCode = inXmr ? preferredFiat(preferred, "", backend) : cur
    const rate = amount === 0 ? 1 : rates.getXmrPrice(fiatCode)
    const conv = amount === 0 ? 0 : ((rate > 0 && isFinite(rate)) ? (inXmr ? amount * rate : amount / rate) : null)
    const xmrVal = inXmr ? amount : conv, fiatVal = inXmr ? conv : amount
    const rateMissing = amount !== 0 && conv === null
    const xmr = xmrVal !== null ? formatXmrInfo(xmrVal, backend.getCurrencyDecimals("XMR")) : null
    const fiatText = fiatVal !== null ? formatFiat(fiatVal, fiatCode, backend) : ""
    const secondary = rateMissing
        ? (inXmr ? qsTr("%1 rate unavailable").arg(fiatCode) : qsTr("XMR rate unavailable"))
        : (!fiatText ? "" : (fiatText.indexOf("< ") === 0 ? fiatText : ("≈ " + fiatText)))
    return {
        valid: true, hasXmr: xmrVal !== null, primary: xmr ? (xmr.text + " XMR") : fiatText,
        tooltip: (xmr && xmr.rounded) ? qsTr("Exact: %1 XMR").arg(xmr.exact) : "",
        fiatText: fiatText, secondary: secondary, rateMissing: rateMissing, inXmr: inXmr
    }
}

function cartErrorMessage(err, itemName, stock, backend, enums) {
    const label = itemName || qsTr("This item")
    if (err === enums.Full) return qsTr("Your cart is full (maximum %1 units).").arg(backend.getCartMaximumQuantity())
    if (err === enums.ItemOutOfStock) return qsTr("%1 is out of stock.").arg(label)
    if (err === enums.ItemQuantitySurpassed) {
        return stock > 0 ? qsTr("Only %1 left in stock for %2.").arg(stock).arg(label)
                         : qsTr("Requested quantity exceeds available stock.")
    }
    if (err === enums.SellerAddOwnItem) return qsTr("You cannot add your own listing to your cart.")
    if (err === enums.ItemQuantityNotSpecified) return qsTr("Quantity must be greater than zero.")
    if (err === enums.Missing) return qsTr("Cart is missing from database. Sign in again to reload.")
    if (err === enums.StockUnknown) return qsTr("Couldn't check the stock. Try again in a moment.")
    return qsTr("Could not update your cart. Sign in again to reload saved quantities.")
}
