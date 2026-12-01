"use strict";

const assert = require("node:assert/strict");
const childProcess = require("node:child_process");
const fs = require("node:fs");
const net = require("node:net");
const os = require("node:os");
const path = require("node:path");
const test = require("node:test");

const core = require("../backend/lib/mcsm");

let temporary = "";

function prepare() {
    temporary = fs.mkdtempSync(path.join(os.tmpdir(), "mcsm-player-admin-"));
    fs.mkdirSync(path.join(temporary, "plugins"), { recursive: true });
    fs.mkdirSync(path.join(temporary, "servers"), { recursive: true });
    fs.mkdirSync(path.join(temporary, "data"), { recursive: true });
    return {
        root: temporary,
        pluginsDir: path.join(temporary, "plugins"),
        serversDir: path.join(temporary, "servers"),
        dataDir: path.join(temporary, "data")
    };
}

function cleanup() {
    if (temporary) {
        fs.rmSync(temporary, { recursive: true, force: true });
    }
}

function addServer(paths, id, status, properties) {
    const dir = path.join(paths.serversDir, id);
    fs.mkdirSync(dir, { recursive: true });
    fs.writeFileSync(path.join(dir, "server.properties"), properties, "utf8");
    return {
        id: id,
        name: id,
        type: "paper",
        mcVersion: "1.21.4",
        status: status,
        port: 25565,
        rconPort: 25575,
        dir: dir
    };
}

function encodePacket(id, type, body) {
    const payload = Buffer.from(String(body || ""), "utf8");
    const packet = Buffer.alloc(14 + payload.length);
    packet.writeInt32LE(packet.length - 4, 0);
    packet.writeInt32LE(id, 4);
    packet.writeInt32LE(type, 8);
    payload.copy(packet, 12);
    return packet;
}

function collectPackets(buffer, onPacket) {
    while (buffer.length >= 4) {
        const length = buffer.readInt32LE(0);
        if (buffer.length < length + 4) {
            break;
        }
        const id = buffer.readInt32LE(4);
        const type = buffer.readInt32LE(8);
        const body = buffer.subarray(12, length + 2).toString("utf8");
        buffer = buffer.subarray(length + 4);
        onPacket(id, type, body);
    }
    return buffer;
}

test("manifest is API 2, global and version 2.0.1", () => {
    const manifest = JSON.parse(fs.readFileSync(path.join(__dirname, "..", "plugin.json"), "utf8"));
    assert.equal(manifest.id, "com.mcsm.player-admin");
    assert.equal(manifest.version, "2.0.1");
    assert.equal(manifest.apiVersion, 2);
    assert.equal(manifest.scope, "global");
    assert.equal(manifest.backend.runtime, "node");
    assert.deepEqual(
        [...manifest.permissions].sort(),
        [
            "ui.pages",
            "servers.read",
            "filesystem.server.read",
            "filesystem.server.write",
            "network.outbound"
        ].sort()
    );
});

test("context and server path checks reject traversal", () => {
    const paths = prepare();
    try {
        const context = core.createContext(paths);
        assert.equal(context.root, fs.realpathSync(paths.root));
        assert.throws(
            () => core.resolveServerDir(context, { id: "..\\outside" }),
            /UNSAFE_SERVER_PATH|不在受管理/
        );
        assert.throws(
            () => core.resolveServerDir(context, {
                id: "escape",
                dir: path.join(paths.root, "outside")
            }),
            /UNSAFE_SERVER_PATH|不在受管理/
        );
        const record = addServer(paths, "safe", "stopped", "online-mode=false\n");
        assert.equal(fs.realpathSync(core.resolveServerDir(context, record)),
                     fs.realpathSync(record.dir));
        assert.throws(
            () => core.serverFile(context, record, "..\\server.properties"),
            /UNSAFE_SERVER_FILE|非法/
        );
    } finally {
        cleanup();
    }
});

test("offline whitelist add writes the correct offline UUID", async () => {
    const paths = prepare();
    try {
        const context = core.createContext(paths);
        const record = addServer(
            paths,
            "offline",
            "stopped",
            "online-mode=false\nenable-rcon=false\nwhite-list=true\n"
        );
        fs.writeFileSync(core.serverFile(context, record, "whitelist.json"), "[]\n", "utf8");

        const result = await core.performAction(context, record, "whitelistAdd", "Steve");
        assert.equal(result.ok, true);
        assert.equal(result.via, "file");
        assert.match(result.warnings.join("\n"), /直接修改服务器名单文件/);

        const list = core.readList(context, record, "whitelist.json");
        assert.equal(list.length, 1);
        assert.equal(list[0].name, "Steve");
        assert.equal(list[0].uuid, core.offlineUuid("Steve"));
    } finally {
        cleanup();
    }
});

test("a running server without RCON rejects file mutation", async () => {
    const paths = prepare();
    try {
        const context = core.createContext(paths);
        const record = addServer(
            paths,
            "running",
            "running",
            "online-mode=false\nenable-rcon=false\n"
        );
        fs.writeFileSync(core.serverFile(context, record, "whitelist.json"), "[]\n", "utf8");

        const result = await core.performAction(context, record, "whitelistAdd", "Alex");
        assert.equal(result.ok, false);
        assert.match(result.message, /服务器正在运行但 RCON 不可用/);
        assert.deepEqual(core.readList(context, record, "whitelist.json"), []);
    } finally {
        cleanup();
    }
});

test("network.outbound gates RCON even though Node does not enforce networking", async () => {
    const paths = prepare();
    try {
        const context = core.createContext(Object.assign({}, paths, { permissions: [] }));
        const record = addServer(
            paths,
            "gated",
            "running",
            "online-mode=true\nenable-rcon=true\nrcon.password=s3cret\nrcon.port=25575\n"
        );
        await assert.rejects(
            core.probe(context, record, { timeoutMs: 100 }),
            /network\.outbound/
        );
    } finally {
        cleanup();
    }
});

test("a corrupt player list is never overwritten by a fallback empty list", async () => {
    const paths = prepare();
    try {
        const context = core.createContext(paths);
        const record = addServer(
            paths,
            "corrupt-list",
            "stopped",
            "online-mode=false\nenable-rcon=false\n"
        );
        const file = core.serverFile(context, record, "whitelist.json");
        fs.writeFileSync(file, "{broken", "utf8");

        const result = await core.performAction(context, record, "whitelistAdd", "Steve");
        assert.equal(result.ok, false);
        assert.match(result.message, /无法解析服务器名单/);
        assert.equal(fs.readFileSync(file, "utf8"), "{broken");
    } finally {
        cleanup();
    }
});

test("native RCON authenticates, frames a command and joins fragmented responses", async () => {
    const paths = prepare();
    const sockets = [];
    const server = net.createServer((socket) => {
        sockets.push(socket);
        let buffer = Buffer.alloc(0);
        socket.on("data", (chunk) => {
            buffer = Buffer.concat([buffer, chunk]);
            buffer = collectPackets(buffer, (id, type, body) => {
                if (type === 3) {
                    socket.write(encodePacket(body === "s3cret" ? id : -1, 2, ""));
                    return;
                }
                if (type === 2 && body === "list") {
                    const response = encodePacket(
                        id,
                        0,
                        "There are 2 of a max of 20 players online: Steve, Alex"
                    );
                    const split = Math.floor(response.length / 2);
                    socket.write(response.subarray(0, split));
                    setTimeout(() => socket.write(response.subarray(split)), 10);
                }
            });
        });
    });

    try {
        await new Promise((resolve, reject) => {
            server.once("error", reject);
            server.listen(0, "127.0.0.1", resolve);
        });
        const port = server.address().port;
        const context = core.createContext(paths);
        const record = addServer(
            paths,
            "rcon",
            "running",
            "online-mode=false\nenable-rcon=true\nrcon.password=s3cret\nrcon.port=" + port + "\n"
        );
        record.rconPort = port;

        const result = await core.probe(context, record, { timeoutMs: 1500 });
        assert.deepEqual(result, { names: ["Steve", "Alex"], count: 2, max: 20 });
    } finally {
        for (const socket of sockets) {
            socket.destroy();
        }
        if (typeof server.closeAllConnections === "function") {
            server.closeAllConnections();
        }
        await Promise.race([
            new Promise((resolve) => server.close(resolve)),
            new Promise((resolve) => setTimeout(resolve, 1000))
        ]);
        cleanup();
    }
});

test("a successful RCON probe allows online player actions", async () => {
    const paths = prepare();
    const sockets = [];
    const commands = [];
    const server = net.createServer((socket) => {
        sockets.push(socket);
        let buffer = Buffer.alloc(0);
        socket.on("data", (chunk) => {
            buffer = Buffer.concat([buffer, chunk]);
            buffer = collectPackets(buffer, (id, type, body) => {
                if (type === 3) {
                    socket.write(encodePacket(body === "s3cret" ? id : -1, 2, ""));
                    return;
                }
                if (type === 2) {
                    commands.push(body);
                    const response = body === "list"
                        ? "There are 1 of a max of 20 players online: Steve"
                        : "Command executed";
                    socket.write(encodePacket(id, 0, response));
                }
            });
        });
    });

    try {
        await new Promise((resolve, reject) => {
            server.once("error", reject);
            server.listen(0, "127.0.0.1", resolve);
        });
        const port = server.address().port;
        const context = core.createContext(paths);
        const record = addServer(
            paths,
            "rcon-action",
            "running",
            "online-mode=false\nenable-rcon=true\nrcon.password=s3cret\nrcon.port=" + port + "\n"
        );
        record.rconPort = port;

        const result = await core.performAction(
            context, record, "gamemode", "Steve", "adventure", "", { timeoutMs: 1500 }
        );
        assert.equal(result.ok, true, result.message);
        assert.equal(result.via, "rcon");
        assert.deepEqual(commands, ["list", "gamemode adventure Steve"]);
    } finally {
        for (const socket of sockets) {
            socket.destroy();
        }
        if (typeof server.closeAllConnections === "function") {
            server.closeAllConnections();
        }
        await Promise.race([
            new Promise((resolve) => server.close(resolve)),
            new Promise((resolve) => setTimeout(resolve, 1000))
        ]);
        cleanup();
    }
});

test("JSON-line backend reports 2.0.1 and an empty dashboard without a server", () => {
    const paths = prepare();
    try {
        const backend = path.join(__dirname, "..", "backend", "index.js");
        function call(request) {
            const result = childProcess.spawnSync(process.execPath, [backend], {
                input: JSON.stringify(request) + "\n",
                encoding: "utf8",
                timeout: 5000
            });
            assert.equal(result.status, 0, result.stderr);
            const lines = result.stdout.trim().split(/\r?\n/).filter(Boolean);
            assert.ok(lines.length > 0, result.stderr);
            return JSON.parse(lines[lines.length - 1]);
        }

        const base = {
            apiVersion: 2,
            plugin: "com.mcsm.player-admin",
            params: {},
            caller: "unit-test",
            pluginsDir: paths.pluginsDir,
            dataDir: paths.dataDir,
            permissions: [],
            requestedAt: new Date().toISOString()
        };
        const health = call(Object.assign({}, base, { method: "health" }));
        assert.equal(health.ok, true);
        assert.equal(health.data.version, "2.0.1");
        assert.equal(health.data.apiVersion, 2);

        const page = call(Object.assign({}, base, { method: "dashboard" }));
        assert.equal(page.ok, true);
        assert.equal(page.data.server, null);
        assert.equal(page.data.online.names.length, 0);
        assert.ok(page.data.texts.title);
    } finally {
        cleanup();
    }
});
