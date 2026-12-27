#!/usr/bin/env python3
"""Runs save() of SettingsDialog.qml in the Qt JavaScript engine, with stand-ins for
the controls, and checks that settings without a control survive it."""

import json
import sys
from pathlib import Path

from PyQt5.QtCore import QCoreApplication
from PyQt5.QtQml import QJSEngine

source = (Path(__file__).resolve().parents[2] / "qml/components/SettingsDialog.qml").read_text()


def function(name):
    start = source.index("function " + name + "(")
    indent = source[source.rindex("\n", 0, start) + 1:start]
    end = source.index("\n" + indent + "}", start) + len(indent) + 2
    return source[start:end]


stored = {"theme": "old", "experimental_escrow": True, "escrow_arbiter": {"id": "arbiter", "fee_address": "address"}}

app = QCoreApplication(sys.argv)
engine = QJSEngine()
script = """(function() {
    let saved = ""
    const control = new Proxy(function() {}, { get: function(t, key) {
        return key === "toJSON" || key === Symbol.toPrimitive ? function() { return "x" } : key === "length" ? 1 : control
    }, apply: function() { return "x" } })
    const Settings = new Proxy({}, { get: function(t, key) {
        if(key === "saveJson") return function(text) { saved = text }
        if(key === "getJsonRootObject") return function() { return %s }
        return function() { return "x" }
    } })
    const escrowPanel = { changes: %s }
    const scope = new Proxy({ Settings: Settings, JSON: JSON, Object: Object, Number: Number, escrowPanel: escrowPanel }, {
        has: function() { return true },
        get: function(t, key) { return key === Symbol.unscopables ? undefined : key in t ? t[key] : control }
    })
    new Function("scope", "with(scope) {" + %s + "; save() }")(scope)
    return saved
})()"""


def save(snapshot, changes):
    result = engine.evaluate(script % (json.dumps(snapshot), json.dumps(changes), json.dumps(function("save"))))
    if result.isError():
        sys.exit("save() failed: " + result.toString())
    return json.loads(result.toString())


saved = save(stored, {})
lost = [key for key in stored if key != "theme" and saved.get(key) != stored[key]]
if lost or saved["theme"] == "old":
    sys.exit("FAIL: saving the settings loses " + ", ".join(lost))

# SettingsManager always hands out the same snapshot, even after a save.
snapshot = {
    "unknown": [1, 2],
    "catalog": {"extra": "catalog"},
    "monero": {"extra": True, "wallet": {"extra": "wallet"}, "daemon": {"extra": "daemon"}},
    "data_expiration": {"extra": "expiry"},
    "escrow_arbiter": {"extra": "arbiter"},
}
saved = save(snapshot, {})
assert saved.get("experimental_escrow", False) is False
assert saved["unknown"] == [1, 2] and saved["monero"]["extra"] is True
assert saved["catalog"]["extra"] == "catalog" and saved["data_expiration"]["extra"] == "expiry"
assert saved["monero"]["wallet"]["extra"] == "wallet" and saved["monero"]["daemon"]["extra"] == "daemon"
assert saved["escrow_arbiter"] == snapshot["escrow_arbiter"]

arbiter = dict(snapshot["escrow_arbiter"], id="4" + "a" * 94, fee_address="8" + "b" * 94)
for enabled in (True, False):
    saved = save(snapshot, {"experimental_escrow": enabled, "escrow_arbiter": arbiter})
    assert saved["experimental_escrow"] is enabled and saved["escrow_arbiter"] == arbiter
    assert saved["unknown"] == [1, 2] and saved["monero"]["wallet"]["extra"] == "wallet"

# Even addresses accepted by the wallet may be unsuitable as arbiter IDs or fee destinations.
primary, subaddress = arbiter["id"], arbiter["fee_address"]
integrated = primary + "a" * 11
check = engine.evaluate("""(function() {
    const qsTr = function(text) { return text }
    const Wallet = { isValidAddress: function(address) { return %s.indexOf(address) >= 0 } }
    %s
    return checkArbiter
})()""" % (json.dumps([primary, subaddress, integrated]), function("checkArbiter")))
assert check.isCallable(), check.toString()
for identity, fee in (("", ""), (primary, primary), (primary, subaddress)):
    result = check.call([identity, fee])
    assert result.toString() == "", result.toString()
for identity, fee in ((primary, ""), ("", primary), (subaddress, primary),
                      (primary, integrated), (primary, "4" + "c" * 94)):
    result = check.call([identity, fee])
    assert result.isString() and result.toString(), (identity, fee, result.toString())
print("settings_test: ok")
