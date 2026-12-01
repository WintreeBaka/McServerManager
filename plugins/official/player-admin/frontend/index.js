/*
 * 玩家管理插件 · API 2 前端
 * ============================================================================
 * 页面只读取 mcsm.servers.list() 的缓存快照，把当前服务器安全记录传给插件
 * 后端。表格勾选的玩家名用于批量操作；后端负责 RCON 或离线名单文件写入。
 * ============================================================================
 */
(function () {
    "use strict";

    var pluginId = mcsm.plugin.id;
    var pageId = mcsm.ui.registerPage({
        id: "player-admin",
        title: "玩家管理",
        icon: "☺",
        subtitle: "在线玩家、白名单、OP 与封禁名单的统一管理"
    });

    var dashboard = {
        servers: [],
        server: null,
        online: { names: [], count: 0, max: null },
        rcon: { ok: false, error: "尚未连接" },
        whitelist: [],
        ops: [],
        banned: [],
        known: [],
        properties: {},
        texts: {},
        textsPath: "",
        textsSource: "",
        warnings: []
    };
    var selections = {
        online: [],
        whitelist: [],
        ops: [],
        banned: [],
        known: []
    };
    var lastServerId = "";
    var lastResult = "勾选玩家后使用操作按钮。所有 RCON 命令都由插件后端直接发送，不经过 mcsm-cli。";
    var busy = false;
    var requestSerial = 0;
    var KNOWN_LIMIT = 100;
    var MAX_BATCH = 40;

    function text(value) {
        return String(value === undefined || value === null ? "" : value);
    }

    function clip(value, length) {
        var source = text(value);
        return source.length > length ? source.slice(0, length - 1) + "…" : source;
    }

    function hasOwn(object, key) {
        return Object.prototype.hasOwnProperty.call(object, key);
    }

    function findServer(records, id) {
        for (var i = 0; i < records.length; i += 1) {
            if (records[i] && records[i].id === id) {
                return records[i];
            }
        }
        return null;
    }

    function compactServer(record) {
        if (!record) {
            return null;
        }
        return {
            id: text(record.id),
            name: text(record.name || record.id),
            type: text(record.type),
            mcVersion: text(record.mcVersion),
            status: text(record.status),
            port: Number(record.port) || 0,
            rconPort: Number(record.rconPort) || 0,
            dir: text(record.dir),
            memory: text(record.memory)
        };
    }

    function selectedRecord() {
        var records = mcsm.servers.list() || [];
        var current = findServer(records, mcsm.servers.selected());
        if (!current && records.length === 1) {
            current = records[0];
        }
        return current;
    }

    function compactServers(records) {
        var result = [];
        for (var i = 0; i < records.length; i += 1) {
            var compact = compactServer(records[i]);
            if (compact && compact.id) {
                result.push(compact);
            }
        }
        return result;
    }

    function invoke(method, params, callback) {
        var args = [
            "plugin", "call",
            "--name", pluginId,
            "--method", method,
            "--params", JSON.stringify(params || {})
        ];
        try {
            mcsm.backend.invoke(args, function (reply) {
                callback(unwrap(reply));
            });
        } catch (error) {
            callback({ ok: false, message: "无法调用插件后端：" + text(error && error.message) });
        }
    }

    /// plugin call 的外层是命令结果，插件自己的 JSON 结果在 reply.data 中。
    function unwrap(reply) {
        if (!reply || !reply.ok) {
            var outerError = reply && reply.error;
            var outerMessage = typeof outerError === "string"
                ? outerError
                : text(outerError && outerError.message);
            return {
                ok: false,
                code: text((reply && reply.code) || (outerError && outerError.code)),
                message: text(outerMessage || (reply && reply.message) || "插件后端调用失败")
            };
        }
        var wrapper = reply.data || {};
        if (!hasOwn(wrapper, "ok")) {
            return { ok: true, data: wrapper, warnings: reply.warnings || [] };
        }
        if (!wrapper.ok) {
            var innerError = wrapper.error || {};
            return {
                ok: false,
                code: text(innerError.code),
                message: text(innerError.message || "插件后端返回失败"),
                detail: text(innerError.detail),
                data: wrapper.data
            };
        }
        return {
            ok: true,
            data: wrapper.data || {},
            warnings: wrapper.warnings || reply.warnings || []
        };
    }

    function statusLabel(status, running) {
        if (running) {
            return "运行中";
        }
        var value = text(status).toLowerCase();
        if (value === "starting") return "正在启动";
        if (value === "stopping") return "正在停止";
        if (value === "error") return "异常";
        if (value === "stopped") return "已停止";
        return value ? text(status) : "未知";
    }

    function playerTargets() {
        var result = [];
        function add(values) {
            for (var i = 0; i < values.length; i += 1) {
                var name = text(values[i]);
                if (name && result.indexOf(name) < 0) {
                    result.push(name);
                }
            }
        }
        add(selections.online);
        add(selections.known);
        return result;
    }

    function targetsFor(action) {
        if (action === "whitelistRemove") return selections.whitelist.slice();
        if (action === "unban") return selections.banned.slice();
        if (action === "deop") {
            var withOps = selections.online.slice();
            for (var i = 0; i < selections.ops.length; i += 1) {
                if (withOps.indexOf(selections.ops[i]) < 0) withOps.push(selections.ops[i]);
            }
            return withOps;
        }
        if (action === "whitelistOn" || action === "whitelistOff"
                || action === "whitelistReload" || action === "say") {
            return [""];
        }
        return playerTargets();
    }

    function targetHint(action) {
        if (action === "whitelistRemove") return "请先在「白名单」表中勾选玩家";
        if (action === "unban") return "请先在「封禁名单」表中勾选玩家";
        if (action === "deop") return "请先在「在线玩家」或「OP 名单」中勾选玩家";
        return "请先在「在线玩家」或「已知玩家」表中勾选玩家";
    }

    function pruneSelections() {
        function keep(values, rows) {
            var allowed = {};
            for (var i = 0; i < rows.length; i += 1) allowed[rows[i]] = true;
            var result = [];
            for (var j = 0; j < values.length; j += 1) {
                if (allowed[values[j]]) result.push(values[j]);
            }
            return result;
        }
        selections.online = keep(selections.online, dashboard.online.names || []);
        selections.whitelist = keep(selections.whitelist, namesOf(dashboard.whitelist));
        selections.ops = keep(selections.ops, namesOf(dashboard.ops));
        selections.banned = keep(selections.banned, namesOf(dashboard.banned));
        selections.known = keep(selections.known, namesOf(dashboard.known));
    }

    function namesOf(entries) {
        var result = [];
        for (var i = 0; i < entries.length; i += 1) {
            if (entries[i] && entries[i].name) result.push(entries[i].name);
        }
        return result;
    }

    function dataTable(title, columns, rows, key, rowIds, selected) {
        return {
            type: "table",
            title: title,
            columns: columns,
            rows: rows,
            selectable: true,
            key: key,
            rowIds: rowIds,
            selected: selected
        };
    }

    function render() {
        var records = mcsm.servers.list() || [];
        var current = dashboard.server || compactServer(selectedRecord());
        dashboard.servers = compactServers(records);
        pruneSelections();

        var blocks = [];
        blocks.push({
            type: "text",
            style: "hint",
            text: "按管理器当前选中的服务器工作。运行中的服务器通过 RCON 执行；停止时可安全修改白名单、OP 与封禁名单文件。"
        });
        if (busy) {
            blocks.push({ type: "text", style: "caption", text: "正在执行操作，请稍候…" });
        }

        if (!current) {
            blocks.push({ type: "heading", text: "未选择服务器" });
            blocks.push({
                type: "text",
                style: "hint",
                text: records.length > 1
                    ? "请先在「服务器」页选择一台服务器，再回到这里。"
                    : "还没有服务器，请先在「服务器」页新建或导入一台。"
            });
            blocks.push({
                type: "buttons",
                items: [{ label: "重新检测", action: "refresh", level: "outline" }]
            });
            blocks.push({ type: "log", title: "操作日志", text: lastResult });
            mcsm.ui.setPageContent(pageId, blocks);
            return;
        }

        var onlineCount = Number(dashboard.online.count) || (dashboard.online.names || []).length;
        var onlineMax = dashboard.online.max ? " / " + dashboard.online.max : "";
        blocks.push({
            type: "keyvalue",
            items: [
                ["当前服务器", current.name + "（" + current.id + "）"],
                ["运行状态", statusLabel(current.status, current.status === "running")],
                ["在线玩家", onlineCount + onlineMax],
                ["RCON", dashboard.rcon.ok ? "已连接" : "不可用：" + text(dashboard.rcon.error)],
                ["白名单", dashboard.properties["white-list"] ? "开启" : "关闭"]
            ]
        });

        if (dashboard.warnings && dashboard.warnings.length) {
            blocks.push({
                type: "text",
                style: "caption",
                text: dashboard.warnings.join("；")
            });
        }
        blocks.push({
            type: "buttons",
            items: [
                { label: "刷新数据", action: "refresh", level: "outline" },
                { label: "全不选", action: "clear-selection", level: "outline" }
            ]
        });

        blocks.push({ type: "divider" });
        blocks.push({ type: "heading", text: "在线玩家" });
        var onlineRows = [];
        var onlineIds = [];
        for (var i = 0; i < (dashboard.online.names || []).length; i += 1) {
            var player = text(dashboard.online.names[i]);
            onlineIds.push(player);
            onlineRows.push([player, "在线"]);
        }
        if (onlineRows.length) {
            blocks.push(dataTable("在线玩家", ["玩家", "状态"], onlineRows,
                                  "online", onlineIds, selections.online));
        } else {
            blocks.push({
                type: "text",
                style: "caption",
                text: dashboard.rcon.ok ? "当前没有在线玩家。" : "无法通过 RCON 查询在线玩家。"
            });
        }
        blocks.push({
            type: "buttons",
            items: [
                { label: "踢出", action: "kick", level: "outline" },
                { label: "封禁", action: "ban", level: "danger" },
                { label: "发送标题", action: "title", level: "soft" },
                { label: "私信", action: "tell", level: "soft" },
                { label: "击杀", action: "kill", level: "danger" },
                { label: "设为 OP", action: "op", level: "outline" },
                { label: "取消 OP", action: "deop", level: "outline" },
                { label: "加入白名单", action: "whitelistAdd", level: "outline" }
            ]
        });
        blocks.push({
            type: "buttons",
            items: [
                { label: "生存模式", action: "mode-survival", level: "ghost" },
                { label: "创造模式", action: "mode-creative", level: "ghost" },
                { label: "冒险模式", action: "mode-adventure", level: "ghost" },
                { label: "旁观模式", action: "mode-spectator", level: "ghost" },
                { label: "全服规则提醒", action: "say", level: "soft" }
            ]
        });
        blocks.push({
            type: "text",
            style: "caption",
            text: "玩家操作会作用于「在线玩家」和「已知玩家」表中勾选的玩家；离线玩家仅支持名单类操作。"
        });

        blocks.push({ type: "divider" });
        blocks.push({ type: "heading", text: "白名单" });
        var whitelistRows = [];
        var whitelistIds = [];
        for (var w = 0; w < dashboard.whitelist.length; w += 1) {
            var allowed = dashboard.whitelist[w];
            whitelistIds.push(text(allowed.name));
            whitelistRows.push([text(allowed.name), clip(allowed.uuid, 36)]);
        }
        if (whitelistRows.length) {
            blocks.push(dataTable("白名单玩家", ["玩家", "UUID"], whitelistRows,
                                  "whitelist", whitelistIds, selections.whitelist));
        } else {
            blocks.push({ type: "text", style: "caption", text: "白名单为空。" });
        }
        blocks.push({
            type: "buttons",
            items: [
                { label: "移出白名单", action: "whitelistRemove", level: "outline" },
                { label: "开启白名单", action: "whitelistOn", level: "outline" },
                { label: "关闭白名单", action: "whitelistOff", level: "outline" },
                { label: "重载白名单", action: "whitelistReload", level: "soft" }
            ]
        });

        blocks.push({ type: "divider" });
        blocks.push({ type: "heading", text: "OP 名单" });
        var opRows = [];
        var opIds = [];
        for (var o = 0; o < dashboard.ops.length; o += 1) {
            var operator = dashboard.ops[o];
            opIds.push(text(operator.name));
            opRows.push([text(operator.name), text(operator.level || 4), clip(operator.uuid, 36)]);
        }
        if (opRows.length) {
            blocks.push(dataTable("服务器 OP", ["玩家", "等级", "UUID"], opRows,
                                  "ops", opIds, selections.ops));
        } else {
            blocks.push({ type: "text", style: "caption", text: "服务器暂时没有 OP。" });
        }
        blocks.push({
            type: "buttons",
            items: [
                { label: "取消选中 OP", action: "deop", level: "outline" }
            ]
        });

        blocks.push({ type: "divider" });
        blocks.push({ type: "heading", text: "封禁名单" });
        var banRows = [];
        var banIds = [];
        for (var b = 0; b < dashboard.banned.length; b += 1) {
            var banned = dashboard.banned[b];
            banIds.push(text(banned.name));
            banRows.push([text(banned.name), clip(banned.reason, 42), text(banned.expires)]);
        }
        if (banRows.length) {
            blocks.push(dataTable("封禁玩家", ["玩家", "理由", "到期"], banRows,
                                  "banned", banIds, selections.banned));
        } else {
            blocks.push({ type: "text", style: "caption", text: "封禁名单为空。" });
        }
        blocks.push({
            type: "buttons",
            items: [
                { label: "解除封禁", action: "unban", level: "outline" }
            ]
        });

        blocks.push({ type: "divider" });
        blocks.push({ type: "heading", text: "已知玩家" });
        var knownRows = [];
        var knownIds = [];
        var limit = Math.min(dashboard.known.length, KNOWN_LIMIT);
        for (var k = 0; k < limit; k += 1) {
            var known = dashboard.known[k];
            knownIds.push(text(known.name));
            knownRows.push([text(known.name), clip(known.uuid, 36)]);
        }
        if (knownRows.length) {
            blocks.push(dataTable("玩家缓存", ["玩家", "UUID"], knownRows,
                                  "known", knownIds, selections.known));
            if (dashboard.known.length > limit) {
                blocks.push({
                    type: "text",
                    style: "caption",
                    text: "只显示前 " + limit + " 位已知玩家，共 " + dashboard.known.length + " 位。"
                });
            }
        } else {
            blocks.push({ type: "text", style: "caption", text: "还没有已知玩家缓存。" });
        }

        blocks.push({ type: "divider" });
        blocks.push({ type: "heading", text: "提示文案" });
        blocks.push({
            type: "keyvalue",
            items: [
                ["标题", text(dashboard.texts.title)],
                ["副标题", text(dashboard.texts.subtitle) || "（空）"],
                ["踢出理由", text(dashboard.texts.kickReason)],
                ["封禁理由", text(dashboard.texts.banReason)],
                ["私信", text(dashboard.texts.tell)],
                ["全服提醒", text(dashboard.texts.broadcast)]
            ]
        });
        blocks.push({
            type: "text",
            style: "caption",
            text: "文案位于 " + (dashboard.textsPath || "插件私有 data/texts.json")
                + "，修改后点击「刷新数据」即可重新载入。"
        });

        blocks.push({ type: "log", title: "操作日志", text: lastResult });
        mcsm.ui.setPageContent(pageId, blocks);
    }

    function refresh() {
        var serial = ++requestSerial;
        var records = mcsm.servers.list() || [];
        var current = selectedRecord();
        render();
        invoke("dashboard", {
            server: compactServer(current),
            servers: compactServers(records)
        }, function (result) {
            if (serial !== requestSerial) return;
            if (!result.ok) {
                lastResult = "刷新失败：" + result.message;
                render();
                return;
            }
            var next = result.data || {};
            var nextId = next.server ? text(next.server.id) : "";
            if (lastServerId && nextId && lastServerId !== nextId) {
                selections = { online: [], whitelist: [], ops: [], banned: [], known: [] };
            }
            if (nextId) lastServerId = nextId;
            dashboard = {
                servers: next.servers || [],
                server: next.server || compactServer(current),
                online: next.online || { names: [], count: 0, max: null },
                rcon: next.rcon || { ok: false, error: "未返回 RCON 状态" },
                whitelist: next.whitelist || [],
                ops: next.ops || [],
                banned: next.banned || [],
                known: next.known || [],
                properties: next.properties || {},
                texts: next.texts || {},
                textsPath: next.textsPath || "",
                textsSource: next.textsSource || "",
                warnings: next.warnings || []
            };
            lastResult = "已刷新：" + (dashboard.server ? dashboard.server.name : current.name)
                + " · 在线 " + (dashboard.online.names || []).length
                + " · 白名单 " + dashboard.whitelist.length
                + " · OP " + dashboard.ops.length
                + " · 封禁 " + dashboard.banned.length;
            render();
        });
    }

    function runBatch(action, label, targets, value, value2) {
        var current = compactServer(selectedRecord());
        if (!current) {
            mcsm.toast("请先选择服务器", "warn");
            return;
        }
        if (!targets || !targets.length) {
            mcsm.toast(targetHint(action), "warn");
            return;
        }
        if (busy) {
            mcsm.toast("上一批操作还没有完成", "warn");
            return;
        }
        if (targets.length > MAX_BATCH) {
            mcsm.toast("一次最多处理 " + MAX_BATCH + " 位玩家，请减少勾选", "warn");
            return;
        }

        busy = true;
        var index = 0;
        var succeeded = 0;
        var failed = [];
        render();

        function next() {
            if (index >= targets.length) {
                busy = false;
                var message = label + "：成功 " + succeeded + " 项";
                if (failed.length) {
                    message += "，失败 " + failed.length + " 项：" + failed.join("；");
                }
                lastResult = message;
                mcsm.toast(message, failed.length ? "warn" : "success");
                refresh();
                return;
            }
            var player = text(targets[index]);
            index += 1;
            invoke("act", {
                server: current,
                action: action,
                player: player,
                value: value || "",
                value2: value2 || ""
            }, function (result) {
                if (result.ok && result.data && result.data.ok) {
                    succeeded += 1;
                } else {
                    failed.push((player ? player + "：" : "")
                                + text(result.message || (result.data && result.data.message)
                                       || "未知错误"));
                }
                next();
            });
        }

        next();
    }

    function textValue(key, fallback) {
        return text(dashboard.texts && dashboard.texts[key] ? dashboard.texts[key] : fallback);
    }

    function bind(action, handler) {
        mcsm.ui.onAction(pageId, action, handler);
    }

    bind("refresh", refresh);
    bind("clear-selection", function () {
        selections = { online: [], whitelist: [], ops: [], banned: [], known: [] };
        lastResult = "已清空表格勾选。";
        render();
    });
    bind("kick", function () {
        runBatch("kick", "踢出", playerTargets(), textValue("kickReason", "违反服务器规则"));
    });
    bind("ban", function () {
        runBatch("ban", "封禁", playerTargets(), textValue("banReason", "违反服务器规则"));
    });
    bind("title", function () {
        runBatch("title", "发送标题", playerTargets(), textValue("title", "欢迎回来"),
                 textValue("subtitle", ""));
    });
    bind("tell", function () {
        runBatch("tell", "发送私信", playerTargets(), textValue("tell", "请注意服务器规则"));
    });
    bind("kill", function () {
        runBatch("kill", "击杀", playerTargets());
    });
    bind("op", function () {
        runBatch("op", "设为 OP", playerTargets());
    });
    bind("deop", function () {
        runBatch("deop", "取消 OP", targetsFor("deop"));
    });
    bind("whitelistAdd", function () {
        runBatch("whitelistAdd", "加入白名单", playerTargets());
    });
    bind("whitelistRemove", function () {
        runBatch("whitelistRemove", "移出白名单", targetsFor("whitelistRemove"));
    });
    bind("unban", function () {
        runBatch("unban", "解除封禁", targetsFor("unban"));
    });
    bind("say", function () {
        runBatch("say", "全服广播", [""], textValue("broadcast", "请遵守服务器规则。"));
    });
    bind("whitelistOn", function () {
        runBatch("whitelistOn", "开启白名单", [""]);
    });
    bind("whitelistOff", function () {
        runBatch("whitelistOff", "关闭白名单", [""]);
    });
    bind("whitelistReload", function () {
        runBatch("whitelistReload", "重载白名单", [""]);
    });
    bind("mode-survival", function () {
        runBatch("gamemode", "切换为生存模式", playerTargets(), "survival");
    });
    bind("mode-creative", function () {
        runBatch("gamemode", "切换为创造模式", playerTargets(), "creative");
    });
    bind("mode-adventure", function () {
        runBatch("gamemode", "切换为冒险模式", playerTargets(), "adventure");
    });
    bind("mode-spectator", function () {
        runBatch("gamemode", "切换为旁观模式", playerTargets(), "spectator");
    });

    mcsm.events.on("ui.selection", function (payload) {
        if (!payload || payload.pageId !== pageId) return;
        if (hasOwn(selections, payload.key)) {
            selections[payload.key] = payload.selected || [];
            render();
        }
    });
    mcsm.events.on("server.selected", function () {
        lastServerId = "";
        selections = { online: [], whitelist: [], ops: [], banned: [], known: [] };
        refresh();
    });
    mcsm.events.on("servers.refreshed", function () {
        refresh();
    });
    mcsm.events.on("environment.changed", function () {
        refresh();
    });
    mcsm.events.on("app.ready", function () {
        refresh();
    });

    render();
    refresh();
})();
