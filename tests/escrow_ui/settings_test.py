#!/usr/bin/env python3
"""Runs save() of SettingsDialog.qml in the Qt JavaScript engine, with stand-ins for
the controls, and checks that settings without a control survive it."""

import json
import sys
from pathlib import Path

from PyQt5.QtCore import QCoreApplication
from PyQt5.QtQml import QJSEngine

source = (Path(__file__).resolve().parents[2] / "qml/components/SettingsDialog.qml").read_text()
start = source.index("function save()")
end = source.index("\n    }\n", start) + 6
stored = {"theme": "old", "experimental_escrow": True, "escrow_arbiter": {"id": "arbiter", "fee_address": "address"}}

app = QCoreApplication(sys.argv)
engine = QJSEngine()
result = engine.evaluate("""(function() {
    let saved = ""
    const control = new Proxy(function() {}, { get: function(t, key) {
        return key === "toJSON" || key === Symbol.toPrimitive ? function() { return "x" } : key === "length" ? 1 : control
    }, apply: function() { return "x" } })
    const Settings = new Proxy({}, { get: function(t, key) {
        if(key === "saveJson") return function(text) { saved = text }
        if(key === "getJsonRootObject") return function() { return %s }
        return function() { return "x" }
    } })
    const scope = new Proxy({ Settings: Settings, JSON: JSON, Object: Object, Number: Number }, {
        has: function() { return true },
        get: function(t, key) { return key === Symbol.unscopables ? undefined : key in t ? t[key] : control }
    })
    new Function("scope", "with(scope) {" + %s + "; save() }")(scope)
    return saved
})()""" % (json.dumps(stored), json.dumps(source[start:end])))
if result.isError():
    sys.exit("save() failed: " + result.toString())
saved = json.loads(result.toString())
lost = [key for key in stored if key != "theme" and saved.get(key) != stored[key]]
if lost or saved["theme"] == "old":
    sys.exit("FAIL: saving the settings loses " + ", ".join(lost))
print("settings_test: ok")
