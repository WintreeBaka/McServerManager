"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const vm = require("node:vm");

test("frontend surfaces a string error returned by the backend command", () => {
    const source = fs.readFileSync(path.join(__dirname, "..", "frontend", "index.js"), "utf8");
    const actions = {};
    const events = {};
    const toasts = [];
    const record = {
        id: "server-1",
        name: "integration",
        type: "paper",
        mcVersion: "1.21.4",
        status: "running",
        port: 25565,
        rconPort: 25575,
        dir: "C:/servers/server-1",
        memory: "4G"
    };
    const dashboard = {
        server: record,
        servers: [record],
        online: { names: ["Steve"], count: 1, max: 20 },
        rcon: { ok: true, error: "" },
        whitelist: [],
        ops: [],
        banned: [],
        known: [],
        properties: {},
        texts: {},
        warnings: []
    };
    const sandbox = {
        mcsm: {
            plugin: { id: "com.mcsm.player-admin" },
            ui: {
                registerPage: () => "player-admin",
                setPageContent: () => {},
                onAction: (pageId, action, handler) => {
                    actions[action] = handler;
                }
            },
            servers: {
                list: () => [record],
                selected: () => record.id
            },
            events: {
                on: (name, handler) => {
                    events[name] = handler;
                }
            },
            backend: {
                invoke: (args, callback) => {
                    const method = args[args.indexOf("--method") + 1];
                    if (method === "dashboard") {
                        callback({ ok: true, data: { ok: true, data: dashboard } });
                    } else {
                        callback({
                            ok: false,
                            code: "ACTION_FAILED",
                            error: "RCON 具体失败原因"
                        });
                    }
                }
            },
            toast: (message, level) => {
                toasts.push({ message: String(message), level: String(level || "") });
            }
        }
    };

    vm.runInNewContext(source, sandbox, { filename: "frontend/index.js" });
    events["ui.selection"]({
        pageId: "player-admin",
        key: "online",
        selected: ["Steve"]
    });
    actions.tell();

    assert.equal(toasts.length, 1);
    assert.equal(toasts[0].level, "warn");
    assert.match(toasts[0].message, /Steve：RCON 具体失败原因/);
    assert.doesNotMatch(toasts[0].message, /插件后端调用失败/);
});
