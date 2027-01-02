// Execute the QML bindings, settings writer and click handlers with in-memory fields.
const assert = require('node:assert/strict')
const vm = require('node:vm')
const read = file => require('node:fs').readFileSync('qml/' + file, 'utf8').replace(/\r/g, '')
const settings = read('components/SettingsDialog.qml')
const list = read('components/NodeList.qml')
const login = read('pages/MainPage.qml')
const a = '127.0.0.1:38081', b = '127.0.0.1:38089'
const calls = [], stored = {}, messages = []
const listView = {positionViewAtIndex(i) { this.position = i }}
const ctx = vm.createContext({
    Wallet: {opened: true, isOpened: () => true, isDaemonSynced: () => false,
             getNetworkPort: () => '38081', nodeConnect: (...args) => calls.push(args)},
    escrowPanel: {changes: {experimental_escrow: true}},
    Settings: {getJsonRootObject: () => ({monero: {daemon: {extra: 'keep'}}, escrow_arbiter: {id: 'arbiter'}}),
               getString: () => '', setBool() {}, setInt() {}, setString(k,v) { stored[k] = v },
               saveJson(json) { stored.json = JSON.parse(json) }},
    NeroshopComponents: {Style: {}}, neroshopDefaultWalletDirPath: '',
    moneroNodeIPField: {text: ''}, moneroNodePortField: {text: ''},
    remoteNodeConnectButton: {enabled: true}, remoteLogin: {loginNode:'',node:''}, selectedNode: '',
    messageBox: {open() { messages.push(this.text) }}, qsTr: s => s,
    manualConnection: false, moneroDaemonAutoSync: true, pendingRemoteSync: false, moneroNodeType: 0, lastSelectedNode: b,
    rememberWallet: false, lastOpenedWallet: '', listView, ListView: {Contain: 1},
    customNodes: []
})
ctx.settingsDialog = ctx
ctx.moneroRemoteNodeList = ctx
const run = code => vm.runInContext(code, ctx)
function method(source, name) {
    const match = source.match(new RegExp('^( +)function ' + name + '\\([^]*?\\n\\1}', 'm'))
    run(match[0])
    return match[0]
}
function click(id) {
    const body = settings.split('id: ' + id)[1].match(/^( +)onClicked: \{([^]*?)\n\1}/m)[2]
    run('(function(){' + body + '})()')
}
for (const name of ['nodeAddress','nodeKey','connectRemoteNode','resumeRemoteSync','clearCustomNode']) method(settings, name)
for (const name of ['rowsFor','restoreSelection','saveSelectedNode']) method(list, name)
method(login,'startWalletSync')
const save = method(settings, 'save')
for (const [, field] of save.matchAll(/\b(\w+)\.(?:checked|currentText)/g))
    ctx[field] = {checked: false, currentText: ''}
const model = list.match(/^ +model: (.*)$/m)[1]
ctx.root = ctx
ctx.WalletNodeProvider = {}
function bindModel() {
    ctx.WalletNodeProvider.nodes = ctx.nodes
    return run(model)
}
const row = address => ({address, available: false, last_height: 0, fallback: true})
function refresh(nodes, expected) {
    ctx.nodes = nodes
    const previous = ctx.selectedNode
    listView.model = bindModel()
    listView.currentIndex = 0
    assert.equal(ctx.selectedNode,previous)
    ctx.restoreSelection()
    assert.equal(listView.currentIndex, expected)
    if (expected >= 0) assert.equal(listView.position, expected)
    assert.equal(ctx.selectedNode, expected < 0 ? '' : listView.model[expected].address)
}
assert.match(list, /onModelChanged: root.restoreSelection\(\)/)
refresh([], -1)
ctx.startWalletSync()
assert.ok(ctx.pendingRemoteSync && !calls.length && !messages.length)
assert.match(settings, /onSelectedNodeChanged: if .selectedNode. Qt.callLater\(settingsDialog.resumeRemoteSync\)/)
ctx.resumeRemoteSync()
assert.equal(calls.length, 0)
refresh([row('u:p@127.0.0.1:38089')], -1)
refresh([row(a), row('http://' + b)], 1)
ctx.resumeRemoteSync()
ctx.resumeRemoteSync()
assert.equal(calls.length, 1)
assert.equal(ctx.pendingRemoteSync, false)
assert.deepEqual(calls.pop(), ['http://127.0.0.1','38089','',''])
ctx.index = 0
ctx.modelData = row(a)
ctx.moneroNodeIPField.text = '127.0.0.1:1'
ctx.saveSelectedNode()
assert.equal(ctx.lastSelectedNode, a)
ctx.startWalletSync()
assert.deepEqual(calls.pop(), ['127.0.0.1','38081','',''])
refresh([row(b), row(a)], 1)
refresh([row(b)], -1)
ctx.save()
assert.equal(stored['monero/daemon/last_selected_node'], a)
assert.equal(stored.json.monero.daemon.last_selected_node, a)
assert.equal(stored.json.monero.daemon.extra, 'keep')
assert.equal(stored.json.experimental_escrow, true)
assert.equal(stored.json.escrow_arbiter.id, 'arbiter')
ctx.startWalletSync()
click('remoteNodeConnectButton')
assert.equal(calls.length, 0)
assert.equal(messages.length, 1)
assert.ok(messages.every(s => /choose/i.test(s)))
ctx.lastSelectedNode = 'HTTPS://' + b
refresh([row(b)], -1)
refresh([row(a), row('https://' + b)], 1)
ctx.startWalletSync()
assert.deepEqual(calls.pop(), ['https://127.0.0.1','38089','',''])
ctx.lastSelectedNode = ''
refresh([row(a)], 0)
ctx.save()
assert.equal(ctx.lastSelectedNode, a)
refresh([row(b), row(a)], 1)
ctx.moneroNodeIPField.text = 'user:secret@127.0.0.1'
click('addMoneroNodeButton')
assert.equal(ctx.customNodes.length, 0)
assert.equal(ctx.lastSelectedNode, a)
ctx.moneroNodeIPField.text = 'HtTpS://127.0.0.1'
ctx.moneroNodePortField.text = '443'
// Evaluate the model binding again when the custom list changes.
let custom = []
Object.defineProperty(ctx, 'customNodes', {get: () => custom, set(value) {
    custom = value
    listView.model = bindModel()
}})
click('addMoneroNodeButton')
assert.equal(ctx.lastSelectedNode, 'https://127.0.0.1:443')
assert.equal(listView.model[listView.currentIndex].fallback, true)
refresh([row(a)], 1)
ctx.startWalletSync()
assert.deepEqual(calls.pop(), ['https://127.0.0.1','443','',''])
assert.equal(calls.length, 0)
console.log('Selection, add, save, refresh, missing node and automatic connection passed')
