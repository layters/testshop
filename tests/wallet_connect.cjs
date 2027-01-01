// Run QML handlers against an in-memory wallet and message window.
const assert = require('node:assert/strict')
const vm = require('node:vm')
const read = name => require('node:fs').readFileSync(name, 'utf8')
const settings = read('qml/components/SettingsDialog.qml')
const login = read('qml/pages/MainPage.qml')
const main = read('qml/main.qml')
const calls = [], logs = []
const saved = 'https://127.0.0.1:38081'
const ctx = vm.createContext({
    Wallet: {opened: true, isDaemonSynced: () => false, getNetworkPort: () => '38081',
             daemonConnect: (...args) => calls.push(args), nodeConnect: (...args) => calls.push(args)},
    Backend: {isWalletDaemonRunning: () => true},
    console: {log: (...args) => logs.push(args)},
    moneroNodeIPField: {text: ''}, moneroNodePortField: {text: ''},
    moneroRemoteNodeList: {selectedNode: saved}, moneroDaemonSyncBar: {parent: {}},
    remoteLogin: {node: saved, loginNode: ''},
    remoteUsername: {text: 'test'}, remotePassword: {text: 'example'},
    moneroDaemonUsername: 'local-user', moneroDaemonPassword: 'local-pass',
    messageBox: {opens: 0, open() { this.visible = true; ++this.opens }},
    qsTr: text => text, lastSelectedNode: saved, manualConnection: false, moneroNodeType: 0
})
ctx.mainWindow = ctx.settingsDialog = ctx
function method(source, name) {
    const match = source.match(new RegExp('^( +)function ' + name + '\\([^]*?\\n\\1}', 'm'))
    vm.runInContext(match[0], ctx)
}
for (const name of ['nodeAddress','nodeKey','connectRemoteNode']) method(settings, name)
for (const name of ['showWalletMessage','onRemoteConnectionFinished','onLocalConnectionFinished'])
    method(main, name)
method(login, 'startWalletSync')
method(settings, 'cancelNodeSync')
let cancelled = 0
ctx.Wallet.cancelNodeSync = () => ++cancelled
const change = name => vm.runInContext(settings.split('on' + name + 'Changed: ')[1].split('\n')[0],ctx)
ctx.pendingRemoteSync = true
change('MoneroNodeType')
assert.equal(ctx.pendingRemoteSync, false)
assert.equal(cancelled, 1)
ctx.moneroDaemonAutoSync = false
ctx.manualConnection = true
change('MoneroDaemonAutoSync')
assert.equal(cancelled, 1)
ctx.manualConnection = false
change('MoneroDaemonAutoSync')
assert.equal(cancelled, 2)
ctx.moneroDaemonAutoSync = true
for (const [host, port, expected] of [
    ['127.0.0.1', '', '127.0.0.1:38081'],
    ['http://127.0.0.1:18081', '', 'http://127.0.0.1:18081'],
    ['HTTPS://127.0.0.1/', '443', 'https://127.0.0.1:443'],
    ['https://127.0.0.1:443', '38081', ''],
    ['127.0.0.1', '65536', ''], ['127.0.0.1', '0', ''],
    ['127.0.0.1:1:2', '', ''], ['https://user:pass@127.0.0.1', '', ''],
    ['ftp://127.0.0.1', '', ''], ['', '38081', '']
]) assert.equal(ctx.nodeAddress(host, port), expected)
for (const id of ['remoteUsername','remotePassword']) {
    ctx.remoteLogin.loginNode = ''
    const edit = settings.split('id: ' + id)[1].split('\n                    }')[0].match(/onTextEdited: (.*)/)
    assert.ok(edit)
    vm.runInContext(edit[1],ctx)
    assert.equal(ctx.remoteLogin.loginNode,saved)
}
ctx.startWalletSync()
assert.deepEqual(calls.pop(), ['https://127.0.0.1', '38081', 'test', 'example'])
ctx.moneroRemoteNodeList.selectedNode = '127.0.0.1:38089'
ctx.startWalletSync()
assert.equal(calls.length, 0)
ctx.remoteLogin.node = ctx.moneroRemoteNodeList.selectedNode
ctx.connectRemoteNode(false)
assert.deepEqual(calls.pop(), ['127.0.0.1', '38089', '', ''])
ctx.remoteLogin.node = saved
ctx.moneroNodeIPField.text = 'https://127.0.0.1'
ctx.connectRemoteNode(false)
assert.deepEqual(calls.pop(), ['https://127.0.0.1', '38081', 'test', 'example'])
ctx.startWalletSync()
assert.equal(calls.length, 0)
// Run the production writer with nonempty local and remote logins.
const writes = []
ctx.escrowPanel = {changes: {}}
ctx.Settings = {getJsonRootObject: () => ({}), getString: () => '', saveJson: v => writes.push(v)}
for (const name of ['setBool','setInt','setString']) ctx.Settings[name] = (...args) => writes.push(args)
ctx.NeroshopComponents = {Style:{}}
ctx.neroshopDefaultWalletDirPath = ''
ctx.rememberWallet = false
ctx.lastOpenedWallet = ''
ctx.moneroDaemonRpcLoginPwd = {text:ctx.moneroDaemonPassword}
ctx.moneroDaemonRpcLoginUser = {text:ctx.moneroDaemonUsername}
method(settings,'save')
for (const [, field] of ctx.save.toString().matchAll(/\b(\w+)\.(?:checked|currentText)/g))
    ctx[field] = {checked:false,currentText:''}
ctx.save()
assert.ok(writes.length > 1)
assert.doesNotMatch(JSON.stringify(writes), /example|local-pass|local-user/)
ctx.remoteUsername.clear = ctx.remotePassword.clear = function () { this.text = '' }
function changeNode(node) {
    ctx.node = node
    ctx.loginNode = ctx.remoteLogin.loginNode
    vm.runInContext('(function(){' + settings.match(/onNodeChanged: \{([^}]+)\}/)[1] + '})()', ctx)
}
ctx.moneroNodeIPField.text = ''
changeNode('')
changeNode(saved)
assert.equal(ctx.remotePassword.text, 'example')
changeNode('http://127.0.0.1:38081')
assert.equal(ctx.remoteUsername.text + ctx.remotePassword.text, '')
ctx.manualConnection = false
ctx.moneroNodeType = 1
ctx.startWalletSync()
assert.deepEqual(calls.pop(), ['local-user', 'local-pass'])
ctx.localNodeConnectButton = {enabled:true}
const local = settings.split('id: localNodeConnectButton')[1].match(/^( +)onClicked: \{([^]*?)\n\1}/m)[2]
vm.runInContext('(function(){' + local + '})()',ctx)
assert.deepEqual(calls.pop(), ['local-user','local-pass'])
assert.equal(ctx.manualConnection,true)
ctx.startWalletSync()
assert.equal(calls.length,0)
assert.doesNotMatch(JSON.stringify(logs), /local-user|local-pass|example/)
ctx.messageBox.visible = false
ctx.messageBox.opens = 0
const timer = main.split('id: moneroDaemonSyncBar')[1].match(/^( +)onTriggered: \{([^]*?)\n\1}/m)[2]
function refreshBar(connected) {
    ctx.Wallet.isConnectedToDaemon = () => connected
    ctx.Wallet.getSyncPercentage = () => 1
    vm.runInContext('(function(){' + timer + '})()',ctx)
}
ctx.onLocalConnectionFinished(true)
refreshBar(true)
assert.equal(ctx.moneroDaemonSyncBar.title, '127.0.0.1:38081')
assert.equal(ctx.messageBox.opens, 0)
ctx.onLocalConnectionFinished(false)
refreshBar(false)
assert.match(ctx.messageBox.text, /local node/)
assert.equal(ctx.moneroDaemonSyncBar.title, 'monerod')
assert.equal(ctx.messageBox.opens, 1)
ctx.messageBox.visible = false
ctx.onRemoteConnectionFinished(true,saved)
refreshBar(true)
assert.equal(ctx.moneroDaemonSyncBar.title, saved)
refreshBar(false)
assert.equal(ctx.moneroDaemonSyncBar.title, 'monerod')
refreshBar(true)
assert.equal(ctx.moneroDaemonSyncBar.title, saved)
assert.equal(ctx.messageBox.opens, 1)
ctx.onRemoteConnectionFinished(false,saved)
ctx.onRemoteConnectionFinished(false,saved)
assert.equal(ctx.messageBox.opens, 2)
assert.match(ctx.messageBox.text, /remote node/)
assert.doesNotMatch(ctx.messageBox.text, /example/)
assert.equal(calls.length, 0)
console.log('Address, credential isolation, local and remote result handlers passed')
