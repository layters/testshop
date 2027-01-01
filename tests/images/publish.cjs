// Run the submit handler with inert form controls, independently of Qt.
const fs = require('node:fs')
const vm = require('node:vm')
const qml = fs.readFileSync('qml/components/ProductDialog.qml', 'utf8')
const submit = qml.split('id: listProductButton')[1].split('onClicked: {')[1].split(/\n\s*}\s*}\s*}\s*}/)[0]
const handler = new vm.Script('(function () {' + submit + '\n})()')

function submitProduct(statuses, pending = -1, key = 'a'.repeat(64)) {
    const price = '12.50'
    const calls = []
    const images = statuses.map((status, i) => ({ status, source: 'photo' + i, request: pending === i ? 'pending' : '', prepared: status === 1 ? {id:i, name:'prepared' + i} : null }))
    const field = { text: '', currentText: 'New', find: () => 0, reset() {} }
    const form = {
        qsTr: text => text,
        productNameField: { text: 'Blue shirt' }, productPriceField: { text: price },
        productDescriptionEdit: { text: 'Cotton' }, productQuantityField: { text: '5' },
        currencyBox: { currentText: 'USD' }, productConditionBox: field, productWeightField: field,
        productCodeField: field, productCategoryBox: field, quantityPerOrderField: field,
        productTagsField: { tags: () => [], clearTags() {} }, subCategoryRepeater: { count: 0 },
        productLocationBox: { currentText: 'Paris', contentItem: { text: 'Paris' }, model: ['Paris'], find: () => 0 },
        variationsPopup: { buildVariantsForCpp: () => [] },
        deliveryOptionsRepeater: { itemAt: () => ({ checked: false }) },
        shippingCostsItem: { getShippingCosts: () => [] }, customRatesItem: { getCustomRates: () => [] },
        Image: { Null: 0, Ready: 1, Loading: 2, Error: 3 },
        productImageRepeater: { count: images.length, itemAt: i => ({children: [{children: [images[i]]}]}) },
        User: { listProduct() { calls.push('publish'); return key } },
        Backend: {
            urlToLocalFile: path => path, uploadImageToObject: source => ({ source }),
            isSupportedImageDimension: () => true, isSupportedImageSizeBytes: () => true,
            getCategoryIdByName: () => 1, getCurrencyDecimals: () => 2,
            saveProductImages(images, key) { calls.push('save ' + images.map(img => img.name).join(',')) },
            saveProductThumbnail() { calls.push('thumbnail'); return true },
            saveProductImage() { calls.push('save'); return true }
        },
        messageBox: { open() { calls.push('notice') } },
        productDialog: { close() { calls.push('close') } },
        mainScrollView: { ScrollBar: { vertical: {} } }
    }
    for (const type of ['PaymentOption', 'PaymentCoin', 'DeliveryOption', 'ShippingOption']) {
        form[type[0].toLowerCase() + type.slice(1) + 'sItem'] = {
            visible: true, ['is' + type + 'Selected']: () => true,
            ['getSelected' + type + 's']: () => [], ['getSelected' + type + 'sValue']: () => [0],
            ['uncheckAll' + type + 's']() {}
        }
    }
    handler.runInNewContext(form)
    return { calls, form, images }
}

const assert = require('node:assert/strict')
for (const statuses of [[0], [2], [3], [1,2], [1,3], [1,0,1]]) {
    const {calls, form} = submitProduct(statuses)
    assert.deepEqual(calls, ['notice'])
    assert.equal(form.productNameField.text, 'Blue shirt')
}
assert.deepEqual(submitProduct([1,0], 1).calls, ['notice'])
assert.deepEqual(submitProduct([1], 0).calls, ['notice'])
// the first photo is still being read: ask to wait, do not claim there is no photo
const early = submitProduct([0], 0)
assert.deepEqual(early.calls, ['notice'])
assert.match(early.form.messageBox.text, /Wait for each photo/)
assert.deepEqual(submitProduct([1], -1, '').calls, ['publish','notice'])
const ok = submitProduct([1,1,0])
assert.deepEqual(ok.calls, ['publish','save prepared0,prepared1','close'])
assert.ok(ok.images.every(image => !image.prepared))
console.log('PASS 10 product image submit cases')
