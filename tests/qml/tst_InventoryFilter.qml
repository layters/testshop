import QtQuick 2.12
import QtTest 1.2
import "../../qml/components" as Components

TestCase {
    name: "InventoryFilter"
    Components.InventoryFilter { id: inventory }

    function init() {
        inventory.query = ""
        inventory.showOutOfStock = true
        inventory.sourceRows = [
            { key: "tea", product_name: "Tea", quantity: 2 },
            { key: "blue", product_name: "Blue mug", quantity: 3 },
            { key: "clay", product_name: "Mug [S]", quantity: 0 },
            { key: "red", product_name: "Blue mug", quantity: 10 }
        ]
        inventory.reset()
    }

    function test_names() {
        inventory.query = "  MUG  "
        compare(inventory.visibleKeys, ["blue", "clay", "red"])
        inventory.query = "[S]"
        compare(inventory.visibleKeys, ["clay"])
        inventory.query = ".*"
        compare(inventory.matches.length, 0)
        inventory.query = "   "
        compare(inventory.visibleKeys, ["tea", "blue", "clay", "red"])
    }

    function test_filterIntersection() {
        inventory.showOutOfStock = false
        inventory.query = "mug"
        compare(inventory.visibleKeys, ["blue", "red"])
        inventory.query = ""
        compare(inventory.visibleKeys, ["tea", "blue", "red"])
        compare(inventory.sourceRows.length, 4)
        compare(inventory.sourceRows[2].quantity, 0)
    }

    function test_onlyMatchingKeys() {
        inventory.toggle("tea")
        inventory.query = "mug"
        compare(inventory.picked, [])
        inventory.toggle("tea")
        compare(inventory.picked, [])
        inventory.selectAll()
        inventory.toggle("clay")
        compare(inventory.reviewedKeys(inventory.startReview()), ["blue", "red"])
        inventory.showOutOfStock = false
        compare(inventory.picked, [])
    }

    function test_cancelStaleRemoval() {
        inventory.selectAll()
        var original = inventory.startReview()
        inventory.query = "tea"
        inventory.query = ""
        inventory.selectAll()
        compare(inventory.reviewedKeys(original), [])

        var beforeToggle = inventory.startReview()
        inventory.showOutOfStock = false
        compare(inventory.reviewedKeys(beforeToggle), [])

        inventory.toggle("blue")
        var beforeRefresh = inventory.startReview()
        inventory.sourceRows = [{ key: "other", product_name: "Blue mug", quantity: 2 }]
        compare(inventory.visibleKeys, ["other"])
        compare(inventory.picked, [])
        compare(inventory.reviewedKeys(beforeRefresh), [])
    }

    function test_selectionChanged() {
        inventory.toggle("blue")
        var prior = inventory.startReview()
        inventory.toggle("blue")
        inventory.toggle("blue")
        compare(inventory.reviewedKeys(prior), [])
        var copy = inventory.startReview()
        copy.items[0] = "red"
        compare(inventory.reviewedKeys(copy), [])
        compare(inventory.picked, ["blue"])
    }

    function test_singleRowDoesNotIncludeCheckedRows() {
        inventory.toggle("blue")
        inventory.toggle("red")
        var one = inventory.startRowReview("tea")
        compare(inventory.reviewedKeys(one), ["tea"])
        compare(inventory.picked, ["blue", "red"])
        compare(inventory.reviewedKeys(inventory.startReview()), ["blue", "red"])
        one.items[0] = "blue"
        compare(inventory.reviewedKeys(one), [])
    }

    function test_singleRowMustRemainVisibleAndCurrent() {
        inventory.showOutOfStock = false
        compare(inventory.startRowReview("clay"), null)
        compare(inventory.startRowReview("unknown"), null)
        compare(inventory.startRowReview(undefined), null)
        var one = inventory.startRowReview("tea")
        inventory.query = "blue"
        inventory.query = ""
        compare(inventory.reviewedKeys(one), [])
        one = inventory.startRowReview("tea")
        inventory.sourceRows = [{key: "tea", product_name: "Tea", quantity: 1}]
        compare(inventory.reviewedKeys(one), [])
        compare(inventory.reviewedKeys(inventory.startRowReview("tea")), ["tea"])
    }

    function test_emptyAndInvalidRows() {
        inventory.sourceRows = []
        inventory.selectAll()
        compare(inventory.picked, [])
        compare(inventory.reviewedKeys(null), [])

        inventory.sourceRows = [null, {}, {key: "  "}, {key: "a"}, {key: "a"}]
        inventory.selectAll()
        compare(inventory.picked, ["a"])
        inventory.query = "mug"
        compare(inventory.matches.length, 0)
    }
}
