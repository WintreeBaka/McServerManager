"use strict";

/*
 * 玩家管理插件 · API 2 后端核心
 * ============================================================================
 * 管理器只向前端缓存提供服务器记录，前端把当前服务器记录交给本插件后端。
 * API 2 后端不再读取 servers.json、不依赖 MCSM_BACKEND / MCSM_HOME，也不启动
 * mcsm-cli，而是：
 *
 *   1. 校验服务器目录必须位于 <数据目录>/servers 内；
 *   2. 使用 filesystem.server.read/write 读取名单和 server.properties；
 *   3. 使用原生 Node RCON 连接服务器，读取在线玩家并执行在线操作；
 *   4. 服务器停止时，对可离线完成的名单操作直接原子写入文件。
 * ============================================================================
 */

const fs = require("fs");
const path = require("path");
const crypto = require("crypto");
const https = require("https");
const net = require("net");

const RCON_TIMEOUT_MS = 6000;
const RCON_IDLE_MS = 80;
const MOJANG_TIMEOUT_MS = 2500;
const MAX_TEXT = 256;

const DEFAULT_TEXTS = {
    title: "欢迎回来",
    subtitle: "",
    kickReason: "违反服务器规则",
    banReason: "违反服务器规则",
    tell: "请注意服务器规则",
    broadcast: "请遵守服务器规则，共同维护良好的游戏环境。"
};

const ACTIONS = {
    kick: { label: "踢出", glyph: "⇱", danger: false, needsPlayer: true, needsText: true },
    ban: { label: "封禁", glyph: "⛔", danger: true, needsPlayer: true, needsText: true },
    unban: { label: "解封", glyph: "✔", danger: false, needsPlayer: true },
    op: { label: "设为 OP", glyph: "★", danger: false, needsPlayer: true },
    deop: { label: "取消 OP", glyph: "☆", danger: false, needsPlayer: true },
    whitelistAdd: { label: "加入白名单", glyph: "＋", danger: false, needsPlayer: true },
    whitelistRemove: { label: "移出白名单", glyph: "－", danger: false, needsPlayer: true },
    title: { label: "发送标题", glyph: "❖", danger: false, needsPlayer: true, needsText: true },
    tell: { label: "私信", glyph: "✉", danger: false, needsPlayer: true, needsText: true },
    say: { label: "全服广播", glyph: "☎", danger: false, needsText: true },
    gamemode: { label: "切换游戏模式", glyph: "◈", danger: false, needsPlayer: true, needsText: true },
    kill: { label: "击杀", glyph: "☠", danger: true, needsPlayer: true },
    whitelistOn: { label: "开启白名单", glyph: "▣", danger: false },
    whitelistOff: { label: "关闭白名单", glyph: "▢", danger: false },
    whitelistReload: { label: "重载白名单", glyph: "⟳", danger: false }
};

const GAMEMODES = ["survival", "creative", "adventure", "spectator"];

function codedError(message, code, detail) {
    const error = new Error(message);
    error.code = code || "PLUGIN_ERROR";
    error.detail = detail || "";
    return error;
}

function createContext(options) {
    const opts = options || {};
    const pluginsDir = opts.pluginsDir || process.env.MCSM_PLUGIN_DIR || "";
    const dataDir = opts.dataDir || process.env.MCSM_PLUGIN_DATA || "";
    const permissions = Array.isArray(opts.permissions)
        ? opts.permissions.map((item) => String(item).toLowerCase())
        : null;
    if (!pluginsDir || !path.isAbsolute(String(pluginsDir))) {
        throw codedError("API 2 请求缺少有效的 pluginsDir", "BAD_CONTEXT");
    }
    if (!dataDir) {
        throw codedError("API 2 请求缺少插件数据目录", "BAD_CONTEXT");
    }
    const resolvedPluginsDir = path.resolve(String(pluginsDir));
    const root = path.dirname(resolvedPluginsDir);
    return {
        root: root,
        pluginsDir: resolvedPluginsDir,
        serversDir: path.join(root, "servers"),
        dataDir: path.resolve(String(dataDir)),
        networkAllowed: permissions ? permissions.includes("network.outbound") : true
    };
}

function canonicalPath(file) {
    const resolved = path.resolve(String(file));
    const suffix = [];
    let probe = resolved;
    while (!fs.existsSync(probe)) {
        const parent = path.dirname(probe);
        if (parent === probe) {
            break;
        }
        suffix.unshift(path.basename(probe));
        probe = parent;
    }
    let base = probe;
    try {
        base = fs.realpathSync(probe);
    } catch (error) {
        base = probe;
    }
    return path.resolve(base, ...suffix);
}

function isInside(root, candidate) {
    const relative = path.relative(root, candidate);
    return Boolean(relative) && relative !== ".." && !relative.startsWith(".." + path.sep)
        && !path.isAbsolute(relative);
}

function resolveServerDir(context, record) {
    if (!record || !String(record.id || "").trim()) {
        throw codedError("没有选定服务器", "SERVER_REQUIRED");
    }
    const serversRoot = canonicalPath(context.serversDir);
    const requested = record.dir
        ? path.resolve(String(record.dir))
        : path.resolve(context.serversDir, String(record.id));
    const serverDir = canonicalPath(requested);
    if (!isInside(serversRoot, serverDir)) {
        throw codedError("服务器目录不在受管理的 servers 目录内", "UNSAFE_SERVER_PATH",
                         "已拒绝访问：" + serverDir);
    }
    return serverDir;
}

function serverFile(context, record, name) {
    const base = resolveServerDir(context, record);
    const fileName = String(name || "");
    if (!fileName || path.basename(fileName) !== fileName || fileName === "." || fileName === "..") {
        throw codedError("非法的服务器文件名", "UNSAFE_SERVER_FILE", fileName);
    }
    return path.join(base, fileName);
}

function readText(file) {
    try {
        return fs.readFileSync(file, "utf8");
    } catch (error) {
        if (error && error.code === "ENOENT") {
            return "";
        }
        throw error;
    }
}

function readJson(file, fallback) {
    try {
        return JSON.parse(fs.readFileSync(file, "utf8"));
    } catch (error) {
        return fallback;
    }
}

function writeJson(file, value) {
    fs.mkdirSync(path.dirname(file), { recursive: true });
    const temporary = file + ".tmp-" + process.pid + "-" + Date.now();
    try {
        fs.writeFileSync(temporary, JSON.stringify(value, null, 2) + "\n", "utf8");
        fs.renameSync(temporary, file);
    } catch (error) {
        try {
            fs.unlinkSync(temporary);
        } catch (ignored) {
            // Best effort cleanup only.
        }
        throw error;
    }
}

function loadTexts(context) {
    const file = path.join(context.dataDir, "texts.json");
    let stored = null;
    if (fs.existsSync(file)) {
        stored = readJson(file, null);
    } else {
        try {
            writeJson(file, DEFAULT_TEXTS);
            stored = DEFAULT_TEXTS;
        } catch (error) {
            stored = null;
        }
    }
    const texts = {};
    Object.keys(DEFAULT_TEXTS).forEach((key) => {
        texts[key] = stored && typeof stored[key] === "string" ? stored[key] : DEFAULT_TEXTS[key];
    });
    return { texts: texts, path: file, source: stored ? "file" : "default" };
}

function saveTexts(context, values) {
    const current = loadTexts(context);
    const next = Object.assign({}, current.texts);
    Object.keys(DEFAULT_TEXTS).forEach((key) => {
        if (values && typeof values[key] === "string") {
            next[key] = ValuesText(values[key]);
        }
    });
    writeJson(current.path, next);
    return next;
}

function ValuesText(value) {
    return String(value === undefined || value === null ? "" : value)
        .replace(/[\r\n\u0000]+/g, " ")
        .slice(0, MAX_TEXT);
}

function readList(context, record, name) {
    const file = serverFile(context, record, name);
    let raw;
    try {
        raw = fs.readFileSync(file, "utf8");
    } catch (error) {
        if (error && error.code === "ENOENT") {
            return [];
        }
        throw error;
    }
    let value;
    try {
        value = JSON.parse(raw);
    } catch (error) {
        throw codedError("无法解析服务器名单：" + name, "BAD_LIST_JSON", file);
    }
    if (!Array.isArray(value)) {
        throw codedError("服务器名单必须是 JSON 数组：" + name, "BAD_LIST_JSON", file);
    }
    return value;
}

function writeList(context, record, name, list) {
    writeJson(serverFile(context, record, name), list);
}

function readProperties(context, record) {
    const text = readText(serverFile(context, record, "server.properties"));
    const map = {};
    text.split(/\r?\n/).forEach((line) => {
        const match = /^\s*([^#!\s][^=]*)=(.*)$/.exec(line);
        if (match) {
            map[match[1].trim()] = match[2].trim();
        }
    });
    return map;
}

function writeProperty(context, record, key, value) {
    const safeKey = String(key || "").trim();
    const safeValue = ValuesText(value);
    if (!/^[A-Za-z0-9._-]+$/.test(safeKey)) {
        throw codedError("非法的 server.properties 键", "BAD_PROPERTY", safeKey);
    }
    const file = serverFile(context, record, "server.properties");
    const text = readText(file);
    if (!text) {
        throw codedError("server.properties 不存在", "MISSING_PROPERTIES", file);
    }
    const lines = text.split(/\r?\n/);
    let replaced = false;
    for (let i = 0; i < lines.length; i += 1) {
        const match = /^\s*([^#!\s][^=]*)=/.exec(lines[i]);
        if (match && match[1].trim() === safeKey) {
            lines[i] = safeKey + "=" + safeValue;
            replaced = true;
        }
    }
    if (!replaced) {
        lines.push(safeKey + "=" + safeValue);
    }
    const temporary = file + ".tmp-" + process.pid + "-" + Date.now();
    try {
        fs.writeFileSync(temporary, lines.join("\n").replace(/\n+$/, "") + "\n", "utf8");
        fs.renameSync(temporary, file);
    } catch (error) {
        try {
            fs.unlinkSync(temporary);
        } catch (ignored) {
            // Best effort cleanup only.
        }
        throw error;
    }
}

function nameOf(entry) {
    return entry && entry.name ? String(entry.name) : "";
}

function uuidOf(entry) {
    return entry && entry.uuid ? String(entry.uuid) : "";
}

function withDashes(raw) {
    const hex = String(raw || "").replace(/[^0-9a-fA-F]/g, "").toLowerCase();
    if (hex.length !== 32) {
        return "";
    }
    return hex.slice(0, 8) + "-" + hex.slice(8, 12) + "-" + hex.slice(12, 16)
        + "-" + hex.slice(16, 20) + "-" + hex.slice(20);
}

function offlineUuid(name) {
    const hash = crypto.createHash("md5").update("OfflinePlayer:" + name, "utf8").digest("hex");
    return withDashes(hash);
}

function mojangUuid(name) {
    return new Promise((resolve, reject) => {
        const request = https.request({
            hostname: "api.mojang.com",
            path: "/users/profiles/minecraft/" + encodeURIComponent(name),
            method: "GET",
            headers: { "User-Agent": "McServerManager-player-admin/2.0.1" },
            timeout: MOJANG_TIMEOUT_MS
        }, (response) => {
            let text = "";
            response.setEncoding("utf8");
            response.on("data", (chunk) => {
                text += chunk;
                if (text.length > 16384) {
                    request.destroy(new Error("Mojang 响应过大"));
                }
            });
            response.on("end", () => {
                if (response.statusCode === 204 || response.statusCode === 404) {
                    reject(new Error("Mojang 没有该玩家档案"));
                    return;
                }
                if (response.statusCode !== 200) {
                    reject(new Error("Mojang HTTP " + response.statusCode));
                    return;
                }
                try {
                    const parsed = JSON.parse(text);
                    const uuid = withDashes(parsed && parsed.id);
                    if (!uuid) {
                        reject(new Error("Mojang 返回的 UUID 无效"));
                    } else {
                        resolve(uuid);
                    }
                } catch (error) {
                    reject(error);
                }
            });
        });
        request.on("timeout", () => request.destroy(new Error("Mojang 请求超时")));
        request.on("error", reject);
        request.end();
    });
}

async function resolveUuid(context, record, name) {
    const localFiles = ["usercache.json", "whitelist.json", "ops.json", "banned-players.json"];
    for (const file of localFiles) {
        const hit = readList(context, record, file)
            .find((entry) => nameOf(entry).toLowerCase() === name.toLowerCase());
        if (hit && withDashes(uuidOf(hit))) {
            return { uuid: withDashes(uuidOf(hit)), source: "local" };
        }
    }
    const properties = readProperties(context, record);
    const onlineMode = String(properties["online-mode"] || "true").toLowerCase() !== "false";
    if (!onlineMode) {
        return { uuid: offlineUuid(name), source: "offline" };
    }
    if (context.networkAllowed === false) {
        return {
            uuid: offlineUuid(name),
            source: "offline-guess",
            error: "未授予 network.outbound，跳过 Mojang 档案查询"
        };
    }
    try {
        return { uuid: await mojangUuid(name), source: "mojang" };
    } catch (error) {
        return { uuid: offlineUuid(name), source: "offline-guess", error: error.message };
    }
}

function encodePacket(id, type, body) {
    const payload = Buffer.from(String(body || ""), "utf8");
    const packet = Buffer.alloc(14 + payload.length);
    packet.writeInt32LE(packet.length - 4, 0);
    packet.writeInt32LE(id, 4);
    packet.writeInt32LE(type, 8);
    payload.copy(packet, 12);
    packet.writeUInt8(0, 12 + payload.length);
    packet.writeUInt8(0, 13 + payload.length);
    return packet;
}

function rconConfig(context, record) {
    if (context.networkAllowed === false) {
        throw codedError("未授予 network.outbound，不能连接 RCON", "NETWORK_PERMISSION");
    }
    const properties = readProperties(context, record);
    const enabled = String(properties["enable-rcon"] || "false").toLowerCase() === "true";
    if (!enabled) {
        throw codedError("服务器未启用 RCON（enable-rcon=true）", "RCON_DISABLED");
    }
    const configuredPort = Number(record.rconPort) || Number(properties["rcon.port"]) || 25575;
    if (!Number.isInteger(configuredPort) || configuredPort < 1 || configuredPort > 65535) {
        throw codedError("RCON 端口无效", "RCON_PORT");
    }
    const password = String(properties["rcon.password"] || "");
    if (!password) {
        throw codedError("server.properties 中没有 rcon.password", "RCON_PASSWORD");
    }
    return { host: "127.0.0.1", port: configuredPort, password: password };
}

function sendRcon(config, command, timeoutMs) {
    return new Promise((resolve, reject) => {
        const timeout = Number(timeoutMs) > 0 ? Number(timeoutMs) : RCON_TIMEOUT_MS;
        const socket = net.createConnection({ host: config.host, port: config.port });
        let buffer = Buffer.alloc(0);
        let authenticated = false;
        let commandId = 2;
        let chunks = [];
        let settled = false;
        let settleTimer = null;
        const timer = setTimeout(() => fail(codedError("RCON 请求超时", "RCON_TIMEOUT")), timeout);

        function cleanup() {
            clearTimeout(timer);
            clearTimeout(settleTimer);
            settleTimer = null;
        }

        function fail(error) {
            if (settled) {
                return;
            }
            settled = true;
            cleanup();
            try {
                socket.destroy();
            } catch (ignored) {
                // The process is already failing; cleanup is best effort.
            }
            reject(error);
        }

        function finish() {
            if (settled) {
                return;
            }
            settled = true;
            cleanup();
            try {
                socket.end();
            } catch (ignored) {
                // The response has already been received.
            }
            resolve(Buffer.concat(chunks).toString("utf8"));
        }

        function send(id, type, body) {
            if (!socket.destroyed) {
                socket.write(encodePacket(id, type, body));
            }
        }

        socket.setNoDelay(true);
        socket.on("connect", () => {
            send(1, 3, config.password);
        });
        socket.on("data", (chunk) => {
            buffer = Buffer.concat([buffer, chunk]);
            while (buffer.length >= 4) {
                const length = buffer.readInt32LE(0);
                if (length < 10 || length > 4 * 1024 * 1024) {
                    fail(codedError("RCON 响应包长度无效", "RCON_PROTOCOL"));
                    return;
                }
                if (buffer.length < length + 4) {
                    return;
                }
                const packetId = buffer.readInt32LE(4);
                const type = buffer.readInt32LE(8);
                const body = buffer.subarray(12, length + 2);
                buffer = buffer.subarray(length + 4);

                if (type === 2) {
                    if (packetId === -1) {
                        fail(codedError("RCON 密码错误", "RCON_AUTH"));
                        return;
                    }
                    authenticated = true;
                    commandId = packetId + 1;
                    send(commandId, 2, command);
                    continue;
                }
                if (type === 0 && authenticated && packetId === commandId) {
                    chunks.push(body);
                    clearTimeout(settleTimer);
                    settleTimer = setTimeout(finish, RCON_IDLE_MS);
                }
            }
        });
        socket.on("error", (error) => fail(codedError("无法连接 RCON：" + error.message,
                                                     "RCON_UNAVAILABLE")));
        socket.on("close", () => {
            if (!settled && !authenticated) {
                fail(codedError("RCON 连接在认证前关闭", "RCON_UNAVAILABLE"));
            }
        });
    });
}

async function rconExec(context, record, command, options) {
    const opts = options || {};
    return sendRcon(rconConfig(context, record), command, opts.timeoutMs);
}

function parseListResponse(text) {
    const flat = String(text || "").trim();
    const match = /There are (\d+) of a max(?: of)? (\d+) players online/i.exec(flat);
    let names = [];
    const colon = flat.indexOf(":");
    if (colon >= 0) {
        const rest = flat.slice(colon + 1).trim();
        if (rest) {
            names = rest.split(/\s*,\s*/).map((name) => name.trim()).filter(Boolean);
        }
    }
    return {
        names: names,
        count: match ? Number(match[1]) : names.length,
        max: match ? Number(match[2]) : null
    };
}

async function probe(context, record, options) {
    const opts = Object.assign({ timeoutMs: 2500 }, options || {});
    const response = await rconExec(context, record, "list", opts);
    return parseListResponse(response);
}

function textComponent(text, color) {
    return JSON.stringify({ text: String(text), color: color });
}

function upsertListEntry(list, name, extra) {
    const result = list.slice();
    const index = result.findIndex((entry) => nameOf(entry).toLowerCase() === name.toLowerCase());
    if (index >= 0) {
        result[index] = Object.assign({}, result[index], extra);
    } else {
        result.push(Object.assign({ name: name }, extra));
    }
    return result;
}

function removeListEntry(list, name) {
    return list.filter((entry) => nameOf(entry).toLowerCase() !== name.toLowerCase());
}

function nowIso() {
    return new Date().toISOString();
}

async function performAction(context, record, action, player, value, value2, options) {
    const opts = options || {};
    const meta = ACTIONS[action];
    const warnings = [];
    if (!meta) {
        return { ok: false, action: action, player: player, message: "未知操作：" + action,
                 response: "", via: "", warnings: warnings };
    }
    if (!record) {
        return { ok: false, action: action, player: player, message: "没有可用的服务器",
                 response: "", via: "", warnings: warnings };
    }

    const name = String(player || "").trim();
    let text = ValuesText(value);
    let sub = ValuesText(value2);
    const texts = loadTexts(context).texts;
    if (!text) {
        if (action === "kick") {
            text = texts.kickReason;
        } else if (action === "ban") {
            text = texts.banReason;
        } else if (action === "title") {
            text = texts.title;
        } else if (action === "tell") {
            text = texts.tell;
        }
    }
    if (!sub && action === "title") {
        sub = texts.subtitle;
    }
    if (meta.needsPlayer && !name) {
        return { ok: false, action: action, player: name, message: "缺少玩家名",
                 response: "", via: "", warnings: warnings };
    }
    if (name && !/^[A-Za-z0-9_]{1,16}$/.test(name)) {
        return { ok: false, action: action, player: name,
                 message: "玩家名不合法（只允许字母、数字、下划线，1-16 位）",
                 response: "", via: "", warnings: warnings };
    }

    let online = null;
    let rconAvailable = false;
    try {
        online = await probe(context, record);
        rconAvailable = true;
    } catch (error) {
        online = { ok: false, error: error.message || String(error) };
    }
    const running = rconAvailable;
    if (!running && String(record.status || "").toLowerCase() === "running") {
        return done(false,
                    "服务器正在运行但 RCON 不可用，已拒绝直接修改玩家文件。请在 server.properties 中启用 enable-rcon=true 并配置 rcon.password 后重启服务器",
                    "", "rcon", warnings);
    }

    async function rcon(command) {
        return rconExec(context, record, command, opts);
    }

    try {
        if (running) {
            switch (action) {
            case "kick":
                return done(true, "已踢出 " + name,
                            await rcon("kick " + name + (text ? " " + text : "")), "rcon", warnings);
            case "ban":
                return done(true, "已封禁 " + name,
                            await rcon("ban " + name + (text ? " " + text : "")), "rcon", warnings);
            case "unban":
                return done(true, "已解除封禁 " + name, await rcon("pardon " + name), "rcon", warnings);
            case "op":
                return done(true, "已将 " + name + " 设为 OP", await rcon("op " + name), "rcon", warnings);
            case "deop":
                return done(true, "已取消 " + name + " 的 OP", await rcon("deop " + name), "rcon", warnings);
            case "whitelistAdd":
                return done(true, "已将 " + name + " 加入白名单",
                            await rcon("whitelist add " + name), "rcon", warnings);
            case "whitelistRemove":
                return done(true, "已将 " + name + " 移出白名单",
                            await rcon("whitelist remove " + name), "rcon", warnings);
            case "whitelistOn":
                return done(true, "已开启白名单", await rcon("whitelist on"), "rcon", warnings);
            case "whitelistOff":
                return done(true, "已关闭白名单", await rcon("whitelist off"), "rcon", warnings);
            case "whitelistReload":
                return done(true, "已重载白名单文件", await rcon("whitelist reload"), "rcon", warnings);
            case "title": {
                const body = text || "欢迎回来";
                await rcon("title " + name + " times 10 70 20");
                if (sub) {
                    await rcon("title " + name + " subtitle " + textComponent(sub, "gray"));
                }
                return done(true, "已向 " + name + " 发送标题",
                            await rcon("title " + name + " title " + textComponent(body, "gold")),
                            "rcon", warnings);
            }
            case "tell":
                return done(true, "已私信 " + name,
                            await rcon("tell " + name + " " + (text || "请注意服务器规则")),
                            "rcon", warnings);
            case "say":
                return done(true, "已全服广播", await rcon("say " + (text || "")), "rcon", warnings);
            case "gamemode": {
                const mode = GAMEMODES.indexOf(text) >= 0 ? text : "survival";
                return done(true, "已将 " + name + " 切换为 " + mode,
                            await rcon("gamemode " + mode + " " + name), "rcon", warnings);
            }
            case "kill":
                return done(true, "已击杀 " + name, await rcon("kill " + name), "rcon", warnings);
            default:
                break;
            }
        }

        warnings.push("服务器未运行或 RCON 不可用（" + (online.error || "未知原因")
                      + "），已直接修改服务器名单文件，重启后生效");
        switch (action) {
        case "whitelistAdd": {
            const resolved = await resolveUuid(context, record, name);
            noteUuid(warnings, resolved, name);
            const list = upsertListEntry(readList(context, record, "whitelist.json"), name,
                                         { uuid: resolved.uuid });
            writeList(context, record, "whitelist.json", list);
            return done(true, "已将 " + name + " 写入 whitelist.json（离线写入）", "", "file", warnings);
        }
        case "whitelistRemove": {
            const list = removeListEntry(readList(context, record, "whitelist.json"), name);
            writeList(context, record, "whitelist.json", list);
            return done(true, "已从 whitelist.json 移除 " + name, "", "file", warnings);
        }
        case "whitelistOn":
        case "whitelistOff":
            writeProperty(context, record, "white-list", action === "whitelistOn" ? "true" : "false");
            warnings.push("已修改 server.properties；需要重启服务器（或使用 /whitelist reload）后生效");
            return done(true, "已写入 server.properties 的 white-list 设置", "", "file", warnings);
        case "whitelistReload":
            warnings.push("重载白名单需要服务器处于运行状态");
            return done(false, "服务器未运行，无法重载白名单", "", "file", warnings);
        case "op": {
            const resolved = await resolveUuid(context, record, name);
            noteUuid(warnings, resolved, name);
            const list = upsertListEntry(readList(context, record, "ops.json"), name,
                                         { uuid: resolved.uuid, level: 4, bypassesPlayerLimit: false });
            writeList(context, record, "ops.json", list);
            return done(true, "已将 " + name + " 写入 ops.json（离线写入）", "", "file", warnings);
        }
        case "deop": {
            const list = removeListEntry(readList(context, record, "ops.json"), name);
            writeList(context, record, "ops.json", list);
            return done(true, "已从 ops.json 移除 " + name, "", "file", warnings);
        }
        case "ban": {
            const resolved = await resolveUuid(context, record, name);
            noteUuid(warnings, resolved, name);
            const list = upsertListEntry(readList(context, record, "banned-players.json"), name, {
                uuid: resolved.uuid,
                created: nowIso().replace("T", " ").slice(0, 19) + " +0000",
                source: "McServerManager",
                expires: "forever",
                reason: text || "Banned by an operator."
            });
            writeList(context, record, "banned-players.json", list);
            return done(true, "已将 " + name + " 写入 banned-players.json（离线写入）",
                        "", "file", warnings);
        }
        case "unban": {
            const list = removeListEntry(readList(context, record, "banned-players.json"), name);
            writeList(context, record, "banned-players.json", list);
            return done(true, "已从 banned-players.json 移除 " + name, "", "file", warnings);
        }
        default:
            return done(false, ACTIONS[action].label + " 需要服务器处于运行状态（RCON 不可用）",
                        "", "file", warnings);
        }
    } catch (error) {
        return done(false, error.message || String(error), "", running ? "rcon" : "file", warnings);
    }

    function done(ok, message, response, via, list) {
        return {
            ok: ok,
            action: action,
            player: name,
            message: message,
            response: response || "",
            via: via,
            warnings: list || []
        };
    }

    function noteUuid(list, resolved, playerName) {
        if (resolved.source === "offline-guess") {
            list.push("在线模式（online-mode=true）下未能从 Mojang 查到 " + playerName
                      + " 的 UUID，已按离线 UUID 写入；若加入后无法生效，请在服务器运行时重做一次");
        } else if (resolved.source === "mojang") {
            list.push("已通过 Mojang 档案接口解析 " + playerName + " 的正版 UUID");
        }
    }
}

function summarize(record) {
    if (!record) {
        return null;
    }
    return {
        id: String(record.id || ""),
        name: String(record.name || record.id || ""),
        type: String(record.type || ""),
        mcVersion: String(record.mcVersion || ""),
        status: String(record.status || "unknown"),
        running: String(record.status || "").toLowerCase() === "running",
        port: Number(record.port) || 0,
        rconPort: Number(record.rconPort) || 0,
        memory: String(record.memory || "")
    };
}

async function buildDashboard(context, record, servers) {
    const summaries = (Array.isArray(servers) ? servers : [])
        .filter((entry) => entry && entry.id)
        .map(summarize);
    const warnings = [];
    if (!record) {
        return {
            servers: summaries,
            server: null,
            online: { names: [], count: 0, max: null },
            rcon: { ok: false, error: "没有选定服务器" },
            whitelist: [],
            ops: [],
            banned: [],
            known: [],
            properties: {},
            texts: loadTexts(context).texts,
            actions: Object.keys(ACTIONS).map((key) => Object.assign({ id: key }, ACTIONS[key])),
            gamemodes: GAMEMODES,
            warnings: summaries.length ? ["请先在「服务器」页选中一台服务器"] : ["还没有可管理的服务器"]
        };
    }

    let online = { names: [], count: 0, max: null };
    let rcon = { ok: false, error: "" };
    try {
        online = await probe(context, record);
        rcon = { ok: true, error: "" };
    } catch (error) {
        rcon = { ok: false, error: error.message || String(error) };
    }

    const whitelist = readList(context, record, "whitelist.json")
        .map((entry) => ({ name: nameOf(entry), uuid: uuidOf(entry) }));
    const ops = readList(context, record, "ops.json")
        .map((entry) => ({ name: nameOf(entry), uuid: uuidOf(entry), level: entry.level || 4 }));
    const banned = readList(context, record, "banned-players.json")
        .map((entry) => ({ name: nameOf(entry), uuid: uuidOf(entry),
                           reason: entry.reason || "", expires: entry.expires || "" }));
    const known = readList(context, record, "usercache.json")
        .map((entry) => ({ name: nameOf(entry), uuid: uuidOf(entry) }));
    const properties = readProperties(context, record);
    const texts = loadTexts(context);

    if (!rcon.ok) {
        warnings.push("无法连接 RCON：" + rcon.error);
        if (String(record.status || "").toLowerCase() === "running") {
            warnings.push("服务器记录为运行中但 RCON 不可用；玩家操作会被拒绝，请启用 enable-rcon 并配置 rcon.password 后重启");
        } else {
            warnings.push("服务器未运行；名单操作会写入磁盘文件并在下次启动时生效，需要在线执行的操作不可用");
        }
    }

    return {
        servers: summaries,
        server: summarize(record),
        online: online,
        rcon: rcon,
        whitelist: whitelist,
        ops: ops,
        banned: banned,
        known: known,
        properties: {
            "white-list": String(properties["white-list"] || "false").toLowerCase() === "true",
            "online-mode": String(properties["online-mode"] || "true").toLowerCase() !== "false",
            "max-players": properties["max-players"] || ""
        },
        texts: texts.texts,
        textsPath: texts.path,
        textsSource: texts.source,
        actions: Object.keys(ACTIONS).map((key) => Object.assign({ id: key }, ACTIONS[key])),
        gamemodes: GAMEMODES,
        warnings: warnings
    };
}

module.exports = {
    ACTIONS,
    DEFAULT_TEXTS,
    GAMEMODES,
    buildDashboard,
    canonicalPath,
    createContext,
    isInside,
    loadTexts,
    mojangUuid,
    offlineUuid,
    parseListResponse,
    performAction,
    probe,
    readJson,
    readList,
    readProperties,
    readText,
    resolveServerDir,
    resolveUuid,
    rconConfig,
    rconExec,
    saveTexts,
    sendRcon,
    serverFile,
    summarize,
    writeJson,
    writeList,
    writeProperty
};
