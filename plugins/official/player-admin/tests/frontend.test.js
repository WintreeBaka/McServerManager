"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const vm = require("node:vm");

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

function loadFrontend(dashboard, actHandler) {
    const source = fs.readFileSync(path.join(__dirname, "..", "frontend", "index.js"), "utf8");
    const actions = {};
    const events = {};
    const toasts = [];
    const pageContents = [];
    const sandbox = {
        mcsm: {
            plugin: { id: "com.mcsm.player-admin" },
            ui: {
                registerPage: () => "player-admin",
                setPageContent: (pageId, blocks) => {
                    pageContents.push(JSON.parse(JSON.stringify(blocks)));
                },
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
                        actHandler(callback);
                    }
                }
            },
            toast: (message, level) => {
                toasts.push({ message: String(message), level: String(level || "") });
            }
        }
    };

    vm.runInNewContext(source, sandbox, { filename: "frontend/index.js" });
    return { actions, events, toasts, pageContents };
}

test("frontend surfaces a string error returned by the backend command", () => {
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
    const { actions, events, toasts } = loadFrontend(dashboard, (callback) => {
        callback({
            ok: false,
            code: "ACTION_FAILED",
            error: "RCON 具体失败原因"
        });
    });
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

test("empty player lists keep their tables and starting an action does not rebuild the page", () => {
    const dashboard = {
        server: record,
        servers: [record],
        online: { names: [], count: 0, max: 20 },
        rcon: { ok: true, error: "" },
        whitelist: [],
        ops: [],
        banned: [],
        known: [],
        properties: {},
        texts: {},
        warnings: []
    };
    let pendingAction = null;
    const { actions, pageContents } = loadFrontend(dashboard, (callback) => {
        pendingAction = callback;
    });

    const beforeAction = pageContents[pageContents.length - 1];
    const emptyKeys = ["whitelist", "ops", "banned"];
    const emptyTables = beforeAction.filter((block) =>
        block.type === "table" && emptyKeys.includes(block.key));
    assert.equal(emptyTables.length, 3);
    for (const table of emptyTables) {
        assert.equal(table.rows.length, 0);
        assert.ok(table.columns.length > 0);
    }

    const renderCount = pageContents.length;
    actions.say();
    assert.ok(pendingAction, "the action should await its backend reply");
    assert.equal(pageContents.length, renderCount);
    for (const blocks of pageContents) {
        const busyText = blocks.find((block) =>
            block.type === "text" && /操作执行中|正在执行操作/.test(block.text || ""));
        assert.equal(busyText, undefined);
    }

    pendingAction({ ok: true, data: { ok: true, data: { ok: true } } });
});
