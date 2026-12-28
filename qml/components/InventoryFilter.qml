import QtQuick 2.12
// Snapshot the source once per inventory change. Query edits only filter local rows.
QtObject {
    id: inventoryFilter
    property var sourceRows: []
    property string query: ""
    property bool showOutOfStock: true
    readonly property string needle: query.trim().toLowerCase()
    readonly property var matches: filterRows(sourceRows, needle, showOutOfStock)
    property var picked: []
    property int revision: 0

    onQueryChanged: reset()
    onSourceRowsChanged: reset()
    onShowOutOfStockChanged: reset()

    function filterRows(rows, word, showAll) {
        var result = []
        for (var i = 0; rows && i < rows.length; ++i) {
            var row = rows[i]
            if (!row || (!showAll && !(Number(row.quantity) > 0)))
                continue
            var name = typeof row.product_name === "string" ? row.product_name : ""
            if (word.length === 0 || name.toLowerCase().indexOf(word) !== -1)
                result.push(row)
        }
        return result
    }
    function keys(rows) {
        var result = []
        var index = Object.create(null)
        for (var i = 0; i < rows.length; ++i) {
            var key = rows[i].key
            if (typeof key === "string" && key.trim() !== "" && !index[key]) {
                result.push(key)
                index[key] = true
            }
        }
        return {list: result, lookup: index}
    }
    readonly property var indexed: keys(matches)
    readonly property var visibleKeys: indexed.list
    function reset() {
        picked = []
        revision++
    }
    function toggle(key) {
        if (visibleKeys.indexOf(key) === -1) return
        var next = picked.slice()
        var i = next.indexOf(key)
        if (i === -1) next.push(key)
        else next.splice(i,1)
        picked = next
        revision++
    }
    function selectAll() {
        picked = visibleKeys.slice()
        revision++
    }
    function startReview() {
        return { rev: revision, items: picked.slice() }
    }
    function startRowReview(key) {
        if (typeof key !== "string" || !indexed.lookup[key]) return null
        return { rev: revision, rowKey: key, items: [key] }
    }
    // A change, even if immediately undone, invalidates the confirmation.
    function reviewedKeys(review) {
        if (!review || !review.items || review.rev !== revision) return []
        // Trash on a row must never include a separate checkbox selection.
        if (review.rowKey !== undefined) {
            if (!indexed.lookup[review.rowKey] || review.items.length !== 1 ||
                    review.items[0] !== review.rowKey) return []
            return [review.rowKey]
        }
        if (picked.length !== review.items.length) return []
        for (var i=0; i<picked.length; ++i) {
            if (review.items[i] !== picked[i] || !indexed.lookup[picked[i]])
                return []
        }
        return picked.slice()
    }
}
