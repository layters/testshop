// The seed typed into the restore form is emptied once it is no longer needed.
const assert = require('node:assert/strict')
const vm = require('node:vm')
const page = require('node:fs').readFileSync('qml/pages/MainPage.qml', 'utf8')
const button = page.split('id: loginButton')[1].split('id: newUserButton')[0]
const activate = button.match(/^([ \t]*)function activate\(\) (\{[\s\S]*?^\1\})/m)[2]
const Enum = {LoginError: {Ok: 0, DaemonIsNotConnected: 1, WalletInvalidMnemonic: 2,
    UserNotFound: 3}}
let result
const seedInput = {text: ''}
const ctx = vm.createContext({
    Enum, seedInput, enabled: true, Wallet: {}, User: {},
    walletRestoreStack: {currentIndex: 1}, walletRestoreHeightField: {text: ''},
    Backend: {loginWithMnemonic: () => result}, messageBox: {open() {}}, qsTr: s => s,
    syncDelayTimer: {restart() {}}, pageStack: {pushPage() {}}, StackView: {}, console: {log() {}}
})
const submit = vm.runInContext('(() => ' + activate + ')', ctx)
for (const [name, code] of Object.entries(Enum.LoginError)) {
    seedInput.text = 'one two three'
    result = code
    submit()
    const kept = name === 'DaemonIsNotConnected' || name === 'WalletInvalidMnemonic'
    assert.equal(seedInput.text, kept ? 'one two three' : '', 'seed field after ' + name)
}

// Leaving the form, by either stack or by leaving the page, empties it.
function handler(id, name) {
    const match = page.split(new RegExp('id: ' + id + '\\b'))[1].match(new RegExp('^ +' + name + ': (.+)$', 'm'))
    assert.ok(match, id + ' has no ' + name)
    return match[1]
}
for (const [id, name, property, stays, leaves] of [
        ['walletRestoreStack', 'onCurrentIndexChanged', 'currentIndex', 1, [0, 2, 3]],
        ['mainPageStack', 'onCurrentIndexChanged', 'currentIndex', 0, [1, 2]],
        ['mainPage', 'onVisibleChanged', 'visible', true, [false]]]) {
    const code = handler(id, name)
    for (const value of [stays, ...leaves]) {
        seedInput.text = 'one two three'
        ctx[property] = value
        vm.runInContext(code, ctx)
        assert.equal(seedInput.text, value === stays ? 'one two three' : '', id + ' ' + value)
    }
}

console.log('PASS the seed field is emptied after use')
