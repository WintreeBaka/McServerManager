"use strict";

const assert = require("node:assert/strict");
const childProcess = require("node:child_process");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const test = require("node:test");

const porter = require("../backend/index.js");

let temporary = "";

function prepare() {
    temporary = fs.mkdtempSync(path.join(os.tmpdir(), "mcsm-container-porter-"));
    const dataDir = path.join(temporary, "plugins", ".data", "com.mcsm.container-porter");
    const serversDir = path.join(temporary, "servers");
    fs.mkdirSync(dataDir, { recursive: true });
    fs.mkdirSync(serversDir, { recursive: true });
    return { root: temporary, dataDir: dataDir, serversDir: serversDir };
}

function cleanup() {
    if (temporary) fs.rmSync(temporary, { recursive: true, force: true });
}

function runTar(args) {
    const tar = process.platform === "win32" ? "tar.exe" : "tar";
    const result = childProcess.spawnSync(tar, args, {
        encoding: "utf8",
        windowsHide: true,
        timeout: 30000
    });
    assert.equal(result.status, 0, result.stderr || result.error);
}

function addServer(paths, id, name, port) {
    const dir = path.join(paths.serversDir, id);
    fs.mkdirSync(path.join(dir, "world"), { recursive: true });
    fs.writeFileSync(
        path.join(dir, "server.properties"),
        "server-port=" + port + "\nrcon.port=" + (port + 10) + "\n",
        "utf8"
    );
    fs.writeFileSync(path.join(dir, "world", "level.dat"), "fixture", "utf8");
    return {
        id: id,
        name: name,
        type: "paper",
        mcVersion: "1.21.4",
        build: "fixture",
        jarName: "server.jar",
        image: "eclipse-temurin:21-jre",
        runtime: "docker",
        memory: "4G",
        memoryLimit: "",
        port: port,
        rconPort: port + 10,
        motd: "fixture",
        levelName: "world",
        eulaAccepted: true,
        autoRestart: false,
        autoStart: false,
        manualInstall: false,
        status: "stopped",
        dir: dir
    };
}

function request(paths, servers, method) {
    return {
        apiVersion: 2,
        plugin: "com.mcsm.container-porter",
        method: method,
        params: {},
        dataDir: paths.dataDir,
        serversDir: paths.serversDir,
        servers: servers,
        permissions: [
            "servers.read",
            "filesystem.server.read",
            "process.spawn",
            "server.import",
            "filesystem.export"
        ]
    };
}

function makeBundle(paths, server) {
    const work = path.join(paths.dataDir, "bundle-source");
    const dataRoot = path.join(work, "server");
    fs.mkdirSync(path.join(dataRoot, "world"), { recursive: true });
    fs.writeFileSync(path.join(dataRoot, "server.properties"), "server-port=25565\n", "utf8");
    fs.writeFileSync(path.join(dataRoot, "world", "level.dat"), "imported", "utf8");

    const dataTar = path.join(work, "data.tar");
    runTar(["-cf", dataTar, "-C", dataRoot, "."]);
    const manifest = {
        format: "mcsm-container-porter/1",
        createdAt: new Date().toISOString(),
        manager: "1.3.3",
        plugin: { id: "com.mcsm.container-porter", version: "2.0.0" },
        source: { instanceId: "test-source", manager: "McServerManager" },
        image: { ref: "", packaged: false },
        credentials: { redacted: true },
        data: { excluded: ["backups", "logs"] },
        server: Object.assign({}, server, { id: "survival", name: "Survival" })
    };
    fs.writeFileSync(path.join(work, "manifest.json"), JSON.stringify(manifest, null, 2), "utf8");
    const bundle = path.join(paths.root, "survival-import.tar");
    runTar(["-cf", bundle, "-C", work, "manifest.json", "data.tar"]);
    return bundle;
}

test("both manifests are API 2 version 2.0.0 with the required scopes", () => {
    const root = path.join(__dirname, "..", "..");
    const full = JSON.parse(fs.readFileSync(
        path.join(root, "container-porter", "plugin.json"), "utf8"));
    const cli = JSON.parse(fs.readFileSync(
        path.join(root, "container-porter-cli", "plugin.json"), "utf8"));
    assert.equal(full.version, "2.0.0");
    assert.equal(full.apiVersion, 2);
    assert.equal(full.scope, "global");
    assert.equal(cli.version, "2.0.0");
    assert.equal(cli.apiVersion, 2);
    assert.equal(cli.scope, "backend");
    for (const manifest of [full, cli]) {
        assert.equal(manifest.backend.runtime, "node");
        assert.equal(manifest.minManagerVersion, "1.3.3");
        assert.ok(manifest.permissions.includes("server.import"));
        assert.ok(manifest.permissions.includes("filesystem.server.read"));
        assert.ok(manifest.permissions.includes("process.spawn"));
        assert.ok(manifest.permissions.includes("filesystem.export"));
        assert.ok(!manifest.permissions.includes("filesystem.data"));
        assert.ok(!manifest.permissions.includes("network.outbound"));
    }
    assert.ok(full.permissions.includes("ui.pages"));
    assert.ok(!cli.permissions.includes("ui.pages"));
    assert.deepEqual(
        fs.readFileSync(path.join(root, "container-porter", "backend", "index.js")),
        fs.readFileSync(path.join(root, "container-porter-cli", "backend", "index.js"))
    );
});

test("export reads the injected server snapshot and writes inside plugin data", async () => {
    const paths = prepare();
    try {
        const server = addServer(paths, "survival", "Survival", 25565);
        const result = await porter.handle(request(paths, [server], "export~survival~0"));
        assert.equal(result.ok, true, JSON.stringify(result.error || {}));
        assert.equal(result.data.count, 1);
        assert.equal(path.dirname(result.data.files[0].file), path.join(paths.dataDir, "exports"));
        assert.ok(fs.existsSync(result.data.files[0].file));
        assert.ok(result.data.files[0].file.startsWith(paths.dataDir));
    } finally {
        cleanup();
    }
});

test("export rejects a server directory outside the managed servers root", async () => {
    const paths = prepare();
    try {
        const outside = path.join(paths.root, "outside");
        fs.mkdirSync(outside, { recursive: true });
        const server = addServer(paths, "survival", "Survival", 25565);
        server.dir = outside;
        const result = await porter.handle(request(paths, [server], "export~survival~0"));
        assert.equal(result.ok, false);
        assert.equal(result.error.code, "SERVER_DIR_UNSAFE");
    } finally {
        cleanup();
    }
});

test("multi-server export returns every user-target copy action", async () => {
    const paths = prepare();
    try {
        const survival = addServer(paths, "survival", "Survival", 25565);
        const creative = addServer(paths, "creative", "Survival", 25575);
        const target = path.join(paths.root, "selected-export-folder");
        fs.mkdirSync(target, { recursive: true });
        const result = await porter.handle(request(
            paths, [survival, creative], "export~survival,creative~0~" +
                encodeURIComponent(target)));
        assert.equal(result.ok, true, JSON.stringify(result.error || {}));
        assert.equal(result.data.count, 2);
        assert.equal(result.exportFiles.length, 2);
        for (const operation of result.exportFiles) {
            assert.ok(fs.existsSync(operation.source));
            assert.equal(path.dirname(operation.target), target);
        }
        assert.notEqual(result.exportFiles[0].target, result.exportFiles[1].target);
    } finally {
        cleanup();
    }
});

test("import stages server data and returns a manager registration action", async () => {
    const paths = prepare();
    try {
        const original = addServer(paths, "survival", "Survival", 25565);
        const bundle = makeBundle(paths, original);
        fs.rmSync(original.dir, { recursive: true, force: true });
        const result = await porter.handle(
            request(paths, [], "import~" + encodeURIComponent(bundle))
        );
        assert.equal(result.ok, true, JSON.stringify(result.error || {}));
        assert.equal(result.data.id, "survival");
        assert.equal(result.registerServer.id, "survival");
        assert.equal(result.registerServer.dir, path.join(paths.serversDir, "survival"));
        assert.match(result.registerServer.rconPassword, /^[A-Za-z0-9]{20}$/);
        assert.ok(result.importStagingDir.startsWith(path.join(paths.dataDir, "tmp")));
        assert.ok(fs.existsSync(result.importStagingDir));
        assert.ok(!fs.existsSync(result.registerServer.dir));
        assert.ok(result.cleanupDir.startsWith(paths.dataDir));
    } finally {
        cleanup();
    }
});

test("scan uses only the plugin exports directory", async () => {
    const paths = prepare();
    try {
        const server = addServer(paths, "survival", "Survival", 25565);
        const exported = await porter.handle(request(paths, [server], "export~survival~0"));
        assert.equal(exported.ok, true);
        const scanned = await porter.handle(request(paths, [server], "scan"));
        assert.equal(scanned.ok, true);
        assert.equal(scanned.data.dir, path.join(paths.dataDir, "exports"));
        assert.equal(scanned.data.items.length, 1);
        assert.deepEqual(scanned.data.items[0].file, exported.data.files[0].file);
    } finally {
        cleanup();
    }
});
