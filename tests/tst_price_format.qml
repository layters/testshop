import QtQuick 2.12
import QtTest 1.2
import "../qml/components/PriceFormat.js" as Price

TestCase {
    name: "PriceFormat"

    function test_ceiling() {
        compare(Price.formatXmrInfo(10000.000002, 12).text, "10000.000002")
        compare(Price.formatXmrInfo(0.123456000001, 12).text, "0.123457")
        compare(Price.formatXmrInfo(0.999999999999, 12).text, "1.0000")
        compare(Price.formatXmrInfo(0.1 + 0.2, 12).text, "0.3000")
        compare(Price.formatXmrInfo(1e-12, 12).text, "0.000000000001")
        compare(Price.formatXmrInfo(123.707027267027, 12).exact, "123.707027267027")
    }

    function test_conversion() {
        const rates = { getXmrPrice: function(code) { return code === "EUR" ? 180 : 0 } }
        compare(Price.toXmr(90, "EUR", rates), 0.5)
        compare(Price.toXmr(1, "XMR", rates), 1)
        compare(Price.toXmr(5, "USD", rates), null)
        compare(Price.toXmr(null, "USD", rates), null)
        verify(!Price.resolvePrice(null, "USD", "USD", rates, {}).valid)
    }
}
