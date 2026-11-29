"use strict";

/*
 * 玩家管理插件 · API 2 后端入口
 * ============================================================================
 * 管理器为每次调用启动一个短进程：stdin 读取一行 JSON，stdout 返回一行 JSON。
 * 请求上下文的 pluginsDir/dataDir 由管理器注入；服务器记录由前端从
 * mcsm.servers.list() 缓存传入，因此本插件不再读取全局 servers.json。
 *
 * 支持的方法：
 *   health | info | describe
 *   dashboard | lists  {server, servers}
 *   act | do           {server, action, player, value, value2}
 *   texts              {set?}
 *   run|base64url(JSON payload)
 *   生命周期钩子
 * ============================================================================
 */

const fs = require("fs");
const path = require("path");
const readline = require("readline");
const core = require("./lib/mcsm");

const PLUGIN_ID = "com.mcsm.player-admin";

function readManifest() {
    const candidates = [
        path.join(__dirname, "..", "plugin.json"),
        path.join(__dirname, "plugin.json")
    ];
    for (const file of candidates) {
        try {
            return JSON.parse(fs.readFileSync(file, "utf8"));
        } catch (error) {
            // Try the next location; the package layout is stable, but tests may
            // load this module from a temporary directory.
        }
    }
    return {};
}

const MANIFEST = readManifest();
const PLUGIN_VERSION = String(MANIFEST.version || "2.0.0");

function reply(object) {
    process.stdout.write(JSON.stringify(object) + "\n");
}

function fail(code, message, detail, data) {
    return {
        ok: false,
        error: { code: code, message: message, detail: detail || "" },
        data: data
    };
}

function decodeRunPayload(method) {
    const prefix = "run|";
    if (!String(method || "").startsWith(prefix)) {
        return null;
    }
    const token = String(method).slice(prefix.length);
    try {
        const parsed = JSON.parse(Buffer.from(token, "base64url").toString("utf8"));
        return parsed && typeof parsed === "object" ? parsed : null;
    } catch (error) {
        throw Object.assign(new Error("按钮参数无效：" + error.message), {
            code: "BAD_BUTTON_PAYLOAD"
        });
    }
}

function parseServer(value) {
    if (value === undefined || value === null || value === "") {
        return null;
    }
    if (typeof value === "object" && !Array.isArray(value)) {
        return value;
    }
    if (typeof value === "string") {
        const text = value.trim();
        if (!text) {
            return null;
        }
        if (text.charAt(0) === "{") {
            try {
                return JSON.parse(text);
            } catch (error) {
                throw Object.assign(new Error("服务器记录不是有效 JSON：" + error.message), {
                    code: "BAD_SERVER_RECORD"
                });
            }
        }
        return { id: text, name: text };
    }
    throw Object.assign(new Error("服务器记录类型无效"), { code: "BAD_SERVER_RECORD" });
}

function parseServers(value) {
    if (!Array.isArray(value)) {
        return [];
    }
    return value.filter((entry) => entry && typeof entry === "object");
}

function compactRecord(record) {
    if (!record) {
        return null;
    }
    return {
        id: String(record.id || ""),
        name: String(record.name || record.id || ""),
        type: String(record.type || ""),
        mcVersion: String(record.mcVersion || ""),
        status: String(record.status || ""),
        port: Number(record.port) || 0,
        rconPort: Number(record.rconPort) || 0,
        dir: String(record.dir || ""),
        memory: String(record.memory || "")
    };
}

function operationData(result) {
    return {
        ok: Boolean(result.ok),
        action: String(result.action || ""),
        player: String(result.player || ""),
        summary: String(result.message || ""),
        message: String(result.message || ""),
        response: String(result.response || ""),
        via: String(result.via || ""),
        warnings: Array.isArray(result.warnings) ? result.warnings : []
    };
}

async function act(context, params) {
    const record = parseServer(params.server);
    const result = await core.performAction(
        context,
        record,
        String(params.action || ""),
        params.player,
        params.value !== undefined ? params.value : params.reason,
        params.value2
    );
    const data = operationData(result);
    if (!result.ok) {
        return fail("ACTION_FAILED", data.message || "玩家操作失败", data.response, data);
    }
    return { ok: true, data: data, warnings: data.warnings };
}

async function handle(request) {
    const params = request.params && typeof request.params === "object" ? request.params : {};

    switch (request.method) {
    case "health":
        return {
            ok: true,
            data: {
                ok: true,
                plugin: PLUGIN_ID,
                version: PLUGIN_VERSION,
                apiVersion: Number(request.apiVersion) || 2
            }
        };
    case "info":
    case "describe":
        return {
            ok: true,
            data: {
                name: String(MANIFEST.name || "玩家管理"),
                id: PLUGIN_ID,
                version: PLUGIN_VERSION,
                apiVersion: 2,
                scope: String(MANIFEST.scope || "global"),
                capabilities: ["dashboard", "act", "lists", "hooks", "texts",
                               "whitelist", "banned", "ops", "title", "kick", "ban"],
                actions: Object.keys(core.ACTIONS)
            }
        };
    default:
        break;
    }

    const context = core.createContext({
        pluginsDir: request.pluginsDir,
        dataDir: request.dataDir,
        permissions: request.permissions
    });

    switch (request.method) {
    case "dashboard":
    case "lists": {
        const data = await core.buildDashboard(
            context,
            parseServer(params.server),
            parseServers(params.servers)
        );
        return { ok: true, data: data, warnings: data.warnings };
    }

    case "texts": {
        if (params.set && typeof params.set === "object") {
            const texts = core.saveTexts(context, params.set);
            return {
                ok: true,
                data: { texts: texts, path: path.join(context.dataDir, "texts.json") }
            };
        }
        const current = core.loadTexts(context);
        return {
            ok: true,
            data: { texts: current.texts, path: current.path, source: current.source }
        };
    }

    case "act":
    case "do":
        return act(context, params);

    case "plugin.install":
    case "plugin.enable":
        return {
            ok: true,
            data: { acknowledged: true },
            log: ["玩家管理插件已就绪。请先在「服务器」页选中服务器，再打开玩家管理页面。"]
        };

    case "plugin.disable":
    case "plugin.uninstall":
        return { ok: true, data: { acknowledged: true } };

    case "server.afterStart":
    case "server.afterStop": {
        const eventServer = parseServer(params.server);
        const id = eventServer ? String(eventServer.id || "") : "";
        return {
            ok: true,
            data: { event: request.method, server: id },
            log: ["玩家管理：服务器 " + id + " 状态已变化，面板会在下次刷新时同步"]
        };
    }

    default:
        break;
    }

    let encoded;
    try {
        encoded = decodeRunPayload(request.method);
    } catch (error) {
        return fail(error.code || "BAD_BUTTON_PAYLOAD", error.message);
    }
    if (encoded) {
        return act(context, encoded);
    }
    return fail("METHOD_NOT_FOUND", "未实现的方法：" + request.method);
}

const reader = readline.createInterface({ input: process.stdin, terminal: false });
reader.on("line", (line) => {
    const trimmed = String(line || "").trim();
    if (!trimmed) {
        return;
    }
    let request = {};
    try {
        request = JSON.parse(trimmed);
    } catch (error) {
        reply(fail("BAD_JSON", "无法解析请求：" + error.message));
        return;
    }
    Promise.resolve()
        .then(() => handle(request))
        .then((result) => reply(result))
        .catch((error) => {
            if (error && error.code) {
                reply(fail(error.code, error.message, error.detail));
                return;
            }
            reply(fail("PLUGIN_ERROR", error && error.message ? error.message : String(error),
                       "详见管理器插件日志"));
        });
});
