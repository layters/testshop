// Run the actual send form and signal handler without a Qt window.
const assert = require('node:assert/strict')
const vm = require('node:vm')
const page = require('node:fs').readFileSync('qml/pages/subpages/WalletPage.qml','utf8')
const main = require('node:fs').readFileSync('qml/pages/MainPage.qml','utf8')
const calls = []
const field = text => ({text, clear() { this.text = '' }})
const rows = ['a','b'].map(address => ({children: [field(address),field('0.5')]}))
const ctx = vm.createContext({
    Wallet: {paymentPending: false, isSynced: () => true, transfer: (...args) => calls.push(args)},
    recipientRepeater: {count: 2, itemAt: i => rows[i]},
    settingsDialog: {requirePasswordOnWithdrawal: false},
    messageBox: {open() { this.shown = true }}, qsTr: s => s
})
ctx.sendTab = ctx
ctx.moneroDaemonAutoSync = ctx.settingsDialog.moneroDaemonAutoSync = true
ctx.Wallet.opened = false
ctx.startWalletSync = () => { throw new Error('Timer ran without an open wallet') }
vm.runInContext(main.match(/function onAutoSync\(\) \{[^]*?\n    }/)[0],ctx)
ctx.onAutoSync()
ctx.Wallet.opened = true
for (const name of ['submitPayment','onClearPaymentForm']) {
    const match = page.match(new RegExp('^( +)function ' + name + '\\([^]*?\\n\\1}', 'm'))
    vm.runInContext(match[0], ctx)
}
const click = page.split('id: sendButton')[1].match(/^( +)onClicked: \{([^]*?)\n\1}/m)[2]
const send = () => vm.runInContext('(function(){'+click+'})()',ctx)
const enabled = page.split('id: sendTabColumn')[1].match(/^ +enabled: (.*)$/m)[1]
for (const opened of [true,false]) for (const pending of [true,false]) {
    ctx.Wallet.opened = opened
    ctx.Wallet.paymentPending = pending
    assert.equal(vm.runInContext(enabled,ctx), opened && !pending)
}
ctx.Wallet.opened = true
ctx.Wallet.paymentPending = false
ctx.Wallet.isSynced = () => false
send()
assert.match(ctx.messageBox.text,/synced/)
assert.equal(calls.length,0)
ctx.Wallet.isSynced = () => true
for (const bad of ['0','-1','NaN','','0.0000000000001','Infinity']) {
    rows[1].children[1].text = bad
    ctx.messageBox.shown = false
    send()
    assert.equal(ctx.messageBox.shown,true)
    assert.match(ctx.messageBox.text,/not sent/)
}
rows[1].children[1].text = '0.000000000001'
ctx.Wallet.paymentPending = true
send()
assert.equal(calls.length,0)
ctx.Wallet.paymentPending = false
send()
assert.deepEqual(JSON.parse(JSON.stringify(calls.pop())),[[{address:'a',amount:0.5},{address:'b',amount:1e-12}]])
ctx.recipientRepeater.count = 1
send()
assert.deepEqual(calls.pop(),['a',0.5])
ctx.recipientRepeater.count = 2
ctx.onClearPaymentForm()
assert.ok(rows.every(r => r.children.every(f => f.text === '')))
ctx.Wallet.verifyPassword = password => password === "correct"
ctx.error_edit = {}
ctx.password_edit = {text: 'fake'}
ctx.onCloseCallback = ctx.close = () => {}
const confirm = page.split('buttonAt(1).onClickedCallback = function() {').pop().split('\n                        }')[0]
rows[0].children = [field('first'),field('0.1')]
rows[1].children = [field('second'),field('0.2')]
vm.runInContext('(function(){'+confirm+'})()',ctx)
assert.equal(calls.length,0)
assert.equal(ctx.password_edit.text,'')
assert.equal(ctx.error_edit.text,'Incorrect password.')
ctx.Wallet.opened = false
ctx.password_edit.text = 'correct'
vm.runInContext('(function(){'+confirm+'})()',ctx)
assert.equal(ctx.error_edit.text,'Wallet is closed.')
assert.equal(ctx.password_edit.text,'')
assert.equal(calls.length,0)
ctx.Wallet.opened = true
ctx.password_edit.text = 'correct'
vm.runInContext('(function(){'+confirm+'})()',ctx)
assert.equal(calls.pop()[0].length,2)
console.log('Single and multiple recipients, invalid amounts, pending and clear passed')

// Run the creation and clipboard handlers with the same words the user sees.
const clipboard = []
Object.assign(ctx, {
    Backend: {urlToLocalFile: () => 'folder', copyTextToClipboard: s => clipboard.push(s)},
    walletFolderDialog: {}, walletNameField: field('wallet'), walletSeedRepeater: {},
    walletPasswordField: {acceptableInput: true, text: 'correct'}, walletPasswordConfirmField: field('correct'),
    seedMessageArea: {}, walletMessageArea: {}
})
let seed = 'eins zwei drei'
Object.assign(ctx.Wallet, {
    fileExists: () => false, isOpened: () => ctx.Wallet.opened, close() { this.opened = false },
    createRandomWallet() { this.opened = true }, getSeed: () => seed, getSeedList: () => seed ? seed.split(' ') : []
})
vm.runInContext('String.prototype.arg = function(v) { return this.replace("%1",v) }; function qsTr(s) {return s}',ctx)
vm.runInContext(main.match(/function generateWalletKeys\(\) \{[^]*?\n    }/)[0],ctx)
ctx.generateWalletKeys()
assert.deepEqual(ctx.walletSeedRepeater.model,seed.split(' '))
const copy = main.split('id: seedCopyButton')[1].match(/^( +)onClicked: \{([^]*?)\n\1}/m)[2]
const copySeed = () => vm.runInContext('(function(){'+copy+'})()',ctx)
copySeed()
assert.deepEqual(clipboard,[seed])
for (seed of ['', 'other wallet']) {
    ctx.messageBox.shown = false
    copySeed()
    assert.ok(ctx.messageBox.shown && /Nothing was copied/.test(ctx.messageBox.text))
    assert.equal(clipboard.length,1)
}
vm.runInContext(main.match(/function onWalletChanged\(\) \{[^}]*}/)[0],ctx)
// The open worker can deliver walletChanged after the login handler armed the timer.
assert.equal((main.match(/syncDelayTimer\.restart\(\)/g) || []).length, 3)
ctx.syncDelayTimer = {running: true, stop() { this.running = false }}
ctx.onWalletChanged()
assert.equal(ctx.syncDelayTimer.running, true)
assert.equal(ctx.walletSeedRepeater.model,null)
seed = ''
ctx.generateWalletKeys()
assert.equal(ctx.walletMessageArea.messageCode,1)
assert.equal(ctx.walletSeedRepeater.model,null)
console.log('Password errors, seed display, copy and empty seed handling passed')

// An unavailable snapshot must not look like a real zero balance.
for (const id of ['balanceUnlockedText', 'balanceLockedText']) {
    const field = page.split('id: ' + id)[1]
    const amount = field.match(/property double balance: (.+)/)[1]
    const text = field.match(/^ +text: (.+)/m)[1]
    for (const value of [NaN, 0]) {
        const view = vm.createContext({
            Wallet: {opened: true, balanceUnlocked: value, balanceLocked: value},
            settingsDialog: {balanceAmountPrecision: 2}, qsTr: s => s
        })
        view.balance = vm.runInContext(amount, view)
        assert.equal(vm.runInContext(text, view), Number.isFinite(value) ? '0.00' : 'Unavailable')
    }
}

// Run the sync bar timer with a stale 100% snapshot, then reconnect.
const bar = require('node:fs').readFileSync('qml/main.qml','utf8').split('id: moneroDaemonSyncBar')[1]
const update = bar.match(/^( +)onTriggered: \{([^]*?)\n\1}/m)[2]
const status = {title: 'node', nodeAddress: 'node', value: 1, parent: {}}
ctx.moneroDaemonSyncBar = status
ctx.settingsDialog.hideWalletSyncBarOnFull = true
ctx.Wallet.getSyncPercentage = () => 1
for (const online of [false,true]) {
    ctx.Wallet.isConnectedToDaemon = () => online
    vm.runInContext('(function(){' + update + '})()',ctx)
    assert.equal(status.title, online ? 'node' : 'monerod')
    assert.equal(status.value, online ? 1 : 0)
    assert.equal(status.parent.visible, !online)
}
console.log('Sync bar disconnect and recovery passed')
